# Consuming Albor

This page is for an application that uses Albor as a library. The framework owns the
composition of its platform, text and rendering implementations; an application chooses a
widget tree and, when it needs to, a renderer.

## The target you link

Normal applications link one target:

```cmake
target_link_libraries(my_app PRIVATE albor)
```

`albor` is the recommended runtime. It carries the platform adapter, HarfBuzz text shaping,
the widget and layout set, accessibility, internationalization, resources, and the
recommended GPU renderer. The platform adapter, text engine and renderer are selected at
configure time; there is one platform per build and no runtime backend choice.

The portable CPU choice keeps everything except the renderer the same:

```cmake
target_link_libraries(my_app PRIVATE albor-blend2d)
```

| target | renderer | availability |
| --- | --- | --- |
| `albor` | `render-albor` GPU on macOS, Windows and Linux (Vulkan) | macOS, Windows, Linux Wayland and Linux X11 |
| `albor-blend2d` | Blend2D CPU rasterizer | macOS, Windows, Linux Wayland and Linux X11 |
| advanced `-auto` targets | explicit choice, see below | where the module is built |

The umbrella is offered only where a desktop platform adapter exists: macOS, Windows,
Linux Wayland and Linux X11 today. The Linux adapters need the Wayland, xkbcommon,
XCB and Pango/Cairo/D-Bus development packages, and the `albor` umbrella carries
`render-albor` on Vulkan when the Vulkan loader is present, with Blend2D as the fallback.
On a host without a desktop adapter, use the granular targets below for a headless or
test application.

## A minimal consumer project

```cmake
cmake_minimum_required(VERSION 3.28)
project(my_app LANGUAGES CXX)

# the fetched copy builds the framework and nothing else; set these before MakeAvailable
set(ALBOR_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ALBOR_TESTS OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(albor
    GIT_REPOSITORY https://github.com/AlborCore/albor.git
    GIT_TAG        <tag-or-commit>)   # never a moving branch
FetchContent_MakeAvailable(albor)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE albor)
```

`ALBOR_EXAMPLES` and `ALBOR_TESTS` already default to off when Albor is not the top-level
project, so the explicit settings above are optional; they document the choice.

This exact route — a pinned commit fetched from GitHub, a `.ui` component built by
`albor_build_ui_component`, and the `albor` umbrella — is exercised by the `fetch consumer`
job in `port.yml` against `tests/fetch-consumer/`. A consumer that vendors the sources with
`add_subdirectory` uses the same targets and helpers without the fetch step.

From a framework checkout the same fixture is an explicit CMake target, not part of the default
build (it would fetch the framework during its own configure):

```sh
cmake --preset debug
cmake --build --preset fetch-consumer
```

The target pins the checkout's current `HEAD`; that commit must already be pushed to GitHub, or
pass `-DALBOR_FETCH_TAG=<commit>` when configuring. `ALBOR_FETCH_REPOSITORY` selects the remote for
a fork.

The framework targets publish the include root the public headers live under, so a consumer
does not add `target_include_directories` for `albor/application/application.h` or a generated
component header.

## The vcpkg package

The published route names one dependency and consumes the installed package, which is how
the registry consumer will run one day:

```json
{
  "name": "my_app",
  "dependencies": [{ "name": "albor" }]
}
```

```cmake
find_package(albor CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE albor)
```

`albor` installs the recommended runtime: platform adapter, HarfBuzz, widgets, layout,
accessibility, i18n, resources and the in-repo GPU renderer. The portable renderer is a
package feature on macOS and Windows, where a plain install carries no Blend2D binaries.
The Linux package carries Blend2D by default as the portable fallback and the software
reference, while `albor` itself carries the Vulkan backend when it was configured:

| feature | what the package gains |
| --- | --- |
| *(`none`)* | `albor`, the recommended runtime; on Linux it also builds Blend2D by default as the fallback and software reference |
| `blend2d` | `albor-blend2d`, the portable CPU renderer umbrella, on every platform that builds it |

