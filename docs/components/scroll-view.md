# ScrollView

A container that gives its single content child a viewport the user can scroll — and, at
scale, a virtualized window over a large list.

## Properties

| property | type | default | notes |
| --- | --- | --- | --- |
| `viewport_width` | `float` | `0` | the outer width; a bar that reserves a gutter takes it from the content, while an overlay bar does not; `0` follows the width the parent offers; accepts `px` |
| `viewport_height` | `float` | `0` | the outer height; `0` follows the height the parent offers; accepts `px` |
| `overscan` | `float` | `0` | extra extent rendered past each edge to hide populate cost; accepts `px` |
| `offset` | `float` | `0` | the current scroll position |
| `scrollbar` | `scrollbar` | `Scrollbar.as_needed` | `Scrollbar.as_needed`, `Scrollbar.off`, `Scrollbar.on` |
| `row_height` | `float` | `0` | the row pitch a virtualized `Repeat` lays out with, which must be non-zero to virtualize; accepts `px` |

Plus the [common properties](index.md#common-properties).

## Signals

| signal | parameters | raised when |
| --- | --- | --- |
| `scrolled` | `offset: float` | the scroll position changes |

## Children

Exactly one content child — the surface that scrolls. Put a [Column](column.md) or a
virtualized [Repeat](../ui-language/control-flow.md#virtualized-scrolling) inside it.

## Example

```text
component TaskList {
    in property<vector<Task>> tasks;

    ScrollView {
        id: task_scroller;
        viewport_height: 320px;
        row_height: 24px;
        scrollbar: Scrollbar.as_needed;

        // virtualized: only visible rows are constructed
        Repeat(task in tasks) {
            Label { text: task.title; }
        }

        on_scrolled: {
            // offset is available to handlers like any other signal parameter
        }
    }
}
```

## Filling the space a parent leaves

An undeclared axis follows the extent its parent offers. Inside a `Row` or `Column`, the view
must also declare the parent's main axis as `stretch`, otherwise it is a fixed child and the
parent overflows:

```text
Row {
    Column { /* fixed sidebar */ }

    ScrollView {
        horizontal_align: Align.stretch;   // take the width the sidebar leaves
        scrollbar: Scrollbar.as_needed;
        Column { /* page content */ }
    }
}
```

In a `Column`, the equivalent declaration is `vertical_align: Align.stretch`. A declared
`viewport_width` or `viewport_height` is a measure preference: it sizes the view during the
measure pass, but the bounds the parent arranges are final. A stretched view therefore fills
the width or height the parent places it in, even when it declared a smaller extent.

## Filling the viewport's cross axis

A `ScrollView` scrolls vertically, so the horizontal axis is the cross axis. The content
fills the content viewport — the bounds less a reserved bar gutter — even when it measures
narrower, which keeps a page of cards the same width instead of shrink-wrapping to its
widest row. This is the same cross-axis rule `Row`, `Column`, `Panel` and `SizedBox` follow.

An alignment authored on the content child opts out: `Align.start`, `Align.center` and
`Align.end` keep the measured width, capped at the content viewport, and place it on the
axis. An unset alignment, or an explicit `Align.stretch`, fills the viewport. The content is
still measured against the full content viewport when it opts out, so its text wraps at the
viewport width rather than at its own narrower width.

```text
ScrollView {
    Column { /* page content — fills the viewport width */ }
}

ScrollView {
    Column {
        horizontal_align: Align.center;   // keeps the measured width and centres it
    }
}
```

## Virtualized scrolling

At scale a `Repeat` over a `ScrollView` virtualizes: it constructs rows for the visible
window plus the `overscan` band, keys them by the record's `key`
([Records](../concepts/native-components.md#records)), and recycles them as the offset moves.
That is what keeps a ten-thousand-row list at a constant node count.

The `key` field is not decoration: a background update that only changes one row's fields
reuses the existing element and rebinds it, rather than rebuilding the list.

## Notes

- The bar follows the preset's policy. By default it occupies a reserved gutter on the trailing
  edge, which a right-to-left tree puts on the left, rather than painting over the content:
  `viewport_width` is the outer extent, so while a bar is shown the content area is
  `viewport_width` less the bar width, and the content never needs a trailing
  margin of its own. `Scrollbar.off` returns the full width to the content. A preset may instead
  ask for an overlay bar (`scrollbar_overlay`): the bar then paints over the content, reserves no
  gutter, widens while the pointer is on the view or the thumb is dragged
  (`scrollbar_hover_extent`), and stands `scrollbar_overlay_inset` off the edge it sits on. The
  macOS preset takes that path; the fluent and derived presets keep their gutter.
- An `as_needed` bar decides its gutter from a full-width probe and keeps it for that layout,
  even if the narrowed remeasure no longer overflows. Re-deciding would oscillate for content
  whose height shrinks when it is narrowed (an aspect-scaled image, for example): the
  full-width probe overflows, the narrower pass fits, and dropping the gutter would restore
  the overflow on the next measure. An overlay bar runs no narrowed pass, because it never takes
  a gutter from the content.
- `viewport_width` and `viewport_height` resolve independently in the measure pass: a positive
  axis takes its extent and is clamped into the parent, while a zero or negative axis follows
  the space the parent offers. Arrange uses the bounds the parent placed, so a stretched view
  fills that space even when it declared a smaller extent. To take the leftover inside a `Row`
  or `Column`, declare `Align.stretch` on that main axis
  ([above](#filling-the-space-a-parent-leaves)).
- A child's `horizontal_align` follows the tree's reading direction, and a vertical bar stays on
  the trailing edge, which is the left edge in a right-to-left tree
  ([Reading direction](../concepts/layout.md#reading-direction)).
- `overscan` trades a band of pre-built rows against visible populate cost; it is measured
  in the same units as the viewport.
- A positive wheel delta scrolls toward the start and a negative one toward the end. A
  fine-grained delta moves by its own distance; a notched wheel moves by the themed line
  extent.
- A nested `ScrollView` chains the wheel: the inner viewport claims a notch only while it
  moves. When the content fits, or the offset is already at the end the notch turns toward,
  the event is left to the surrounding tree, so an enclosing viewport or the application can
  take it. A notch that moves the content is consumed whole.
- `Scrollbar.on` forces the rail even when it is not needed; `Scrollbar.off` removes it —
  useful when a custom indicator is drawn instead.
- `row_height` is the pitch virtualization assumes; a row whose measured height differs
  still scrolls correctly, but the window estimate is the row height.
- A multi-line [TextField](text-field.md) owns its viewport: it does not need a `ScrollView`,
  and a `ScrollView` whose content child is the field measures it against the viewport, leaving
  the wrapper with nothing to scroll. The wrapper is inert rather than harmful. A field nested
  inside a container the view scrolls is measured by that container, so it grows to its run.
