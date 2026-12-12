# Clipboard

Albor treats the **text clipboard** as a first-class framework surface rather than a platform detail
each control reaches for on its own. A `TextField`, an application command and a custom editor all
copy through the same `albor::Clipboard` interface, and the framework installs exactly one native
surface per process.

Text is the baseline. Rich formats are a separate API design and are not part of the surface yet.

## The surface

`albor/core/clipboard.h` declares the interface:

| member | meaning |
| --- | --- |
| `ready()` | true exactly when the platform surface can reach a clipboard |
| `set_text(text)` | replace what the clipboard carries; an empty string clears it |
| `text()` | hand out the current text; empty when there is none, it was cleared, or the surface is unreachable |
| `has_text()` | true exactly when the surface is ready and a readable text flavour is present |

The framework hands out the surface through three functions:

- `process_clipboard()` returns the one surface the process copies through, building it on first use.
  A control that was handed no clipboard of its own copies through it.
- `create_clipboard()` builds a surface from the installed factory, returning null when no platform
  adapter installed one.
- `set_clipboard_factory(factory)` installs the factory. A platform adapter calls it once at load;
  a test double can install its own.

A control may borrow a different surface with `TextField::set_clipboard`, which is what a document
with its own clipboard history would do. A borrowed surface must outlive the control.

## The contract

The four native implementations satisfy the same observable contract, which the shared suite in
`tests/conditional/clipboard_contract.test.cpp` proves on every desktop platform:

- **A copy replaces.** `set_text` replaces the contents; it never appends. `set_text("")` clears the
  clipboard, so `has_text()` becomes false and `text()` is empty.
- **UTF-8 is preserved exactly.** A copy of accented Latin, CJK, Greek or emoji text returns the same
  bytes.
- **Multiline text is preserved.** CRLF, LF and tab bytes survive byte for byte; a single-line
  `TextField` strips the line breaks on paste, but the clipboard does not rewrite them.
- **An own copy is immediate.** Text copied through the process surface is readable through the same
  surface right after the call, with no dispatch in between. A compositor is not required to hand
  the application its own selection back.
- **An unavailable surface is empty.** `ready()` is false on a session with no clipboard,
  `has_text()` is false and `text()` is empty. Nothing crashes and no call silently succeeds.
- **A transfer is bounded.** A paste waits for the platform with a deadline. A hung owner or
  compositor yields no text rather than stalling the UI thread.
- **One surface per process.** `process_clipboard()` builds the surface once and keeps it for the
  process lifetime; clearing the factory drops it.

The surface is a UI-thread object, like the controls and the input path that drive it. A paste that
needs the native loop is pumped by the platform adapter while it waits, under the same bound.

## Platform mechanisms

| platform | mechanism | copy | paste | readiness |
| --- | --- | --- | --- | --- |
| macOS | `NSPasteboard` general pasteboard | `clearContents` + `setString` | `stringForType:NSPasteboardTypeString` | the general pasteboard exists |
| Windows | `CF_UNICODETEXT` | `OpenClipboard` with bounded retries, `EmptyClipboard`, `SetClipboardData` | `GetClipboardData(CF_UNICODETEXT)` | the message-only host window exists |
| Wayland | `wl_data_device` data source and offer | `wl_data_device.set_selection` with the latest input serial | `wl_data_offer.receive` naming an advertised flavour | a seat and a `wl_data_device_manager` are present |
| X11 | ICCCM `CLIPBOARD` selection | own the selection from a hidden window and answer `SelectionRequest` | `ConvertSelection` for `TARGETS`, then `UTF8_STRING` with `STRING` and `TEXT` fallbacks | the shared X connection and the hidden window exist |

The platform-specific details are deliberate:

- **macOS** reads the string flavour directly, so an empty pasteboard and an empty string are not
  confused. A string the UTF-8 could not encode leaves the pasteboard empty rather than truncating
  it, and an embedded NUL survives because the bytes are read as data rather than as a terminated
  string.
- **Windows** retries `OpenClipboard` a bounded number of times, because another process may hold it
  for a moment. A failed lock or handover frees the block and leaves the clipboard empty.
- **Wayland** keeps the MIME advertisement with each `wl_data_offer`, so a paste requests the exact
  flavour the offer named: `text/plain;charset=utf-8`, then `text/plain`, then `UTF8_STRING`, then
  `TEXT`. A copy needs a focused surface and the serial of the input event that asked for it, because
  the compositor rejects an unfocused programmatic selection. The own source serves a copy the
  compositor does not offer back. A headless compositor with no seat has no clipboard, so `ready()`
  is false there.
- **X11** owns `CLIPBOARD` from a hidden 1×1 window on the shared connection. A payload above 64 KiB
  is served and read through `INCR` in 32 KiB chunks. An empty copy disowns the selection even while
  a foreign client owns it, and a copy the process owns is answered from its local record without a
  requestor round trip. A paste pumps the connection with a 500 ms bound and stashes window events it
  passes, which the loop drains in arrival order before the next queued event.

## Copy, cut and paste in `TextField`

A `TextField` answers the editing chords without any platform-specific field code: one binding set
accepts either the `command` or the `control` modifier, which is why `Cmd+V` works on macOS and
`Ctrl+V` works on Windows, Wayland and X11. An `option`/`alt` chord is left for platform text and is
not claimed.

| chord | action |
| --- | --- |
| `Cmd+C` / `Ctrl+C` | copy the selection |
| `Cmd+X` / `Ctrl+X` | cut the selection |
| `Cmd+V` / `Ctrl+V` | paste at the caret over the selection |
| `Cmd+A` / `Ctrl+A` | select all |
| `Cmd+Z` / `Ctrl+Z` | undo |
| `Cmd+Shift+Z` / `Ctrl+Shift+Z` | redo |

The same operations are available from C++:

```cpp
field->copy();
field->cut();
field->paste();
field->select_all();
field->undo();
field->redo();
```

A read-only field still copies and selects all, because neither is an edit; it refuses cut and
paste. A single-line field strips the line breaks of a pasted run, while a multi-line field keeps
them and inserts one undo step per paste. A field with no clipboard of its own reads and writes
`process_clipboard()`.

## Testing

One shared suite, `PlatformClipboardContract`, proves the contract against the real
`process_clipboard()`:

- it compiles into `albor-tests` on macOS and Windows, and into `albor-linux-tests` on Linux;
- it is excluded from the seatless Linux headless runs, which have no platform clipboard, and runs
  in the Xvfb X11 step and the seat-bearing Weston X11-backend step;
- the native platform suites travel beside it: 12 macOS tests, 15 Windows tests, 12 Wayland tests
  and 21 X11 tests. The Wayland suite creates a real foreign selection and reads a real transfer;
  the X11 suite proves the `UTF8_STRING`, `STRING`, `TEXT` and `INCR` paths under Xvfb.

The suites are self-contained (BDG-12): no helper process, no external fixture binary and no shared
test utility. A suite that needs a second client opens it inline.

The [TextField context menu](../components/text-field.md#context-menu) presents the same editing
operations the chords run, including the clipboard rows, so it needs no second clipboard path.

## Non-goals

The text surface deliberately covers none of the following. Each is a separate API design that must
land on all platforms together:

- rich formats (HTML, RTF, images, file lists);
- the X11 `PRIMARY` selection;
- clipboard history;
- cross-device sync;
- clipboard change notifications;
- drag and drop.