Until the framework sits in a vcpkg registry, the port ships inside the repository
(`ports/albor/`) and a consumer wires it through an overlay:

```json
{
  "overlay-ports": ["../albor/ports/albor"],
  "overlay-triplets": ["../albor/.triplets"]
}
```

The same overlay answers the pinned release once one exists — the port's `REF` names the
release commit, which `build/check-port.sh` verifies — so an overlay consumer of a pinned
release is not looser than a registry one. The `.ui` helpers and the codegen drivers land with the package, so `albor_build_ui_component`
works in the installed mode exactly as in the source mode described below.


## Choosing the renderer

This is the only renderer decision a normal application makes. Both targets carry the same
runtime, so switching renderers does not change application code.

| target | when to use it |
| --- | --- |
| `albor` | the default: GPU rendering through the in-repo backend |
| `albor-blend2d` | a portable CPU path, or a platform where the GPU backend is not the recommended default |

In the vcpkg route the renderer choice is the package feature as well as the link target:
`albor-blend2d` exists once the `blend2d` feature is installed. In the source route the
portable backend builds by default, and `ALBOR_RENDERER_BLEND2D` trims it for a smaller build.

Do not link both, and do not add a second renderer target to an umbrella target. Backends
install themselves at load through whole-archive registration; two renderers in one binary
compete for the same registration and produce duplicate or ambiguous output.

## What the default carries

The non-render half is shared by `albor` and `albor-blend2d`:

