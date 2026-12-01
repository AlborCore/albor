import ctypes
import errno
import os
import queue
import socket
import threading
import time
from ctypes import wintypes
from typing import BinaryIO, Callable, Protocol

if os.name == "nt":
    import msvcrt

from .errors import McpError

# the size of one transport read, which the line pump splits into replies
_READ_SIZE = 65536

# how long a named pipe may stay busy before a connect fails
_PIPE_CONNECT_TIMEOUT = 5.0

# the windows status for a pipe whose only instance still serves another client
_ERROR_PIPE_BUSY = 231

# the pause between two attempts to open a busy pipe
_PIPE_RETRY_INTERVAL = 0.05

# python reports a busy windows pipe as an invalid argument and drops the win32 code
_PIPE_BUSY_ERRNOS = {errno.EINVAL, errno.EAGAIN}

# the pause between two peeks at an idle pipe, short beside the host's pump interval
_PIPE_POLL_INTERVAL = 0.001

# the windows api is loaded only where named pipes exist
_KERNEL32 = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None
if _KERNEL32 is not None:
    # a peek reports the bytes waiting on a pipe without removing them
    _KERNEL32.PeekNamedPipe.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(wintypes.DWORD)]
    # the peek success flag is a narrow boolean on every windows build
    _KERNEL32.PeekNamedPipe.restype = wintypes.BOOL


def _pipe_has_data(fd: int) -> bool:
    # a peek lets the reader avoid a blocking read that would stall a concurrent write (§10.3)
    available = wintypes.DWORD(0)
    # the python descriptor is a crt number, which the windows api cannot use directly
    handle = msvcrt.get_osfhandle(fd)
    # a pipe that can no longer be peeked has lost its peer, which ends the conversation
    if not _KERNEL32.PeekNamedPipe(wintypes.HANDLE(handle), None, 0, None, ctypes.byref(available), None):
        raise OSError(ctypes.get_last_error(), "PeekNamedPipe failed")
    # a positive count is the only state in which a read can complete at once
    return available.value != 0


class LineTransport(Protocol):

    # connect to the endpoint the host published
    def connect(self) -> None:
        ...

    # write one newline framed request
    def send_line(self, line: str) -> None:
        ...

    # read one newline framed reply within a deadline
    def read_line(self, timeout: float) -> str:
        ...

    # release the endpoint and any reader thread
    def close(self) -> None:
        ...


class _LinePump:

    def __init__(self, read: Callable[[int], bytes], ready: Callable[[], bool] | None = None) -> None:
        # read pulls one chunk from the underlying endpoint
        self._read = read
        # ready gates a read that would block a concurrent write on the same handle
        self._ready = ready
        # stop tells the reader thread to finish
        self._stop = threading.Event()
        # lines holds complete replies and the failure that ended the reader
        self._lines: queue.Queue[str | BaseException] = queue.Queue()
        # error is the reader failure, kept so a later read fails instead of waiting
        self._error: BaseException | None = None
        # thread is the reader that turns chunks into lines
        self._thread: threading.Thread | None = None

    def start(self) -> None:
        # the reader runs beside the caller so a blocked read has a bounded wait
        self._thread = threading.Thread(target=self._run, daemon=True)
        # a daemon thread cannot keep the process alive after a failed launch
        self._thread.start()

    def stop(self) -> None:
        # signal the reader before closing the endpoint it reads
        self._stop.set()
        # join briefly so a close cannot race the last read
        if self._thread is not None:
            self._thread.join(timeout=1.0)

    def read_line(self, timeout: float) -> str:
        # a queued line is delivered before any failure, because the reader received it first
        try:
            item: str | BaseException = self._lines.get_nowait()
        except queue.Empty:
            # a failure recorded before this call is reported once no line is left
            if self._error is not None:
                raise McpError(str(self._error)) from self._error
            # wait for the next line, or the failure that ends the reader
            try:
                item = self._lines.get(timeout=timeout)
            except queue.Empty as empty:
                # a reply that never arrives is a bounded failure, not a hang
                raise McpError(f"no reply within {timeout} seconds") from empty
        # a failure item ends the read, because a closed peer must never wait out the timeout
        if isinstance(item, BaseException):
            raise McpError(str(item)) from item
        return item

    def _fail(self, error: BaseException) -> None:
        # the failure is kept, so a read that starts after it fails rather than waits
        self._error = error
        # the same failure is queued, which wakes a read already waiting for a line
        self._lines.put(error)

    def _run(self) -> None:
        # bytes received but not yet terminated by a newline
        buffer = b""
        while not self._stop.is_set():
            # a readiness check keeps a named pipe from holding a blocking read (§10.3)
            try:
                ready = self._ready is None or self._ready()
            except BaseException as error:
                if not self._stop.is_set():
                    self._fail(error)
                return
            # an idle endpoint is polled, so the writer on the same handle can proceed
            if not ready:
                time.sleep(_PIPE_POLL_INTERVAL)
                continue
            # one read from the endpoint, which may return any number of bytes
            try:
                chunk = self._read(_READ_SIZE)
            except BaseException as error:
                # a read that failed because of stop is not a failure
                if not self._stop.is_set():
                    self._fail(error)
                return
            # an empty read means the host closed the conversation
            if not chunk:
                self._fail(McpError("the connection was closed by the server"))
                return
            # append the chunk to any partial line left from the last read
            buffer += chunk
            while b"\n" in buffer:
                # split at the first newline, which ends one json-rpc message
                line, buffer = buffer.split(b"\n", 1)
                # hand the decoded line to the caller's reader
                self._lines.put(line.decode("utf-8", errors="replace"))


