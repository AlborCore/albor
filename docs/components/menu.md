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
| `checkable` | `bool` | reserve the leading check column and present a check state |
| `checked` | `bool` | the marked state; writing `true` also makes the row checkable |
| `radio_group` | `string` | join a single-selection radio group, replacing the check with a radio dot |
| `default` | `bool` | mark the row as the menu default, which Return runs while no row is focused |
| `icon` | `image` | draw a retained picture in the leading column when the row carries no mark |

A menu item invokes its command through `InvocationSource::Menu`, exposes an `activate` semantic
action, and is a focus stop only while it is visible and enabled. With no command, `text`,
`shortcut`, `disabled`, the item model and `on_activated` stand alone.

`Menu::add_item(Command&, &table)` resolves the command's accelerator from the table automatically,
using the first shortcut `ShortcutTable::for_command` reports. A caller that names a shortcut keeps
that spelling, which is the explicit override.

Check and radio rows draw the leading mark in a gutter the menu aligns across every row. A check row
toggles its own state; a radio row clears the other rows in its `radio_group` before it marks itself.
A row with both an icon and a mark draws the mark, because the leading column carries one meaning.
A themed disabled row resolves its label, mark and accelerator from `label_foreground[Disabled]` and
its plate from `menu_item_plate[Disabled]`; an unthemed disabled row keeps the inline label fade.

A default row measures with a bold `FontSpec` face and runs when Return arrives with no focused row.
An engine that does not resolve font weights renders the regular face. Only the first visible
enabled default row is the menu default.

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
| `maximum_height` | `float` | the card ceiling; zero is unbounded, and rows scroll above it |

A hidden child takes no layout space. A disabled item stays in place and is skipped by the arrow
traversal.

### Submenus

```cpp
Menu menu(&engine, &text_engine);
Menu& more = menu.add_submenu("More", "more_row");
more.add_item("Zoom In", "zoom_in");
more.add_item("Reset View", "reset_view");
```

`add_submenu(label, id)` adopts a row and a child `Menu` owned by the parent. The child starts
collapsed and cascades beside its row when opened: overlapping the right edge of the parent card by
the card radius first, then the left when the popup root has no room, clamped vertically into the
same root. The child draws on top of the parent card and casts its own elevation shadow onto it even
when the window server shadows the popup surface; the popup surface reserves the cascade extent
and that cast, so the child opens beside its parent instead of being clamped over its rows; a press
in the reserved room dismisses the popup. The child is an in-tree layer, so it stays part of the same
popup tree, semantic tree and automation tree.

The child opens on `Right`, on Return/Space over its row, on a press, after the pointer rests on
the row for the hover delay, or through the row's `expand` action. `Left` and `Escape` close the
deepest open level first and return the focus and ring to the row that opened it. A second Escape
at the root dismisses the popup, which keeps one press per level.

`Menu::set_submenu_hover_delay(std::chrono::milliseconds)` controls the wait. The timer runs on the
tree's `AnimationEngine`; a detached menu with no engine opens immediately.

### Keyboard

| key | behavior |
| --- | --- |
| `Up` / `Down` | move between visible enabled rows, wrapping at the ends |
| `Home` / `End` | focus the first or last visible enabled row |
| `PageUp` / `PageDown` | move the rows one viewport without moving the ring |
| `Right` | open the focused row's submenu and focus its first row |
| `Left` | close the current submenu and return to the row that opened it |
| `Return` / `Space` | run the focused row, or open its submenu; with no ring, run the default row |
| `Escape` | close the deepest open submenu; at the root, drop the ring and dismiss the popup |
| letter / digit | type-ahead over row labels |

Type-ahead is case-insensitive and prefix based: a run of characters extends the prefix, a longer
prefix searches every row, and an unmatched continuation falls back to the fresh character so a
repeated key cycles the matches. Any traversal, activation or Escape key clears the run. There is no
timer. Closing or hiding a submenu discards its run, so reopening starts with a fresh prefix.