| module | why it is in the default |
| --- | --- |
| `albor-platform-auto` | the platform window, input and event loop adapter |
| `albor-text-auto` | HarfBuzz shaping and font resolution |
| `albor-layout`, `albor-widgets` | containers and the standard widget set |
| `albor-accessibility` | the platform semantic/accessibility bridge |
| `albor-i18n` | translation catalogs and locale reading-direction reporting, which text shaping and every container follow ([Concepts](concepts/i18n.md#direction)) |
| `albor-resources` | image and font resource registries |
| `albor-application`, `albor-ui`, `albor-runtime`, `albor-render` | the runtime closure those modules need |

The runtime modules arrive transitively. An application should not name them.

## Advanced composition

An experienced consumer can replace any recommended implementation by linking the
underlying targets directly. The framework's public building blocks are:

| target | carries |
| --- | --- |
| `albor-platform-auto` | the selected desktop platform adapter (`-macos-auto`, `-windows-auto`, `-wayland-auto` or `-x11-auto`) |
| `albor-platform-macos-auto` | AppKit window, input and display-link pacing |
| `albor-platform-windows-auto` | Win32 window, input and event loop |
| `albor-platform-wayland-auto` | Wayland window, input, xdg-shell, activation and decorations |
| `albor-platform-headless-auto` | the headless platform for tests and CI |
| `albor-text-auto` | the recommended text engine |
| `albor-text-harfbuzz-auto` | HarfBuzz shaping, line breaking and font resolution |
| `albor-layout` | the measure/arrange contract and containers |
| `albor-widgets` | Button, Label, TextField, Slider, CheckBox, RadioButton, RadioGroup, NumericStepper, Canvas, Image, ListBox, ScrollView, ProgressBar, TabView and the containers |
| `albor-accessibility` | the semantic/accessibility bridge |
| `albor-i18n` | translation catalogs and locale reading-direction reporting, which text shaping and every container follow |
| `albor-resources` | image decoding, the image registry and the font registry |
| `albor-application` | application lifecycle, tasks, timers and window wiring |
| `albor-ui` | the UI tree, components, event routing and scene build |
| `albor-render` | the portable rendering HAL, frame scene and pipeline |
| `albor-render-albor-auto` | the in-repo GPU backend (Metal, Direct3D 11 or Vulkan) |
| `albor-render-blend2d-auto` | the Blend2D CPU backend |
| `albor-render-software-auto` | the Test-configuration software reference |
| `albor-devrt-auto` | the Dev hot-swap extension |
| `albor-automation-auto` | the Dev/Test automation host |
| `albor-preview` | the preview host and language-facing preview objects |
| `albor-language-server` | the LSP implementation |

`albor-compiler`, `albor-manifest`, `albor-language-server`, `albor-preview` and
`albor-inspector` are development tools, not runtime dependencies of a shipped application.
The `albor-lsp` executable is the stdio transport around the language server; it is also a
development tool. The alloc probe is test-only and is not part of the consumer surface.

A composition that keeps the default platform and text engine but chooses another
renderer is:

```cmake
target_link_libraries(my_app PRIVATE
    albor-platform-auto
    albor-text-auto
    albor-layout
    albor-widgets
    albor-accessibility
    albor-i18n
    albor-render-blend2d-auto)
```

The same rules apply to every composition:

- Exactly one text engine and one renderer may be linked. On Linux the umbrella links both
  the Wayland and X11 adapters and selects one at run time.
- The `-auto` targets are whole-archive targets, because their translation units register
  themselves at load. Link the target, not the raw archive.
- Do not combine `albor` or `albor-blend2d` with another platform, text, or renderer target.
  The umbrella already names them, and the second copy duplicates the registration.
- The debug/test build configurations use different registrations; keep the matching
  configuration for every target in one application.

## Windows and dialogs

A window is created through `Application::create_window`. `WindowOptions` names its role
(`Normal`, `Dialog`, `Tool`, `Popup`), its modality (`None`, `WindowModal`, `ApplicationModal`)
and the parent it belongs to. Role and modality are separate (§5.2): the role is the native
window style, the modality is a framework constraint enforced before any event reaches a stage.

- `WindowOptions` carries four creation-time chrome flags: `resizable`, `minimizable`,
  `maximizable` and `closable`. Unset flags follow the role defaults: `Normal` offers all four,
  `Dialog` is fixed with close only, `Tool` resizes and closes, and a `Popup` is borderless.
  Explicit values always win; an explicit `resizable: false` keeps the fixed frame of move and close
  unless `minimizable` is set. `maximizable` requires `resizable`, and a `Popup` refuses chrome
  overrides. `closable: false` removes the title-bar close action only, so the application provides
  another exit path. On Wayland server-side decorations and on X11 window managers that ignore
  Motif hints, the window manager may still draw an action the chrome removed; on Windows the
  title-bar close action is disabled rather than hidden. The framework pins the extent when the
  frame is not resizable, and the platform notes the residual.
- `WindowModal` blocks its parent window; `ApplicationModal` blocks every other window that was
  already open. A modal never blocks a newer window or one that descends from it, which is what
  keeps the newest dialog interactive.
- A child window closes with its owner. The owner's own close is vetoable once through
  `Application::set_close_handler`; a granted close cascades, a vetoed one leaves the subtree open.
- A `Dialog` also follows `WindowOptions::dialog`, a `DialogConventions` record with
  `escape_dismisses`, `return_invokes_default` and `focus_first_control`. Escape runs the control
  marked `cancel: true` or, when the tree names none, asks to close through the same veto path.
  Return runs the control marked `default: true` when the focused control declined the key.
  Declaring a non-default record on another role is refused by validation.
- A dialog created with `visible: false` is not activated when it is created, which is how a host
  seeds it before the first frame; `Window::show()` activates it afterwards.
- `Application` installs every per-window handler when it creates a window, so an application
  observes through `set_close_handler`, `set_closing_handler`, `set_closed_handler`, `set_input_handler` and the other
  application setters. Replacing a `Window`'s own handlers after creation disables routing.
- `set_closing_handler` runs once per window immediately before its tree is released, while
  `Application::root(handle)` is still valid, which is where a host clears a borrowed node or facade
  pointer. `set_closed_handler` runs after the teardown. A popup teardown and `shutdown()` raise the
  closing notification but not `Closed`.
- `Application::request_close(handle)` is the close that consults the veto; `destroy_window` is the
  unconditional teardown the host uses on shutdown.

`Application::open_file` and `Application::save_file` run a native panel owned by the window the
options name, and answer `std::optional<std::filesystem::path>` where `nullopt` is a cancel. A
filter names a label and bare extensions (`{"kicad_sch", "kicad_pcb"}`), the save options carry a
proposed name, and an initial directory is UTF-8. The label is the Windows filter row; macOS
unions the extensions and offers no per-filter choice. Both calls are synchronous and UI-thread
only: the platform panel runs its own native loop, so framework frames do not present while it is
up. The headless backend answers from a scripted queue, which is what lets automation exercise the
calling flow without a window server.

## Using `.ui` files and fonts

The shared CMake helpers are available after `FetchContent_MakeAvailable(albor)`, and the
installed package loads the same helpers beside its package config, so `find_package(albor
CONFIG REQUIRED)` provides them in exactly the same shape:

```cmake
add_executable(my_app main.cpp)

albor_build_font_assets(my_app
    DEFAULT Inter
    FONTS
        Inter regular "assets/Inter-Regular.ttf"
        Inter bold "assets/Inter-Bold.ttf")

albor_build_icon_assets(my_app
    APP_ID org.example.app
    ICONS
        16 "assets/app-16.png"
        32 "assets/app-32.png")

albor_build_ui_component(my_app "${CMAKE_CURRENT_SOURCE_DIR}/side_panel.ui")
albor_build_ui_component(my_app "${CMAKE_CURRENT_SOURCE_DIR}/main.ui" IMPORTS "${CMAKE_CURRENT_SOURCE_DIR}/side_panel.ui")

target_link_libraries(my_app PRIVATE albor)
```

`albor_build_font_assets` must come before `albor_build_ui_component`, because the generated
facade is checked against the same faces. The `albor` target already carries the text engine,
so a consumer does not link `albor-text-harfbuzz-auto` separately. See
[Fonts](ui-language/fonts.md) for the family and weight rules.

`albor_build_icon_assets` embeds the declared PNG sizes, validates them, and exposes the generated
`IconSet` and application identity through `albor_embedded_icons.h`. See
[Application icons and identity](concepts/application-identity.md#embedding-icon-assets).

Each imported `.ui` file gets its own call before the importer, and the importer names its
direct imports in `IMPORTS`; a relative path resolves beside the importing file. The helper
compiles every file into the same target and orders the generated headers before the unit
that includes them. The generated header is included by
the consumer; no generated file has to be named in CMake. The helper adds the generated
directory to the target's include path and writes only changed units.

## Build configuration and automation

Albor's configuration is a build choice, not a consumer link choice:

| option | effect |
| --- | --- |
| `ALBOR_DEV` | builds the dev runtime extension; the application still opts into `albor-devrt-auto` |
| `ALBOR_TEST` | builds the headless platform, software renderer and, with automation, the test host |
| `ALBOR_AUTOMATION` | builds the automation core and host; invalid in a Release-only build |

`albor` deliberately does **not** include `albor-devrt-auto` or `albor-automation-auto`.
Live reload and automation are development features with their own lifetime and transport
rules, so an application links them explicitly where it wants them:

```cmake
if(ALBOR_DEV)
    target_link_libraries(my_app PRIVATE albor-devrt-auto)
endif()

if(ALBOR_AUTOMATION)
    target_link_libraries(my_app PRIVATE albor-automation-auto)
endif()
```

A Release link that references `albor-devrt` or `albor-automation` fails at link time, by
design (BDG-03, BDG-04). See [Tooling](tooling.md#hot-reload) and
[Automation and MCP](automation.md).

## Requirements and deployment

- C++20 toolchain.
- CMake 3.28 or newer, with Ninja. CI pins CMake 4.4.4 and Ninja 1.13.2; the floor is lower
  so a consumer can build on an older toolchain.
- vcpkg in manifest mode. In the package route the port declares the dependency closure
  itself; in the source route the dependencies are pinned by the framework's `vcpkg.json`,
  or by the consumer's own manifest naming the same packages. CI also pins the vcpkg tool
  revision and an ABI policy per platform, recorded in
  [Status and platforms](status.md#ci-build-tools); the Windows configure adds
  `--x-abi-tools-use-exact-versions` so a cached tool cannot drift from that revision.
- macOS 13.3 or newer for the macOS targets; Windows 10 1809 or newer and the
  Microsoft Visual C++ 2015-2022 Redistributable for the Windows targets; RHEL/Alma 9 or
  newer (glibc 2.34, GLIBCXX 3.4.29, CXXABI 1.3.13, Wayland 1.21) for the Linux targets. The build images
  and toolchains behind those floors are pinned in CI and recorded in
  [Status and platforms](status.md). On Windows the workflow pins the
  MSVC toolset (14.44) and SDK (10.0.22621.0); the Visual Studio 17.14 release named there is the
  matching image release, not an independently pinned input.
- On Linux, the Wayland, xkbcommon, XCB, Vulkan and Pango/Cairo/D-Bus development packages.
  libdecor and the Wayland protocol XMLs are vendored into the framework, so no libdecor
  package, plugin directory or `wayland-protocols` package is needed. [Linux](linux.md) lists
  the packages and the Alma 9 container.
- **No shader toolchain is needed to build.** The Metal `.metallib`, Direct3D `.dxbc` and
  Vulkan `.spv` are committed artifacts with stamps. Only a change to a shader source needs the
  matching compiler; see [Tooling](tooling.md#the-shaders).
- A consumer that names its own deployment floor must use 13.3 or newer on macOS; the
  installed package config refuses a lower floor before it links.

The distribution is source/CMake through `FetchContent` or a vendored `add_subdirectory`,
and the vcpkg package through the in-repository overlay port, whose dependency matrix and
version the `build/check-port.sh` gate keeps identical to the project's. That gate also verifies
the pinned `REF` against GitHub and fails when the check cannot run; offline work can set
`ALBOR_PORT_ALLOW_UNVERIFIED=1` to skip only that network check, which is never a CI default.
The package route is the one an official registry submission will carry, and the overlay is its
rehearsal.
Publishing a GitHub Release for a stable tag opens one package PR; the workflow never creates a
tag. The pin is the commit the tag names, and the port passes the release version to the build, so the
package reports the published version even though the tag predates the version commit.

## One target, one artifact

`albor` and `albor-blend2d` are CMake interface targets. They give an application one link
name while CMake places the selected framework archives on the linker line. This is the
stable consumer contract.

A physical single archive or shared library can be added behind the same target names later
without changing consumer CMake. When that lands, the consumer still links `albor` or
`albor-blend2d`; the artifact choice is an implementation detail of the framework.

## Troubleshooting

- **`albor` is not defined.** The host has no desktop platform adapter, or a Linux host is
  missing the Wayland development packages. Use the granular targets, or
  `albor-platform-headless-auto` for a test/CI surface; see [Status and platforms](status.md).
- **No window appears.** The target has a platform adapter but no window was created, or a
  headless platform was linked. Link `albor` for a desktop build.
- **Duplicate symbols or duplicate backend registration.** The umbrella was linked together
  with another platform, text, or renderer target. Link exactly one.
- **The generated component header is missing.** `albor_build_ui_component` was not called,
  or the `.ui` path was not absolute; the helper resolves a relative path against the
  caller's source directory.
- **A font is not resolved.** Declare the face with `albor_build_font_assets` before the UI
  component and set the generated default family before the first window.
- **A shader stamp check fails.** A shader source and its committed artifact disagree; run
  `bash build/shaders.sh --write` for Metal, `bash build/shaders.sh --d3d --write` for Direct3D
  or `bash build/shaders.sh --vulkan --write` for Vulkan in the framework checkout.