class UnixSocketTransport:

    def __init__(self, endpoint: str) -> None:
        # endpoint is the socket path the host published in its descriptor
        self._endpoint = endpoint
        # socket is the connected stream held for the whole conversation
        self._socket: socket.socket | None = None
        # pump turns the stream's bytes into complete reply lines
        self._pump = _LinePump(self._read)

    def _read(self, size: int) -> bytes:
        # delegate one chunk read to the connected socket
        if self._socket is None:
            return b""
        return self._socket.recv(size)

    def connect(self) -> None:
        # the host offers a unix domain socket on macos and linux
        try:
            self._socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self._socket.connect(self._endpoint)
        except OSError as error:
            raise McpError(f"connection to {self._endpoint} failed: {error}") from error
        # reading starts only after the connection was accepted
        self._pump.start()

    def send_line(self, line: str) -> None:
        # the newline completes one json-rpc request
        try:
            self._socket.sendall((line + "\n").encode("utf-8"))
        except OSError as error:
            raise McpError(f"the connection dropped before the request: {error}") from error

    def read_line(self, timeout: float) -> str:
        # take one reply from the reader's queue
        return self._pump.read_line(timeout)

    def close(self) -> None:
        # shutdown unblocks the reader before the descriptor is released
        if self._socket is not None:
            try:
                self._socket.shutdown(socket.SHUT_RDWR)
            except OSError:
                # an already disconnected peer needs no shutdown
                pass
            self._socket.close()
            self._socket = None
        # stop the reader after the descriptor it reads is gone
        self._pump.stop()


class NamedPipeTransport:

    def __init__(self, endpoint: str) -> None:
        # endpoint is the pipe name the host published in its descriptor
        self._endpoint = endpoint
        # pipe is the binary handle Python opens for a named pipe
        self._pipe: BinaryIO | None = None
        # pump turns the pipe's bytes into complete reply lines
        self._pump = _LinePump(self._read, self._ready)

    def _ready(self) -> bool:
        # a named pipe holds one handle for both directions, so a pending read stalls a write
        if self._pipe is None:
            return False
        return _pipe_has_data(self._pipe.fileno())

    def _read(self, size: int) -> bytes:
        # delegate one chunk read to the open pipe
        if self._pipe is None:
            return b""
        return self._pipe.read(size)

    def connect(self) -> None:
        # a single instance pipe may still be busy with the previous client
        deadline = time.monotonic() + _PIPE_CONNECT_TIMEOUT
        while True:
            # a windows named pipe opens through the same builtin file interface
            try:
                self._pipe = open(self._endpoint, "r+b", buffering=0)
                break
            except OSError as error:
                # a busy pipe is retried until the host finishes its serve pass
                busy = getattr(error, "winerror", None) == _ERROR_PIPE_BUSY or error.errno in _PIPE_BUSY_ERRNOS
                # a transient refusal must not outlive the connect deadline
                if busy and time.monotonic() < deadline:
                    time.sleep(_PIPE_RETRY_INTERVAL)
                    continue
                # every other open failure is reported to the caller
                raise McpError(f"connection to {self._endpoint} failed: {error}") from error
        # reading starts only after the pipe accepted the client
        self._pump.start()

    def send_line(self, line: str) -> None:
        # the newline completes one json-rpc request
        try:
            self._pipe.write((line + "\n").encode("utf-8"))
        except OSError as error:
            raise McpError(f"the connection dropped before the request: {error}") from error

    def read_line(self, timeout: float) -> str:
        # take one reply from the reader's queue
        return self._pump.read_line(timeout)

    def close(self) -> None:
        # release the pipe first, which unblocks a reader waiting on it
        if self._pipe is not None:
            self._pipe.close()
            self._pipe = None
        # stop the reader after the handle it reads is gone
        self._pump.stop()


def default_transport(endpoint: str) -> LineTransport:
    # windows publishes a named pipe and the other platforms a unix socket
    if os.name == "nt":
        return NamedPipeTransport(endpoint)
    return UnixSocketTransport(endpoint)
