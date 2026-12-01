import errno
import threading
import unittest
from unittest import mock

from albor_automation import transport as transport_module
from albor_automation.errors import McpError
from albor_automation.transport import NamedPipeTransport, _LinePump


class LinePumpReadyChecks(unittest.TestCase):

    def test_an_idle_pipe_is_not_read(self) -> None:
        # arrange
        probed = threading.Event()
        def not_ready() -> bool:
            probed.set()
            return False
        read = mock.MagicMock(return_value=b"")
        pump = _LinePump(read, not_ready)
        pump.start()
        # act
        self.assertTrue(probed.wait(1.0))
        pump.stop()
        # assert
        read.assert_not_called()

    def test_a_failed_readiness_check_is_reported(self) -> None:
        # arrange
        probed = threading.Event()
        def broken() -> bool:
            probed.set()
            raise OSError("the pipe is gone")
        pump = _LinePump(mock.MagicMock(), broken)
        pump.start()
        # act
        self.assertTrue(probed.wait(1.0))
        with self.assertRaises(McpError) as context:
            pump.read_line(0.5)
        # assert
        self.assertIn("the pipe is gone", str(context.exception))
        pump.stop()


class LinePumpFailureChecks(unittest.TestCase):

    def test_a_closed_peer_wakes_a_waiting_read(self) -> None:
        # arrange a reader that stays blocked until the caller is already waiting
        release = threading.Event()
        def blocked_read(size: int) -> bytes:
            release.wait(1.0)
            return b""
        pump = _LinePump(blocked_read)
        pump.start()
        waiting = threading.Event()
        queued_get = pump._lines.get
        def observed_get(block: bool = True, timeout: float | None = None) -> str | BaseException:
            waiting.set()
            return queued_get(block=block, timeout=timeout)
        pump._lines.get = observed_get
        failures: list[McpError] = []
        def read() -> None:
            try:
                pump.read_line(5.0)
            except McpError as error:
                failures.append(error)
        caller = threading.Thread(target=read, daemon=True)
        caller.start()
        self.assertTrue(waiting.wait(1.0))
        # act the peer closes, which the reader reports while the caller waits
        release.set()
        caller.join(timeout=1.0)
        # assert the transport failure arrived instead of a timeout
        pump.stop()
        self.assertFalse(caller.is_alive())
        self.assertEqual(len(failures), 1)
        self.assertIn("closed by the server", str(failures[0]))

    def test_a_queued_line_is_returned_before_a_latched_failure(self) -> None:
        # arrange a pump that queued a reply before the peer closed
        pump = _LinePump(mock.MagicMock())
        pump._lines.put("reply")
        # act the reader fails after the reply arrived
        pump._fail(McpError("the connection was closed by the server"))
        # assert the reply is delivered first, because it arrived first
        self.assertEqual(pump.read_line(0.5), "reply")
        # assert the failure follows on the next read
        with self.assertRaises(McpError) as context:
            pump.read_line(0.5)
        self.assertIn("closed by the server", str(context.exception))

    def test_a_read_after_the_queued_failure_reports_it_at_once(self) -> None:
        # arrange a pump whose reader already failed
        pump = _LinePump(mock.MagicMock())
        pump._fail(McpError("the connection was closed by the server"))
        # act the first read consumes the queued failure
        with self.assertRaises(McpError):
            pump.read_line(0.5)
        # assert the next read reports the same failure rather than waiting for a reply
        with self.assertRaises(McpError) as context:
            pump.read_line(0.5)
        self.assertIn("closed by the server", str(context.exception))


class NamedPipeConnectChecks(unittest.TestCase):

    def test_a_busy_pipe_is_retried(self) -> None:
        # arrange
        open_pipe = mock.MagicMock(side_effect=[OSError(errno.EINVAL, "Invalid argument"), mock.MagicMock()])
        transport = NamedPipeTransport("pipe")
        transport._pump = mock.MagicMock()
        # act
        with mock.patch.object(transport_module, "open", open_pipe, create=True), mock.patch.object(transport_module, "_PIPE_RETRY_INTERVAL", 0.001):
            transport.connect()
        # assert
        self.assertEqual(open_pipe.call_count, 2)
        transport._pump.start.assert_called_once_with()

    def test_a_fatal_open_error_is_not_retried(self) -> None:
        # arrange
        open_pipe = mock.MagicMock(side_effect=OSError(errno.ENOENT, "no such pipe"))
        transport = NamedPipeTransport("pipe")
        transport._pump = mock.MagicMock()
        # act and assert
        with mock.patch.object(transport_module, "open", open_pipe, create=True):
            with self.assertRaises(McpError) as context:
                transport.connect()
        self.assertIn("no such pipe", str(context.exception))
        self.assertEqual(open_pipe.call_count, 1)


class NamedPipePeekChecks(unittest.TestCase):

    def test_peek_uses_the_os_handle_of_the_crt_descriptor(self) -> None:
        # arrange
        def peek(handle: object, buffer: object, size: int, read: object, available: object, total: object) -> int:
            available._obj.value = 5
            return 1
        kernel = mock.MagicMock()
        kernel.PeekNamedPipe.side_effect = peek
        msvcrt = mock.MagicMock()
        msvcrt.get_osfhandle.return_value = 99
        # act
        with mock.patch.object(transport_module, "_KERNEL32", kernel), mock.patch.object(transport_module, "msvcrt", msvcrt, create=True):
            result = transport_module._pipe_has_data(7)
        # assert
        msvcrt.get_osfhandle.assert_called_once_with(7)
        self.assertTrue(result)