A `Menu` in a popup implements `PopupKeyTarget`. The popup never takes key status; the owner window
forwards its key presses to the target before its own tree sees them, so the owner keeps its focus
owner and the menu receives traversal without stealing activation. The forwarded key goes to the
deepest open submenu. A key that closes only a submenu reports that the surface stays open; a key
that opens a submenu through Return reports the same, so the popup is not dismissed for a navigation
step. At the root, `Left` and `Right` are consumed even when no branch opens, so the owner never
moves behind the open menu.

### Semantics

A `Menu` announces `SemanticRole::Menu`, a `MenuBar` announces `SemanticRole::MenuBar`, and each row
announces `SemanticRole::MenuItem`. A row publishes its label as the name, its accelerator as the
value, its disabled and focused states, its check state (`NotCheckable`, `Checked` or `Unchecked`),
its expanded state for a submenu row, and an `activate` action. A disabled row exposes the action but
refuses it.

A marked row adds a `toggle` action. A submenu row adds `expand` and `collapse`; `expand` opens the
child and `collapse` closes it and returns the ring. The platform adapters gate the UIA toggle and
expand/collapse patterns on those actions, so a plain row does not advertise a pattern it cannot
perform. AT-SPI publishes the checkable, expanded and expandable states and the action names; macOS
reads the expanded flag and collapses an open branch on press, and answers the `AXMenuItemMarkChar`
attribute from the check state while the accelerator remains the value.

A popup that carries a menu publishes through `accessibility::AccessibilitySession` when the
application enables accessibility: the session attaches the bridge to the popup while it is open and
returns to the main window when it closes. On Linux the bridge is application scoped, so the session
republishes the application tree instead of moving a window. The automation host follows the same
rule: a shown popup with a semantic tree becomes the active tree, and hiding it falls back to the
newest visible tree.

A row measures its label on one line, and the menu sizes to its widest row. A `Menu` never wraps a
label or shortens a row below the height it measured, so a popup that rounds its native card by a
fraction of a pixel still paints every row in full.

### Scrolling

`maximum_height` clamps the card. Rows taller than the card form a scrolling viewport: the menu clips
the rows to it, draws a chevron at the leading and trailing edge while more content remains, and
keeps the focused row visible when Up/Down/Home/End moves the ring. The wheel and PageUp/PageDown
move the viewport, and a press on a chevron moves one row. A scroll closes an open submenu, because
its row no longer sits where the pointer left it. The offset is exposed as `scroll_offset()`, the
range as `maximum_scroll_offset()`, and `scroll_by`/`scroll_to` drive it directly.

A menu arranged shorter than its content scrolls for the same reason, even when the ceiling is
unbounded; clipping a row is not the fallback. A scrolling menu clips the top and bottom of a row
focus ring at the viewport edge, while the left and right strokes stay visible; the ring returns in
full when the row is fully inside the viewport.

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
| `menu_maximum_height` | 0 | ceiling the menu applies before scrolling; zero is unbounded |
| `menu_gutter` | 20 | leading column shared by every row with a mark or icon |
| `menu_icon_size` | 16 | square an icon occupies |
| `menu_check_size` | 12 | square a check or radio mark occupies |
| `menu_check_stroke` | 2 | stroke of a check, radio ring or chevron |
| `menu_accelerator_gap` | 24 | gap between the label and the accelerator |
| `menu_item_radius` | 0 | corner of the hover/press row plate |
| `menu_submenu_arrow` | 10 | trailing column a submenu chevron occupies |
| `menu_scroll_arrow` | 6 | chevron a scrolling menu draws at its edges |

The palette adds `menu_item_plate[5]`, resolved by `ControlState`, and `menu_separator` for the
rule colour. The macOS, Fluent and pro-dark presets set the gutter, mark and arrow sizes for their
own proportion, and derive the row plate and separator from their accent and line roles.

