# Albor

[![Documentation](https://img.shields.io/badge/docs-github%20pages-blue)](https://alborcore.github.io/albor/)
[![Release](https://img.shields.io/github/v/release/alborCore/albor)](https://github.com/AlborCore/albor/releases/latest)
[![License](https://img.shields.io/github/license/AlborCore/albor)](LICENSE)

[![Build Status](https://github.com/alborCore/albor/workflows/build/badge.svg)](https://github.com/alborCore/albor/actions)
[![Coverage](https://codecov.io/gh/AlborCore/albor/graph/badge.svg?token=TTLRYCEZ90)](https://codecov.io/gh/AlborCore/albor)

[![Language](https://img.shields.io/github/languages/top/AlborCore/albor)](https://github.com/AlborCore/albor)
[![Last commit](https://img.shields.io/github/last-commit/AlborCore/albor/main)](https://github.com/AlborCore/albor/commits/main)
[![Issues](https://img.shields.io/github/issues/AlborCore/albor)](https://github.com/AlborCore/albor/issues)
[![Pull requests](https://img.shields.io/github/issues-pr/AlborCore/albor)](https://github.com/AlborCore/albor/pulls)

**A cross-platform declarative UI framework for C++.**

Albor compiles a compact `.ui` declarative language directly to native C++ — no
interpreter, no reflection, no runtime UI evaluator in production builds. It pairs
conventional desktop controls with first-class support for high-throughput custom
rendering (schematics, CAD views, waveforms, plots), real multi-window behavior with
modality, and a two-stage render pipeline that never blocks the UI thread on drawing.

> **Status: pre-release.** The stable-tag blockers in [Status](docs/status.md#pre-release-scope)
> are closed; a stable tag is now a release decision, and the remaining contract gaps and
> enhancements are accepted pre-release limitations. macOS (AppKit + Metal) and Windows
> (Win32 + Direct3D) are implemented and built in CI; Linux ships Wayland (Tier 1) and
> X11 (Tier 2) with `render-albor` on Vulkan and the Blend2D CPU renderer, built with
> lavapipe and Weston/Xvfb in CI. `render-albor`, the in-repo GPU 2D renderer, draws
> shapes, retained resources, outlined text, shadows, composited layers and all
> Porter-Duff composition modes, and is gated against a software reference by a parity
> suite. The architecture and acceptance contract is
> [`docs/framework-design.md`](docs/framework-design.md).

## Why Albor exists

Albor was built out of concrete limitations hit while building a desktop application on
an existing declarative framework:

1. **A foreign-language runtime in the middle.** A Rust core under a C++ API means
   slow builds, extra binary size, and a real correctness hazard: on Apple Silicon, a
   C++ exception traversing the Rust boundary loses its RTTI, so the receiving C++
   code cannot catch it by type — which forces the runtime to be dynamically linked.
   Albor is pure C++ end to end: one language, one toolchain, static linking, one
   exception model.

2. **Custom rendering stopped at the abstraction.** Applications with domain-specific
   views — a circuit schematic editor is the motivating case — need direct access to
   the native surface, or a way to issue retained drawing commands that the renderer
   replays without going through a universal drawing API. Albor's render contract
   (`CustomRenderNode`, retained `LineBatch` / `PathResource` / `PictureResource`
   resources) is designed for exactly this workload, and the surface level is a
   supported, documented extension point rather than a workaround.

3. **No dialogs.** Without window roles and modality, every feature of an application
   collapses into one large single-window UI. Albor treats window roles, modality and
   close-request handling as core window behavior (§5), so dialogs are dialogs.

## Design pillars

These are non-negotiable invariants (BDG-NN in the design contract); violating any of them
is a defect, not a style choice:

- **No interpreter in Release (BDG-01).** Production builds contain no `.ui` parser, no
  IR evaluator, no type registry, no property-by-name reflection. `.ui` compiles to
  native C++.
- **Two-stage frame (BDG-06).** The UI thread runs layout and records an immutable
  `FrameScene`; a render thread executes it. Render execution never calls application
  code.
- **Immutable snapshots cross threads (BDG-06).** Application data reaches custom nodes
  and bindings as `std::shared_ptr<const T>` in an observable `Snapshot<T>`; workers
  never mutate live UI objects.
- **No platform or renderer types in public headers (BDG-08).** Rendering, windowing,
  text shaping and property storage sit behind stable interfaces, so any subsystem can
  be swapped without breaking application code.
- **The manifest is the single source of truth (BDG-07).** Native C++ components exposed
  to `.ui` are declared in native manifests; the C++ glue is generated, and the
  compiler never parses application headers.
- **Explicit identity (BDG-05).** A node's author-assigned `id:` is its authoritative
  identity; generated keys are correlation hints only.
- **Concrete, non-virtual facades (§11).** Generated public headers expose a stable
  interface over a private implementation — never an abstract base with virtual
  dispatch.
- **Dev/Test features are excluded at link time, never with `#ifdef` (BDG-03).** Class
  layout is byte-identical across Release, Dev and Test.

## The language

```
component GreetingPanel {
    in property<string> user_name: "World";
    inout property<int> click_count: 0;

    signal run_clicked();

    Column {
        spacing: 12px;
        padding: 16px;

        Label {
            text: @tr("Hello, ") + user_name + "!";
            font_size: 18px;
        }

        Row {
            spacing: 8px;

            Button {
                id: increment_button;
                text: @tr("Increment");
                on_clicked: {
                    click_count = click_count + 1;
                    run_clicked();
                }
            }

            Label {
                text: @tr("Count: ") + string(click_count);
            }
        }
    }
}
```

The compiler generates a concrete facade class per component — properties, signals and
children as a stable, non-virtual interface — and rebuilds only the translation units
that actually changed when a `.ui` body is edited (§14.3).

## Starting an application

An application names a window and the component it shows. It does not name a renderer, a
platform adapter or a text engine: each backend installs itself at load, so **linking is the
selection** (§5.3, §6.3, §9.1). A normal consumer links the framework's default target:

```cmake
target_link_libraries(my_app PRIVATE albor)
```

`albor` carries the platform adapter, text engine, widgets, accessibility, i18n and the
recommended GPU renderer. Link `albor-blend2d` instead for the portable CPU renderer. The
target map and the advanced composition escape hatch are on
[Consuming Albor](docs/consuming.md).

```cpp
#include "albor/application/application.h"
#include "greeting_panel.h"

int main() {
    albor::Application& application = albor::Application::instance();

    albor::WindowOptions options;
    options.title = "Albor — Greeting";
    options.size = albor::Size{800.0f, 600.0f};

    // the application builds the component over the engines it owns and hands the facade back
    albor::GreetingPanel* panel = nullptr;
    const albor::WindowHandle handle = application.create_window(options, panel);
    if (!handle.valid()) {
        std::fprintf(stderr, "greeting: the window could not be created\n");
        return 1;
    }

    panel->set_on_run_clicked([] { /* react to the signal */ });
    return application.run();
}
```

`run()` returns when the last main window closes (§4.1). A window may also be added while
the loop is running, from a task or a timer; the run still ends with the last one.

`albor::MainWindowConfig` carries the per-window choices: the clear `background`, an
`always_render` escape hatch for a tree that draws non-reactive state, and a `scene_source` for
an application that owns its `FrameScene` and brings no tree at all. A retained tree renders on
invalidation by default; `always_render` is the exception, not the setup step. `application.set_frame_hook`
installs work that runs between a window's build and its submit; `application.set_input_handler`
observes the event **after** the tree has answered it, `event.handled` included (§8.3).

`application.root(handle)` hands out the tree a window drives, for a host that installs a
theme over it or reads its identity. The raw APIs stay public and documented as the escape
hatch: `application.stage(handle)` reaches the wiring itself, and
`create_window(options, RootBuilder)` builds a tree imperatively.

## Linking the dev runtime

`albor-devrt-auto` is the whole switch. An application that links it gets hot swap of
`.ui` structure and property values; an application that does not is unaffected, and a
reference to the extension from a Release target **fails to link** rather than compiling away
(§12, BDG-01, BDG-03). No application code changes between the two, and the framework itself
knows nothing about the extension beyond the registration hooks present in every build.

Complete, buildable versions live in [`examples/`](examples/) — a hand-built reactive
counter, a manifest-driven chart with custom line-batch rendering, the compiled
`GreetingPanel` above, the shared-command example, the application-icon and
vertical-slice samples, and the same window linked against each in-repo renderer
(`hello-world-albor` for the GPU backend, `hello-world-blend2d` for the raster one).
The examples table in [Getting started](docs/getting-started.md#the-examples) lists
each target's platform support.

## What is implemented

| area | state |
| --- | --- |
| application, event loop, tasks, timers | done (§4) |
| startup facade: one call wires window, surface, pipeline, executor and input | done (§4.1, §6.1) |
| window roles, modality, close request and explicit chrome flags | done (§5.1, §5.2, BDG-10) |
| application icon and identity, including embedded icon assets | done (§5.3, BDG-10) |
| native file dialogs on macOS, Windows and Linux portals | done (§5.3, §8.3) |
| dev runtime extension: self-installing, patches a live tree in place | done (§12.1) |
| macOS platform: AppKit window, display-link pacing, input, clipboard, file dialogs, appearance | done (§5) |
| `render-albor` GPU backend: fills, strokes, outlined text, retained resources, images, shadows, layers, fill rules, 11 composition modes | done on macOS, Windows and Linux (§6.2, BDG-09) |
| software reference (Blend2D + HarfBuzz glyph atlas) and Blend2D windowed backend | done (§6.3) |
| GPU/software parity suite, headless CI | done (§13.2) |
| reactive properties, eager-push binding engine, snapshots | done (§7) |
| ui tree, components, event routing, focus | done (§8) |
| measure/arrange layout: Row, Column, Padding, SizedBox, Stack, Grid, Panel, ScrollView, ListBox, TabView, RadioGroup, MenuBar, Menu and ToolBar | done (§8.2) |
| reading direction: locale-driven right-to-left mirroring across containers | done (§8.2, §9.2) |
| physical pixel lengths (`phx`) resolved against the surface scale | done (§6, §11) |
| standard elements: thirty layout elements (seventeen containers and thirteen leaves, including MenuBar, Menu, MenuItem, MenuSeparator, ToolBar, SizedBox, TabView, RadioGroup and NumericStepper), plus the declaration-only ContextMenu | done (§8) |
| menu system: shared-command rows, local actions, submenus, keyboard traversal, type-ahead, scrolling, themed metrics and accessibility | done (§8.3, §10.1, §18.2) |
| tooltips: universal `tooltip` property, hover lifecycle and accessibility | done (§5.1, §8.3, §10.1) |
| TextField: multi-line editing, line numbers, styled ranges, follow-end scrolling and declarative context menu | done (§8.3) |
| text clipboard on macOS, Windows, Wayland and X11 | done (§8.3, BDG-10) |
| semantic tree, explicit keys, semantic provider | done (§10.1) |
| `.ui` compiler, manifest, glue generator, codegen | done (phase 4, §11) |
| text shaping (HarfBuzz + ICU bidi), embedded and platform font resolution, i18n catalog and locale direction | done (§9) |
| animation engine, theme system and widget states | done (§7.3) |
| inspector, LSP, preview host, automation core, MCP adapter | done (Dev/Test only, phase 5) |
| accessibility: macOS NSAccessibility, Windows UI Automation and Linux AT-SPI bridges | done (§10.2, BDG-10) |
| Win32 platform: window, clipboard, event loop, text encoding, file dialogs, named-pipe automation | implemented and built in CI; Direct3D backend ships (§5.3) |
| Wayland and X11 platforms with the Vulkan and Blend2D renderers | implemented; the Linux CI jobs run the offscreen suite on lavapipe and the windowed suite under Weston and Xvfb. |
| out-of-process dev service that delivers definitions to the extension | accepted pre-release limitation (GAP-03) |

## Building

Requirements: C++20, CMake ≥ 3.28 with Ninja, [vcpkg](https://vcpkg.io) (manifest mode;
dependencies are pinned in [`vcpkg.json`](vcpkg.json)).

The supported runtime floors and the build baselines that enforce them are pinned:

| platform | runtime floor | build baseline |
| --- | --- | --- |
| macOS | 13.3 | `macos-15`, Xcode 16.4 |
| Windows | Windows 10 1809 (build 17763); VC++ 2015-2022 redistributable | `windows-2022`, VS 2022 / MSVC 14.44, Windows SDK 10.0.22621.0 |
| Linux (Wayland Tier 1, X11 Tier 2) | RHEL/Alma 9+ (glibc 2.34, GLIBCXX 3.4.29, CXXABI 1.3.13, Wayland 1.21) | `ubuntu-24.04` current; `almalinux:9` baseline |

On Linux the adapter needs the Wayland, xkbcommon, XCB, Vulkan and Pango/Cairo/D-Bus development
packages; libdecor and the Wayland protocol XMLs are vendored, so there is no libdecor
package, runtime plugin or CMake flag. [`docs/linux.md`](docs/linux.md) carries the package
list, the Alma 9 container and `build/check-linux-floor.sh`.

```sh
cmake --preset debug          # configure (fetches vcpkg dependencies)
cmake --build --preset debug  # build
```

Unit tests are built into `./.build-debug/tests/albor-tests` — run that executable
directly.

## Consuming as a package

Third-party projects install the framework through vcpkg. The port ships inside this
repository (`ports/albor/`) and a consumer wires it as an overlay until a registry carries
it; the default install carries the recommended GPU runtime, and the `blend2d` feature adds
the portable CPU renderer:

```json
{ "dependencies": [{ "name": "albor" }] }
```

```cmake
find_package(albor CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE albor)
```

The consumer's manual, from a first window to renderer features, is
[Consuming Albor](docs/consuming.md).

## Releases

Merging a pull request never publishes a release. Publishing a **GitHub Release for a stable
`vX.Y.Z` tag** is the only trigger that prepares the vcpkg package; the automation creates no tag
and merges nothing.

1. **Merge normal PRs** as needed. `build` and `port` run as usual, with no release side effects.

2. **Publish a GitHub Release** for `vX.Y.Z` from `main`. The tag itself must be stable
   `vX.Y.Z`, because the package version must parse as a CMake project version. A draft never
   runs; a published prerelease runs the same preparation when its tag is stable.

3. **The package PR** — the [`release`](https://github.com/AlborCore/albor/blob/main/.github/workflows/release.yml)
   workflow opens one PR that:

   - writes the port's `version-semver` as `X.Y.Z`,
   - writes the project's default `ALBOR_VERSION` as `X.Y.Z`,
   - pins `ports/albor/portfile.cmake` `REF` to the published tag's commit.

   The root `vcpkg.json` is a development manifest and is not a release version site, so the vcpkg
   dependency cache key stays stable across releases. The PR runs the full CI plus the full port
   matrix, because it changes packaging paths.

4. **Review and merge the package PR.** The pin names the tagged commit, which is immutable, so the
   package needs no hash of a tree that does not exist yet.

The tag may predate the package PR by design: the tagged tree keeps its previous default version, and
the port passes its own version to the build as `-DALBOR_VERSION`. The installed CMake package and the
vcpkg port both report the published release version.

Retrying a published release, or backfilling an existing tag, uses the same preparation and still
creates no tag:

```sh
gh workflow run release.yml -f tag=v0.0.1
```

The workflow is idempotent: an already prepared `main`, or an open package PR, is left alone.

One-time repository setting:

- the **`RELEASE_PAT` secret** — a token with `contents: write` and `pull-requests: read/write` on this
  repository. The automation opens its PR with it, because events raised by the default `GITHUB_TOKEN`
  do not trigger the repository's CI. It never creates tags.

[`build/check-port.sh`](build/check-port.sh) enforces the contract on every run: the port's version
equals the project's default version, the dependency matrices agree (project / port / fixture, per
feature), and the pinned `REF` names a commit that exists on GitHub.

## Documentation

- [`docs/`](docs/index.md) — the user guide, including
  [Consuming Albor](docs/consuming.md) for third-party applications.
- [`docs/status.md`](docs/status.md) — per-platform support levels, CI toolchains and the accepted
  pre-release limitations.
- [`docs/framework-design.md`](docs/framework-design.md) — the architecture and acceptance
  contract; the single source of truth for boundaries, module ownership and open gaps
  (`BDG-NN`, `GAP-NN` and `§N` are cited throughout code and reviews).
- [`STYLE-GUIDE.md`](STYLE-GUIDE.md) — code style rules enforced by
  `build/check-format.sh`.
- [`AGENTS.md`](AGENTS.md) — the contract for AI agents working in this repository.

## License

[Apache License 2.0](LICENSE)
