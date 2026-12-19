# Components

The `.ui` language ships thirty layout elements: seventeen containers that arrange children, and
thirteen leaves that draw or edit. It also ships `ContextMenu`, a declaration-only element a capable
control owns. Every layout element carries the eight common properties below, and every element may
carry an `id`.

## Catalogue

| element | kind | one-line purpose |
| --- | --- | --- |
| [Column](column.md) | container | a vertical stack with spacing and padding |
| [Row](row.md) | container | a horizontal stack with spacing |
| [Padding](padding.md) | container | insets its child |
| [SizedBox](sized-box.md) | container | sizes or constrains its child, or acts as a spacer |
| [Stack](stack.md) | container | overlays its children |
| [Grid](grid.md) | container | equal cells in a grid |
| [Panel](panel.md) | container | a themed section with padding, face and border |
| [Card](panel.md) | container | the same themed section under the card spelling |
| [ScrollView](scroll-view.md) | container | a scrollable viewport over one content child |
| [ListBox](list-box.md) | container | a virtualized list of rows under one selection |
| [TabView](tab-view.md) | container | one page at a time under a tab strip |
| [Tab](tab-view.md#tab) | container | one page inside a TabView, labelled by the strip |
| [TabTitle](tab-view.md#tabtitle) | container | the icon or composed run a tab draws in the strip |
| [RadioGroup](radio-group.md) | container | one choice among radio buttons in a row or column |
| [MenuBar](menu.md) | container | the top strip that hosts menu items or menus |
| [Menu](menu.md) | container | an ordered set of menu items and separators |
| [ToolBar](menu.md#menubar-and-toolbar) | container | a horizontal strip that hosts controls |
| [Label](label.md) | leaf | a run of text |
| [Button](button.md) | leaf | a push control with a click signal |
| [MenuItem](menu.md#menuitem) | leaf | one menu row that invokes a shared command or a local action |
| [MenuSeparator](menu.md#menuseparator) | leaf | the rule between menu groups |
| [ContextMenu](menu.md#contextmenu) | declaration | the menu a capable control opens, attached rather than laid out |
| [ComboBox](combo-box.md) | leaf | a compact single choice with a popup list |
| [TextField](text-field.md) | leaf | an editable text field, or a scrolling multi-line editor |
| [Slider](slider.md) | leaf | a continuous value the user drags |
| [ProgressBar](progress-bar.md) | leaf | a read-only fraction of task progress |
| [CheckBox](checkbox.md) | leaf | a truth value the user toggles |
| [RadioButton](radio-group.md#radiobutton) | leaf | one choice inside a RadioGroup |
| [NumericStepper](numeric-stepper.md) | leaf | a bounded number with increment and decrement |
| [Canvas](canvas.md) | leaf | a drawing surface with a closed primitive vocabulary |
| [Image](image.md) | leaf | a retained picture scaled into its arranged bounds |

## Common properties

Every element exposes these eight, in addition to its own:

| property | type | effect |
| --- | --- | --- |
| `horizontal_align` | `align` | `Align.start`, `Align.center`, `Align.end`, `Align.stretch` on the horizontal screen axis; `start` and `end` are the leading and trailing edges of the tree's reading direction; the main axis in a `Row` |
| `vertical_align` | `align` | the same set on the vertical screen axis; the main axis in a `Column` |
| `visible` | `bool` | hide in place, keeping identity, bindings and state ([control flow](../ui-language/control-flow.md#visible-hide-in-place)) |
| `opacity` | `float` | dims the node and its subtree, where `1.0` is opaque |
| `border_width` | `float` | strokes a border around the node |
| `border_color` | `color` | the border stroke colour |
| `drop_shadow` | `Shadow` | a `Shadow { color, offset: Point { x, y }, blur }` cast under the node |
| `tooltip` | `string` | the hover text the window presents, which a labelled control also announces as its accessible description |

The tooltip appears after a half second of hover, reopens on an adjacent control within 50 ms, and
is flipped and clamped inside the window. A control with no other name announces the tooltip as its
accessible name instead ([Tooltips](../ui-language/tooltips.md)).

The alignment axes are screen axes. `start` and `end` follow the tree's reading direction, so
`end` is the left edge in a right-to-left tree ([Reading direction](../concepts/layout.md#reading-direction)).
In a `Row`, `horizontal_align` is the main axis and `vertical_align` the cross axis; in a `Column`
they swap. On the main axis, `Align.stretch` declares the child **flexible**: it absorbs spare
space and, when the fixed children overflow, it is measured against the space they leave. On the
cross axis, `stretch` fills the container's content extent. The patterns live under
[Layout](../concepts/layout.md#patterns).

## Identity

```text
Button { id: save_button; text: @tr("Save"); }
```

`id` is the element's authoritative identity — what automation, accessibility and semantic
keys address it by ([Components](../ui-language/components.md#identity)).

## Units

Length properties (`spacing`, `padding`, `font_size`, a viewport size, a canvas extent)
work in `px` — logical pixels that scale with display density. A `phx` literal is a physical
device pixel length resolved against the surface's scale factor when the binding evaluates or a
`Canvas` draw command is recorded; it is refused with `E0502` only in a module `global` or pure
`fn`, where there is no surface. See [Layout](../concepts/layout.md#units).

## Assignment is a binding

```text
Label { text: greeting; }            // binds to the property
Button { text: "press me"; }         // a literal sets once at construction
```

Every assignment with a source is an eager binding whose dependencies are declared at
compile time ([Expressions and bindings](../ui-language/expressions.md#assignment-with-a-source-the-binding-form)).