The row tokens resolve on `MenuItem`, and the separator tokens on `MenuSeparator`; both inherit the
theme of the menu that owns them. `Menu::set_padding`, `Menu::set_spacing`,
`MenuItem::set_minimum_height`, `MenuItem::set_padding`, `MenuSeparator::set_width` and
`MenuSeparator::set_inset` record an authored write, which wins over the theme. `maximum_height()`
is the ceiling the in-tree menu applies: it clamps the card and scrolls the rows above it.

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

The root menu owns the hook for the whole cascade: a leaf action in a submenu runs the root's
`set_on_activating`, which is what closes the popup once. Opening or closing a submenu is a
navigation step and does not run the hook. When the popup leaves the screen, `popup_did_close()`
closes every open submenu and clears the cascade focus, so a retained surface reopens collapsed.

## ContextMenu

`ContextMenu` is the declaration a capable control owns. It is not the in-tree `Menu`: it is never
measured, arranged, painted or hit tested, and it never becomes a child of the control. TextField
is the first control that opts in; the capability is a catalog flag, so later controls can accept
the same declaration without a syntax change.

```text
TextField {
    ContextMenu {
        standard_items: true;
        MenuItem { text: @tr("Run"); command: run; }
        MenuSeparator { }
        MenuItem { text: @tr("Reveal"); on_activated: { reveal_requested(); } }
    }
}
```

| property | type | notes |
| --- | --- | --- |
| `standard_items` | `bool` | include the control's standard group; default `true` |
| `padding` | `float` | inset between the card edge and its rows |
| `spacing` | `float` | gap between two rows |
| `background` | `color` | the menu face |
| `corner_radius` | `float` | the face radius |
| `border_width` | `float` | the card hairline |
| `border_color` | `color` | the card hairline colour |
| `drop_shadow` | `Shadow` | the card cast; an authored empty shadow removes it |
| `maximum_height` | `float` | the card ceiling; zero is unbounded and the rows scroll |
| `visible` | `bool` | whether the menu opens at all |

The declaration accepts `MenuItem` and `MenuSeparator` rows. A row binds either a shared
`command:` or a local `on_activated:` handler, never both. `id:` is the row identity, and the item
model documented above is available. A row carries only that item surface plus the common
`visible` and `tooltip`; other common node properties (alignment, opacity, borders, cast) are not
carried by a context-menu row (E0447), and only `on_activated` is wired as a handler (E0448). A
separator carries only its common `visible`. `if`/`Repeat` inside the declaration is rejected in
the first cut, because the rows are built when the menu opens.

The compiler lowers the declaration to native open-time builder code inside the component's
implementation unit. No layout node, facade member or binding sink is generated, so editing the
menu body or a row handler rebuilds only that unit. An authored `on_context_menu` handler and a
declaration are mutually exclusive; the handler is the host escape hatch.

The first consumer is [TextField](text-field.md#context-menu), which supplies the standard editing
group. The framework card, row model, keyboard traversal, semantics, accessibility publication and
popup placement are the same ones documented above.

## MenuBar and ToolBar

Horizontal strips that host controls. Both expose `padding`, `spacing`, `background` and
`corner_radius`, and place visible children start to end in the reading direction. `MenuBar` announces `SemanticRole::MenuBar`
and is the shell's top strip; `ToolBar` announces a semantic group and is the same container for
ordinary controls.

A `Menu` is a floating card, so it resolves the panel plate and the panel cast. A `MenuBar` and a
`ToolBar` are strips of window chrome, so they resolve the canvas plate; a preset that paints a
white card therefore leaves the toolbar and the menu bar grey, and an application can still author
`background` on either.

## Shortcut display

The item presents the one spelling the accelerator table owns. A shortcut declared with
`Modifiers{.command = true}` names the platform primary accelerator modifier: `ShortcutTable::display`
spells it `Cmd+S` on macOS and `Ctrl+S` on Windows and Linux, while raw input events keep `command`
bound to the physical Command/Meta key:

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
