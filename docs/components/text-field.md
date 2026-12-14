# TextField

A leaf that edits a string the user types — a form field, a search box, a value editor.
Single-line by default; set `multiline` for a wrapping, scrolling editor.

## Properties

| property | type | notes |
| --- | --- | --- |
| `value` | `string` | the current text |
| `placeholder` | `string` | the hint shown while empty |
| `read_only` | `bool` | displays but refuses editing |
| `multiline` | `bool` | accepts line breaks, wraps, and scrolls its own viewport |
| `line_numbers` | `bool` | multi-line only: displays 1-based logical line numbers in a reserved leading gutter; off by default |
| `follow_end` | `bool` | multi-line only: keeps the last line visible as content grows while the view is at the end |
| `content_align` | `align` | where the value sits vertically inside the plate: `start`, `center`, `end` or `stretch` |
| `scrollbar` | `scrollbar` | when a bar is drawn on a multi-line field: `Scrollbar.as_needed`, `Scrollbar.off` or `Scrollbar.on` |
| `disabled` | `bool` | refuses all interaction |
| `font_size` | `float` | density-scaled; accepts `px` |
| `font_family` | `string` | the face family, when a matching face is registered |
| `font_weight` | `font_weight` | the face weight; a member of the `Weight` value set |
| `font_fallback` | `vector<string>` | families tried when the first has no matching face |
| `decorations` | `vector<TextDecoration>` | styled byte ranges for syntax highlighting and diagnostics |

`TextDecoration` carries `start` and `end` byte offsets, an optional `foreground` colour, an
optional `background` colour and an `underline` flag.

