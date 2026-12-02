# Menu, MenuItem, MenuSeparator, MenuBar and ToolBar

The in-tree menu and strip widgets, which present shared `Command` objects rather than holding
their own labels, enablement or handlers. A command is declared once in the component body and
every consumer binds the same pointer:

```text
component Editor {
    command save "Save";

    MenuBar {
        MenuItem { text: "Save"; command: save; shortcut: "Cmd+S"; }
    }

    ToolBar {
        Button { text: "Save"; command: save; }
    }
}
```

## MenuItem

| property | type | notes |
| --- | --- | --- |
| `text` | `string` | the label used before a bound command publishes one |
| `command` | `command` | the shared action, which supplies the label, visibility and enablement |
| `shortcut` | `string` | the accelerator spelling a `ShortcutTable` produced |
| `disabled` | `bool` | the state while no command is bound |

A menu item invokes its command through `InvocationSource::Menu`, exposes an `activate` semantic
action, and is a focus stop only while it is visible and enabled. With no command, `text` and
`disabled` stand alone.

## MenuSeparator

A rule between groups of items. It has no properties, no action and no focus stop.

## Menu

An ordered vertical set of `MenuItem` and `MenuSeparator` children.

| property | type | notes |
| --- | --- | --- |
| `padding` | `float` | inset between the menu edge and its rows |
| `spacing` | `float` | gap between two visible rows |
| `background` | `color` | the menu face |
| `corner_radius` | `float` | the face radius; a negative value draws the hard edge |
| `border_width` | `float` | the card hairline |
| `border_color` | `color` | the card hairline colour |

A hidden child takes no layout space. A disabled item stays in place and is skipped by the arrow
traversal. Up and down arrows move between visible enabled rows; Escape drops the row focus.

A row measures its label on one line, and the menu sizes to its widest row. A `Menu` never wraps a
label or shortens a row below the height it measured, so a popup that rounds its native card by a
fraction of a pixel still paints every row in full; a menu taller than its card is a scrolling case,
not a clipped row.

A `Menu` resolves the panel plate, radius, hairline and cast from the installed theme, like a
`Panel` card. `set_shadow` replaces the cast with an authored one, an empty shadow removes it, and
`shadow_reach()` reports how far the cast paints past the card. A popup whose window server draws
the panel shadow suppresses the card's own cast, so the two never paint twice.

## MenuBar and ToolBar

Horizontal strips that host controls. Both expose `padding`, `spacing`, `background` and
`corner_radius`, place visible children left to right, and announce a semantic group. `MenuBar`
is the shell's top strip; `ToolBar` is the same container for ordinary controls.

A `Menu` is a floating card, so it resolves the panel plate and the panel cast. A `MenuBar` and a
`ToolBar` are strips of window chrome, so they resolve the canvas plate; a preset that paints a
white card therefore leaves the toolbar and the menu bar grey, and an application can still author
`background` on either.

## Shortcut display

The item presents the one spelling the accelerator table owns:

```cpp
const ShortcutTable& table = registry.shortcuts();
MenuItem& item = menu.add_item(*save, &table, Shortcut{.key = Key::S, .modifiers = Modifiers{.command = true}});
// item.shortcut_text() == table.display(...)
```

## Commands in `.ui`

`command name "Label";` declares one `Command` in the component body. The generated facade owns
it, exposes `command_name()`, constructs it before the tree, and emits `set_command` for every
`command:` binding. A `command:` name that no declaration provides is an error; a declaration
that no element binds is a warning (`W0405`).
