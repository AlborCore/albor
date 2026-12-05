# Rendering

Albor draws through a **two-stage frame**: the UI thread builds an immutable description of
what to show, and a render thread executes it. Drawing never blocks input, and the render
thread never calls application code.

## The two stages

1. **Scene build (UI thread).** Layout resolves if anything invalidated it; then every node
   records its draw work into a `FrameScene` — an immutable, self-contained description:
   geometry, paints, text runs, custom-node resources.
2. **Scene execution (render thread).** The render thread replays the scene against the
   window's surface. It touches the scene and the GPU, and nothing else — no application
   callback, no property, no widget.

Because the scene is immutable, a frame can be built while the previous one is still being
presented, and no lock protects a drawing structure: ownership simply moves.

## Damage regions

An invalidation records the area that changed, not only the fact that something did. The
frame then carries a damage region, and both stages use it:

- **Scene build** asks the surface whether it keeps its target between frames
  (`RenderSurface::retains_target`). When it does, the build skips the subtrees that cannot
  reach the damage and records only the commands that do, so the scene carries a handful of
  draws instead of the whole tree. When it does not, the whole tree is recorded, because a
  surface that repaints every pixel needs every command.
- **Scene execution** replays the scene clipped to the damage region and replaces only those
  pixels, loading the retained target instead of clearing it. A scene whose command list was
  culled is refused (`FrameOutcome::RefusedNoRetention`) by a surface that cannot retain its
  target, and the pipeline rebuilds it whole — a culled scene never reaches a surface that
  would leave the rest stale.

A resize, a measure pass, a transparent window background, and the first frame after a target
is allocated always fall back to a whole frame. A stage-one culled scene is therefore an
optimisation of the same result, never a second set of visibility rules.

## Backends

Rendering sits behind a stable interface; the backend is **selected by linking**:

- **`albor`** is the normal application target. It carries the recommended GPU backend,
  `render-albor` (Metal on macOS, Direct3D 11 on Windows, Vulkan on Linux), and installs it at load.
- **`albor-blend2d`** carries the portable Blend2D CPU backend instead. It is the renderer
  choice for an application that does not want the GPU path.
- **Advanced targets** are available for a deliberate composition:
  `albor-render-albor-auto`, `albor-render-blend2d-auto`, and `albor-render-software-auto`.
  The software reference is built for the Test configuration and is the parity reference.

A normal application links one of the two public targets and never adds a second platform,
text or renderer target. The complete target map is on [Consuming Albor](../consuming.md).

Application headers never see a backend type. The `RenderContext` a custom node receives is
the portable surface.

## Drawing in `.ui`: Canvas

A `Canvas` hands its surface to a small closed drawing vocabulary:

```text
Canvas {
    width: 380px;          // the intrinsic size the canvas reports to layout
    height: 20px;

    draw: {
        fill_rect(0, 0, canvas_width, canvas_height, #D4D6DE);
        fill_rect(0, 0, canvas_width * level, canvas_height, #0A82FF);
        fill_rounded_rect(2, 2, canvas_width - 4, canvas_height - 4, 4, #0A82FF);
    }
}
```

- `fill_rect(x, y, width, height, color)`
- `stroke_rect(x, y, width, height, stroke_width, color)`
- `fill_rounded_rect(x, y, width, height, radius, color)`
- `stroke_rounded_rect(x, y, width, height, radius, stroke_width, color)`
- `stroke_line(x1, y1, x2, y2, stroke_width, color)`
- `fill_circle(center_x, center_y, radius, color)` and `stroke_circle(..., stroke_width, color)`
- `draw_text(text, x, y, font_size, color)` and `draw_image(@image("asset.png"), x, y, width, height, color)`
- `measure_text(text, font_size)` returns the run width, so a label can place the content after it
- `canvas_width` and `canvas_height` are the canvas extent, in logical units, read-only
  inside the block.
- Coordinates are relative to the canvas corner. The block is installed once and runs every
  frame, reading current property values, so the example above is a live progress meter driven
  by `level`.

The vocabulary is deliberately closed: a compact drawing set, not a universal drawing API.
Anything with expensive retained content belongs in a **custom render node**.

## Custom rendering from C++

For domain-specific views — schematics, CAD, waveforms — a component owns its drawing
directly. A `CustomRenderNode` implements the render contract and records **retained
resources** the renderer keeps alive across frames:

```text
LineBatch        // batches of lines with a shared style
PathResource     // a retained path
PictureResource  // a retained recorded picture
ImageResource    // a retained image
MeshResource     // a retained textured triangle mesh
GlyphOutline     // a retained embedded-font outline
```

A picture that carries embedded text needs the outline resolver the text engine provides:
take `TextEngine::glyph_outline_resolver()` and pass it to
`PictureRecorder::set_outline_resolver` before `draw_text`. The recorder expands each embedded
glyph into a retained `GlyphOutline` command, so the picture replays on every backend without
reshaping text (§6.2, §9.1). Without a resolver the recorder keeps a raw text command, which only
a backend that resolves the face by content hash can draw.

The resolver is borrowed: its captures must outlive the recorder, and it is called synchronously
on the thread that records the picture. A recorder driven by a worker needs a resolver owned by
that worker, or one that is thread-safe; do not share a provider another thread is shaping with.

The node's draw happens on the render side of the two-stage frame through the `RenderContext`
— the same portable surface the software backend implements, which is what makes the
GPU/software parity suite meaningful. The `chart` example (`examples/chart/`) is the
reference: a manifest-declared `WaveformView` that receives an immutable waveform snapshot
and publishes a `selection_changed` signal.

The data rule that makes this safe: application data reaches a render node as an immutable
`Snapshot<T>` — `std::shared_ptr<const T>` — published from the owning thread. Nothing
mutable crosses, and the render thread never waits.

## What the window owns

The application sets a window's clear colour through the same surface the theme reads:

```cpp
application.set_window_background(handle, controller.theme().surface());
```

The frame pipeline, the surface and the executor are wired by the one
`create_window` call — a host names a window and a component, never a renderer
([Consuming Albor](../consuming.md)).