Plus the [common properties](index.md#common-properties).

## Signals

| signal | parameters | raised when |
| --- | --- | --- |
| `changed` | `value: string` | the text changes — per keystroke |
| `committed` | `value: string` | the edit is committed — Enter |
| `context_menu` | `x: float, y: float` | a secondary press or the menu key asks for a menu |

## Children

None as layout children — a field is a leaf. It may carry one `ContextMenu` declaration, which is
attached to the field rather than laid out (see [Context menu](#context-menu)).

## Example

```text
component NameForm {
    inout property<string> name: "";
    inout property<int> commits: 0;

    Column {
        spacing: 8px;

        Label { text: @tr("Who is this form for?"); }

        TextField {
            id: name_field;
            value: name;                  // binds the field to the property
            placeholder: @tr("type a name");
            on_changed: {
                name = value;             // per-keystroke: value is the signal's parameter
            }
            on_committed: {
                commits = commits + 1;    // commit is a distinct event
            }
        }

        Label { text: @tr("typed ") + string(name); }
    }
}
```

The per-keystroke write is what keeps the caret live: inside a keyed `Repeat`, the field's row is
updated in place, so focus, caret and selection survive the write. A virtualized `Repeat` keeps
them too while the row stays in the window
([Control flow](../ui-language/control-flow.md#repeat-rows-over-a-collection)).

## Multi-line fields

`multiline: true` turns the field into a wrapping, scrolling editor. The value wraps at the
width the parent offers, and the field measures to its wrapped run — so it grows as lines are
added, until the parent's constraints cap its height
([Layout](../concepts/layout.md#the-two-phases)).

**Give the field a height and it becomes a fixed editor box.** The usual way to write a notes
area is a `SizedBox` with a `height`, because the field only scrolls once something caps it:

```text
SizedBox {
    height: 240px;

    TextField {
        id: notes;
        multiline: true;
        value: notes_text;
        on_changed: { notes_text = value; }   // the same two-way pattern as the single-line case
    }
}
```

A `ScrollView` around the field is neither required nor useful: the field owns its viewport, and
a `ScrollView` measures it against the viewport it just made room for, so the wrapper ends up with
nothing to scroll. Write the `SizedBox`, not the wrapper.

That holds when the field is the view's content child. A field nested deeper, inside a `Column`
the view scrolls, is measured by that container with no ceiling and grows to its whole run, as
it does anywhere else. The recipe is a height cap, never a wrapper.

### Line numbers

`line_numbers: true` draws a right-aligned, subdued number beside each logical line in a multi-line
field. The gutter is reserved before wrapping, alongside the scrollbar gutter. Numbers start at 1;
a wrapped continuation does not get a second number, while blank lines and the empty line after a
trailing hard break do. The numbers use the dedicated `text_field_line_number` theme role rather
than the placeholder role, so they can be more legible without changing placeholder text. The
gutter is visual-only and adds no line-selection or breakpoint action.

Hard breaks follow UAX #14: CRLF counts as one break, and CR, LF, VT, FF, NEL (`U+0085`),
LS (`U+2028`) and PS (`U+2029`) each count as one. Wrapped rows are not logical lines, so they do
not advance the gutter. The same break model drives caret movement, selection, composition mapping
and the single-line stripping rule.

```text
TextField {
    id: netlist_editor;
    multiline: true;
    line_numbers: true;
    value: netlist;
}
```

From C++, the same option is available directly:

```cpp
field->set_multiline(true);
field->set_line_numbers(true);
field->line_numbers();             // whether the option is enabled
```

### Scrolling

The caret drives the scroll: moving, typing or pasting the caret onto a line outside the box
brings it back into view, and dragging a selection past an edge autoscrolls. The wheel scrolls
the view without moving the caret, and a notch at either end is left to an enclosing viewport
instead of being swallowed. `PageUp` and `PageDown` move the caret a page and carry the view with
it, keeping the reader's line of context; `Ctrl+Home` and `Ctrl+End` reach the ends of the
document. The composition underline and the IME anchor follow the scrolled caret.

The field draws its own bar in a reserved gutter, so the text never reflows when a bar appears:

| `scrollbar` | what is drawn |
| --- | --- |
| `as_needed` (default) | the gutter is reserved, and the thumb appears while the run overflows |
| `off` | no gutter and no bar, while the wheel and the keys still scroll |
| `on` | the gutter and a thumb, whether or not the run overflows |

The gutter is reserved whenever the field is multi-line and the policy is not `off`. That is
deliberate: a bar that reserves its gutter only when needed would rewrap every line at the
moment the document crossed the box height, which is exactly while the user is typing the line
that crossed it.

Scrolling is visual only. It never changes the value, the caret byte, the selection, the
clipboard or the undo history; a single-line field never scrolls, reserves no gutter and leaves
the wheel unclaimed, whatever its width.

From C++, the scroll is observable and drivable on any field:

```cpp
field->scroll_offset();          // how far the content is scrolled from its leading edge
field->maximum_scroll_offset();  // zero while the text fits
field->scroll_to(0.0f);          // clamped into [0, maximum_scroll_offset()]
field->scroll_by(40.0f);         // a relative move, which reports whether it moved
field->scroll_to_byte(120);      // reveals the row a byte sits on without moving the caret
field->set_follow_end(true);      // keeps the last line visible as content grows
field->follow_end();             // the policy this field carries
field->owns_vertical_scroll();   // true for a multi-line field, which a container respects
```

### Following the end

`follow_end: true` turns a multi-line field into a tail-following view, which is what a live
log needs. A fixed-height `SizedBox` is still the right container, because the field only
scrolls once something caps its height:

```text
SizedBox {
    height: 152px;

    TextField {
        id: output_log;
        multiline: true;
        read_only: true;
        follow_end: true;
        value: output_text;
    }
}
```

The field starts on the last line when it is mounted with overflowing content. As long as the
view is at the end, new content and a viewport resize keep the last line visible. Scrolling away
from the end pauses the follow, and scrolling back to the end resumes it; there is no separate
paused flag to manage.

A programmatic `value:` replacement does not chase the caret while `follow_end` is enabled. That
is what stops a read-only log whose caret sits at byte zero from jumping back to the top on every
flush. Caret moves and typing still reveal the caret and may resume or pause the policy according
to where they land.

Turning the policy on moves an already arranged field to the end. A field that has not been
arranged yet follows on its first layout, because it has no viewport to scroll within before then.

`scroll_to_byte` is the text-addressable seek: it reveals the row containing the byte without
moving the caret, anchor, selection or column goal. It shares the row geometry with the caret
follow. A single-line field ignores both `follow_end` and `scroll_to_byte`, because it has no
scroll range.

## Content alignment

The value sits inside the plate according to `content_align`. The alignment is vertical only, so
the run always begins at the leading inset:

| member | where the run sits |
| --- | --- |
| `start` | the first line at the plate top |
| `center` | centred in the height the run does not fill |
| `end` | the last line at the plate bottom |
| `stretch` | the plate top, because a run cannot stretch to fill it |

While `content_align` is unset, the mode decides: a single-line field centres its line in the
plate, which is what a form field wants when its row hands it spare height, and a multi-line field
pins its first line to the top, which is what an editor surface wants:

```text
TextField {
    id: netlist_editor;
    multiline: true;
    content_align: Align.center;   // an explicit override; `start` is the multi-line default
    value: netlist;
}
```

A run that overflows the plate has no spare height to place itself in, so every member scrolls
from the plate top. The alignment never changes the measurement, the scroll range or the caret
bytes; the caret, the selection, the hint and the composition underline all follow the run.

From C++ the alignment is the same surface:

```cpp
field->set_content_align(Align::Start);
field->content_align();          // Align::Inherit until one is authored, and the mode answers for that
```

## Styled ranges

A decoration paints over the shaped run the field already owns; it does not reshape the value
or introduce a second text engine. Byte offsets address the value, and the range shares the
caret, selection and scroll geometry:

```text
TextField {
    value: netlist_line;
    decorations: [
        TextDecoration {
            start: 0,
            end: 4,
            foreground: #2E86DE,
            underline: false
        }
    ];
}
```

From C++ the same surface is available without a `.ui` declaration:

```cpp
field->set_decorations({
    TextDecoration{.start = 0, .end = 4, .foreground = Color::rgb(0.18f, 0.52f, 0.87f)},
    TextDecoration{.start = 9, .end = 14, .underline = true},
});
field->clear_decorations();
```

## Clipboard and editing keys

The field answers the editing chords through one portable binding set, which accepts either the
`command` or the `control` modifier. `Cmd+V` therefore pastes on macOS and `Ctrl+V` on Windows,
Wayland and X11, with no platform-specific field code. An `option`/`alt` chord is left for platform
text and is not claimed.

| chord | action |
| --- | --- |
| `Cmd+C` / `Ctrl+C` | copy the selection |
| `Cmd+X` / `Ctrl+X` | cut the selection |
| `Cmd+V` / `Ctrl+V` | paste at the caret over the selection |
| `Cmd+A` / `Ctrl+A` | select all |
| `Cmd+Z` / `Ctrl+Z` | undo |
| `Cmd+Shift+Z` / `Ctrl+Shift+Z` | redo |

`read_only` keeps copy and select-all, because neither edits the value, while cut and paste are
refused. A single-line field strips every hard-break sequence of a pasted run; a multi-line field
keeps them and records one undo step for the paste.

A commit carries text, not key codes. A named key's character and a C0 control code other than a
tab or a line break never become text: a `TextInput` that holds one is refused, so the value, the
caret, the selection and the undo history stay as they were. A printable character is text whatever
chord produced it, which keeps an `option`/`alt` accent and an AltGr layout working. The Win32
adapter drops the character the system posts for a named key and the control code it posts for a Ctrl
chord, which is the rule the Wayland and X11 adapters already apply through `text_from_key`.

From C++:

```cpp
field->copy();
field->cut();
field->paste();
field->select_all();
field->undo();
field->redo();
field->set_clipboard(&surface);   // optional: the process clipboard is the default
```

The field reads and writes `process_clipboard()` unless `set_clipboard` hands it another surface.
The surface and its platform mechanisms are described on [Clipboard](../concepts/clipboard.md).

## Context menu

Every `TextField` has a working context menu with no declaration and no application code. A
secondary press opens it at the press point; the menu key or `Shift+F10` opens it at the field's
centre. Opening the menu does not move the caret or collapse a selection.

The standard group is framework behaviour, and each row runs the same method the editing chord
runs:

```text
Undo
Redo
---
Cut
Copy
Paste
---
Select All
[declared application items]
```

| row | shown when | enabled when |
| --- | --- | --- |
| `Undo` / `Redo` | a live `UndoStack` is bound | the stack can reverse or reapply a step |
| `Cut` | always | the field is editable, a selection exists, the clipboard is ready |
| `Copy` | always | a selection exists and the clipboard is ready |
| `Paste` | always | the field is editable, the clipboard is ready and carries text |
| `Select All` | always | the value is not empty |

A field with no bound stack omits the history rows rather than showing them disabled. The
clipboard rows stay in place and disable when they cannot run, which matches native menus.

### Declaring application items

A `ContextMenu` child adds rows after the standard group:

```text
component Editor {
    inout property<string> document;
    command go_to_definition "Go to Definition";
    signal reveal_requested();

    TextField {
        id: source_editor;
        multiline: true;
        value: document;

        ContextMenu {
            standard_items: true;          // the default

            MenuItem {
                text: @tr("Go to Definition");
                command: go_to_definition;
            }
            MenuSeparator { }
            MenuItem {
                text: @tr("Reveal in Explorer");
                on_activated: { reveal_requested(); }
            }
        }
    }
}
```

A row binds either a shared `command:` or a local `on_activated:` handler, not both (E0437).
A command row follows the command's label, enabled and visible state; a local row follows its own
`disabled:` and `visible:` bindings, which are evaluated when the menu opens. A `MenuItem` may also
carry `shortcut`, `checkable`, `checked`, `radio_group`, `default` and `icon`, as documented on
[Menu](menu.md#menuitem). `id:` is the row identity. The other common node properties (alignment,
opacity, borders, cast) are not carried by a context-menu row (E0447), and only `on_activated` is
wired as a handler (E0448).

The generated code installs a native open-time builder on the field; it is not a layout child.
A menu body or row-handler edit rebuilds only the component's implementation unit.

### Card properties

`ContextMenu` accepts the same card surface as `Menu`:

| property | type | notes |
| --- | --- | --- |
| `standard_items` | `bool` | include the framework group; default `true` |
| `padding` | `float` | inset between the card edge and its rows |
| `spacing` | `float` | gap between two rows |
| `background` | `color` | the menu face |
| `corner_radius` | `float` | the face radius |
| `border_width` | `float` | the card hairline |
| `border_color` | `color` | the card hairline colour |
| `drop_shadow` | `Shadow` | the card cast; an authored empty shadow removes it |
| `maximum_height` | `float` | the card ceiling; zero is unbounded and the rows scroll |
| `visible` | `bool` | whether the menu opens at all |

An authored value wins over the theme. The popup is a fresh `WindowRole::Popup` for every request,
uses a 1x1 owner-space anchor and closes before the chosen action runs. It closes on an outside
press, Escape, the field's own `set_visible(false)` or `set_disabled(true)`, the field's teardown
and its window's teardown.

### Host escape hatch

An authored `on_context_menu` handler and a `ContextMenu` declaration are mutually exclusive
(E0440). The handler remains the escape hatch for an application that builds a fully custom menu:

```text
TextField {
    on_context_menu: {
        menu_requested(x, y);
    }
}
```

The host receives the point in field-local coordinates and opens its own surface. The built-in and
declarative menus do not open while that handler is attached.

### Localization

The standard labels resolve through `i18n::translate` with the English source strings `Undo`,
`Redo`, `Cut`, `Copy`, `Paste` and `Select All`. They are runtime source keys, so the compiler's
`.ui` extractor does not see them; add them to an application catalogue explicitly. Declared row
labels use `@tr(...)` like any other `.ui` text.

### Limitations

- The declaration is flat: `MenuItem` and `MenuSeparator` only. Neither `if` nor `Repeat` is
  accepted inside it in the first cut (E0442).
- A menu attached to a field inside an outer `Repeat` cannot read the row's item or index
  (E0444), because it opens after the row was built.
- `ContextMenu` is inline per field. A reusable component-level menu declaration is a later
  addition.
- The dev runtime and the preview host show the static structure, labels, separators and states.
  Command execution and local handlers are compiled code and do not run in the preview.
- The cast is not carried through the dev IR; the preview falls back to the menu default.
- No native platform menu is used; the framework's own popup card presents every row.

## Notes

- The `value:` assignment is a binding the property drives; `on_changed` is how the user's
  typing reaches the property back. The pair is the standard two-way pattern
  ([Slider](slider.md) uses the same one).
- Use `on_committed` for work that should not run per keystroke — validation on Enter,
  a search executed when the field is done.
- A single-line field commits on Enter and leaves the key unhandled, so a dialog's default button
  follows. A multi-line field inserts the break and claims the key instead.
- `read_only` keeps the text selectable and focusable while refusing edits; `disabled`
  refuses everything and drops out of focus traversal.
- The caret blinks with 530 ms on and 530 ms off, a 1060 ms cycle. The blink is suspended and the
  caret hidden while the window does not hold key status; the caret returns visible when the window
  becomes key again.
