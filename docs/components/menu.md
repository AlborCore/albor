# Menu, MenuItem, MenuSeparator, MenuBar and ToolBar

The in-tree menu and strip widgets. A command-bound row presents a shared `Command` rather than
holding its own label, enablement or handler; a local row carries a label and a local action. A
command is declared once in the component body and every consumer binds the same pointer:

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
action, and is a focus stop only while it is visible and enabled. With no command, `text`,
`shortcut`, `disabled` and `on_activated` stand alone.

`on_activated:` is the local action of a row that carries no command:

```text
Menu {
    MenuItem { text: "Copy"; on_activated: { copy_selection(); } }
}
```

A row that binds `command:` cannot also attach `on_activated:`, because the command already owns the
action (E0437). The codegen maps `on_activated:` to `set_on_activate`, which stores the same local
handler a C++ caller installs.

## MenuSeparator

A rule between groups of items. It has no properties, no action and no focus stop. Its thickness
is `menu_separator_width` and its horizontal inset is `menu_separator_inset`; a C++ caller can
outrank both with `set_width` and `set_inset`.

## Menu

An ordered vertical set of `MenuItem` and `MenuSeparator` children.

| property | type | notes |
| --- | --- | --- |
| `padding` | `float` | inset between the menu edge and its rows; default from `menu_padding` |
| `spacing` | `float` | gap between two visible rows; default from `menu_gap` |
| `background` | `color` | the menu face |
| `corner_radius` | `float` | the face radius; a negative value draws the hard edge |
| `border_width` | `float` | the card hairline |
| `border_color` | `color` | the card hairline colour |
| `drop_shadow` | `Shadow` | the card cast; an authored empty shadow removes it |

A hidden child takes no layout space. A disabled item stays in place and is skipped by the arrow
traversal.

### Keyboard

| key | behavior |
| --- | --- |
| `Up` / `Down` | move between visible enabled rows, wrapping at the ends |
| `Home` / `End` | focus the first or last visible enabled row |
| `Return` / `Space` | run the focused row through the command or local activation path |
| `Escape` | drop the row focus; the owning popup is dismissed in the same press |
| letter / digit | type-ahead over row labels |

Type-ahead is case-insensitive and prefix based: a run of characters extends the prefix, a longer
prefix searches every row, and an unmatched continuation falls back to the fresh character so a
repeated key cycles the matches. Any traversal, activation or Escape key clears the run. There is no
timer.

A `Menu` in a popup implements `PopupKeyTarget`. The popup never takes key status; the owner window
forwards its key presses to the target before its own tree sees them, so the owner keeps its focus
owner and the menu receives traversal without stealing activation. `Left` and `Right` are deliberately
left unhandled here: horizontal submenu traversal belongs to #333.

### Semantics

A `Menu` announces `SemanticRole::Menu`, a `MenuBar` announces `SemanticRole::MenuBar`, and each row
announces `SemanticRole::MenuItem`. A row publishes its label as the name, its accelerator as the
value, its disabled and focused states, `NotCheckable` and collapsed until #333 adds check and submenu
states, and an `activate` action. A disabled row exposes the action but refuses it.

A popup that carries a menu publishes through `accessibility::AccessibilitySession` when the
application enables accessibility: the session attaches the bridge to the popup while it is open and
returns to the main window when it closes. On Linux the bridge is application scoped, so the session
republishes the application tree instead of moving a window. The automation host follows the same
rule: a shown popup with a semantic tree becomes the active tree, and hiding it falls back to the
newest visible tree.

A row measures its label on one line, and the menu sizes to its widest row. A `Menu` never wraps a
label or shortens a row below the height it measured, so a popup that rounds its native card by a
fraction of a pixel still paints every row in full; a menu taller than its card is a scrolling case,
not a clipped row.

A `Menu` resolves the panel plate, radius, hairline and cast from the installed theme, like a
`Panel` card. `set_shadow` replaces the cast with an authored one, an empty shadow removes it, and
`shadow_reach()` reports how far the cast paints past the card. A popup whose window server draws
the panel shadow suppresses the card's own cast, so the two never paint twice. An authored empty
`drop_shadow` also removes the theme cast, because an explicit "no cast" is not an unwritten one.

### Theme metrics

An unthemed menu keeps the literals the widget always used. A themed menu resolves:

| token | fallback | meaning |
| --- | --- | --- |
| `menu_padding` | 4 | inset between the card edge and its rows |
| `menu_gap` | 2 | gap between two visible rows |
| `menu_item_height` | 22 | smallest height one row takes |
| `menu_item_padding` | 12 | row inset beside the label and accelerator |
| `menu_separator_inset` | 0 | horizontal inset at either end of a separator |
| `menu_separator_width` | 1 | separator rule thickness |
| `menu_maximum_height` | 0 | ceiling a popup owner applies; zero is unbounded |

The row tokens resolve on `MenuItem`, and the separator tokens on `MenuSeparator`; both inherit the
theme of the menu that owns them. `Menu::set_padding`, `Menu::set_spacing`,
`MenuItem::set_minimum_height`, `MenuItem::set_padding`, `MenuSeparator::set_width` and
`MenuSeparator::set_inset` record an authored write, which wins over the theme. `maximum_height()`
is the ceiling a popup owner uses when it sizes a scrolling surface; the in-tree menu still lays
every row out in full.

### Local rows and activation

```cpp
Menu menu(&engine, &text_engine);
MenuItem& copy = menu.add_item("Copy", "copy_row");
copy.set_on_activate([&field] { field.copy(); });
menu.set_on_activating([&popup] { popup.close(); });
```

`add_item(label, id)` builds a row from a label, which is the local action path `MenuItem.activated`
compiles to. `set_on_activating` runs before a row invokes its command or local handler, so a popup
owner hides or closes its surface first. The hook must not destroy the menu, because the row that
dispatched is still alive; `MenuItem::activate` snapshots the command id and the local handler
before the hook, so closing the surface cannot invalidate the action.

## MenuBar and ToolBar

Horizontal strips that host controls. Both expose `padding`, `spacing`, `background` and
`corner_radius`, and place visible children left to right. `MenuBar` announces `SemanticRole::MenuBar`
and is the shell's top strip; `ToolBar` announces a semantic group and is the same container for
ordinary controls.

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
