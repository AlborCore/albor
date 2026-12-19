# Status

Albor's five implementation phases delivered their runtime surfaces, including the Phase 5
Python automation compatibility harness (GAP-01, #25). This page distinguishes what a
pre-release consumer can use from what a stable tag requires. The authoritative architecture
and acceptance contract is [`framework-design.md`](framework-design.md).

## Pre-release scope

The current external target is a **pre-release**. The stable-tag blockers below are closed, so a
stable tag is now a release decision rather than a contract gap. An accepted item is a documented
limitation of the pre-release, not a defect that may be raised by a change.

| Contract gap | Pre-release | Rationale |
| --- | --- | --- |
| GAP-03 out-of-process dev service | accepted | Dev-only reload path, independent of the shipped application |
| GAP-04 full LSP component-aware completion | accepted | Dev tooling; standard definition, symbols and tokens ship |
| GAP-05 input coalescing, touch/pen, focus scopes | accepted | mouse/keyboard normalization and focus are complete |
| GAP-06 script coverage of non-Latin golden corpus | accepted | pixel-identity budgets are not claimed by the pre-release |
| GAP-07 per-argument handler `invoke()` values | accepted | signals and handlers carry their declared arguments today |
| GAP-08 subtree-level relayout | accepted | damage-region repaint ships; this is a performance follow-up |

| Issue | Pre-release | Rationale |
| --- | --- | --- |
| #7 manifest consistency suite | neither | delivered by `build/check-manifest-consistency.py`; no longer blocks stable |
| #89 ShapeSource::Platform and platform-outliner fallback | neither | retired in #351; the issue is closed |
| #97 devrt/preview font-selection properties | accepted | Dev/Test tooling only, excluded from Release at link time |
| #115–#116 sweep slab-split and `ear_clip` fallbacks | accepted | both fallbacks are confined to group fills and to the simple rect, rounded-rect and image contours that reach `ear_clip`; no known input paints a wrong region, and a non-simple contour must settle the refusal policy before it is introduced |
| #121 HarfBuzz GPU glyph rasterizer | neither | the evaluation is a decision record that concluded against adoption; no code is expected and the issue is closed |
| #257 Codecov coverage | neither | already delivered in #258; the issue is stale and closed |
| #263 pre-release readiness | neither | delivered as `v0.0.1`; the issue is closed |
| #329 Windows dev-symbol scan | accepted | the Release link already fails on a referenced dev symbol; the archive scan is CI hardening |
| #20, #31–#36, #114, #119, #122, #232 | accepted | enhancements, benchmarks and documentation outside the pre-release contract |

A consumer of the pre-release should read the platform tables below for the current per-platform
levels; "Full" there means implemented and covered by the suites that run today, not that every
gap above is closed.

The pre-release's consumption evidence runs in CI on every `main` push, the nightly and pull
requests from this repository: the `port` workflow builds the installed package against
`tests/consumer` and the `FetchContent` source route against `tests/fetch-consumer`. The `link boundary` step in the macOS and Linux Release jobs runs
`build/check-link-boundary.sh` over the shipping archives; on Windows the same boundary is held by
the Release link itself (a reference to an excluded dev symbol fails to link, BDG-03), with a
native symbol scan tracked in #329.

The debug preset on each platform also exports Google Test's JUnit XML (`GTEST_OUTPUT`) and uploads
it to Codecov Test Analytics with `report_type: test_results` under the platform's flag. The upload
runs even when a test step fails, so a failing or flaky test is still reported (§13.2).

## Platforms

| platform | runtime floor | build baseline | state |
| --- | --- | --- | --- |
| macOS (AppKit, Metal), Intel and Apple silicon | macOS 13.3 | `macos-15`, Xcode 16.4 | implemented — the primary platform; popups present per-pixel alpha, the window server draws the cast and reserves no margin; the resolved chrome maps close, miniaturize, resize and zoom independently, a default `Normal` carries Minimize and zoom, and a fixed frame resolves an unset minimize and zoom off |
| Windows (Win32, Direct3D) | Windows 10 1809 (build 17763, LTSC 2019); VC++ 2015-2022 redistributable | `windows-2022`, MSVC 14.44 toolset (VS 2022 17.14 image release), Windows SDK 10.0.22621.0 | implemented and built in CI; popups present premultiplied alpha through DirectComposition and draw their own cast |
| Linux Wayland (Vulkan GPU, Blend2D CPU) and X11 | RHEL/Alma 9+ (glibc 2.34, GLIBCXX 3.4.29, CXXABI 1.3.13, Wayland 1.21) | `ubuntu-24.04` current; `almalinux:9` baseline | implemented — Wayland is Tier 1 and X11 is Tier 2; a Wayland popup presents per-pixel alpha through the Vulkan swapchain or the CPU shared memory buffer and reports its card as the surface window geometry, while an X11 popup presents through a 32-bit ARGB visual when a compositor owns `_NET_WM_CM_Sn` and falls back to the opaque root visual otherwise |
| headless | — | — | implemented — the test and CI surface; exposes the resolved window chrome for adapter assertions |

The framework and its compiler are **C++20**. The Windows build declares the Windows 10
1809 target (`WINVER`, `_WIN32_WINNT`, `NTDDI_VERSION`) so a newer API cannot slip in, and
the macOS build stamps the 13.3 deployment floor into the shaders and the package. The
Linux artifacts are checked against the glibc and libstdc++ floor with
`build/check-linux-floor.sh`; [Linux](linux.md) carries the baseline. The platform pins are
recorded in [CI build tools](#ci-build-tools).

## CI build tools

The workflow pins the build tools rather than taking them from the runner image. These are the
versions CI actually uses; the floors a consumer needs are in
[Getting started](getting-started.md#requirements) and
[Consuming Albor](consuming.md#requirements-and-deployment).

| tool | macOS | Windows | Linux |
| --- | --- | --- | --- |
| CMake | 4.4.4 | 4.4.4 | 4.4.4 |
| Ninja | 1.13.2 | 1.13.2 | 1.13.2 |
| vcpkg revision | `866e9e258a76437074a5cf02d4c2d71b53bff2f8` | `8c5c88430ac864cf4fe8de4be61f69f003d23ffe` | `866e9e258a76437074a5cf02d4c2d71b53bff2f8` |
| ABI policy | `pinned-toolchain-v2` | `pinned-toolchain-v2` with `--x-abi-tools-use-exact-versions` | `pinned-toolchain-v2` |
| compiler | Xcode 16.4 (Apple Clang) | MSVC 14.44 toolset, SDK 10.0.22621.0 | clang-18 for all Linux presets (debug, release, coverage) |

The Windows job pins the MSVC **toolset** and SDK through `msvc-dev-cmd`, not the Visual Studio
minor version: the 17.14 release named above is the matching release on
the `windows-2022` image, so it follows from the toolset pin rather than being pinned on its own.

Two vcpkg cache classes are kept separate. The **build** cache, shared by the `build-*` workflows
and the `nightly-cache` workflow, is keyed `vcpkg-<os>-<arch>-<dependency-hash>` — for example
`vcpkg-macos-arm64-<hash>`, `vcpkg-macos-x64-<hash>`, and the same form with `windows`/`linux` and
`x64`. Its hash covers `vcpkg.json`, `vcpkg-configuration.json` and `.triplets/`. The **consumer**
cache used by the `port` workflow is keyed `vcpkg-port-<os>-<arch>-<port-hash>`, where the hash
covers `ports/albor/**`; it is never mixed with the build cache. In both classes the toolchain is
already part of vcpkg's own ABI hash, so it is not repeated in the GitHub Actions cache key. The OS
and architecture are explicit per job: `os`/`arch` inputs for the shared build action, and
`os_key`/`os_arch` matrix fields (or literal values in the single-platform fetch job) in the
workflows.

An application names a window and a component. A normal application links `albor`
(GPU renderer) or `albor-blend2d` (portable CPU renderer); the platform and text engine
are the framework's choice. The target map and advanced composition are on
[Consuming Albor](consuming.md).

## macOS support

The macOS runtime and build baseline are in the Platforms table above. This section records the
platform-specific surfaces the macOS suite and the shared contract suite prove.

| abstraction | level | notes |
| --- | --- | --- |
| Application icon and identity | Full | `NSApp.applicationIconImage`; any titled window's icon becomes the application image, while the bundle identifier and Finder icon remain application packaging (`Info.plist` and `.icns`) |
| Clipboard | Full | `NSPasteboard` general pasteboard; an empty copy clears the surface, a string that cannot be encoded leaves it empty, and 12 platform tests prove the contract against the real pasteboard. The shared 8-test `PlatformClipboardContract` suite runs here too |
| Native file dialogs | Full | `NSOpenPanel` and `NSSavePanel` run modally and are owned by the parent window; a filter's extensions are unioned because macOS offers no per-filter choice |
| Accessibility | Full with gaps | `NSAccessibility` bridge over the shared semantic tree; menu and menu bar roles, menu row check and expanded states and popup publication are exposed; only structure is announced, so state, name, selection and focus changes raise no event |
| Menu | Full | the shared in-tree card: check, radio, icon, default and accelerator rows; nested submenus with Right/Left/Escape traversal and hover delay; scrolling with `maximum_height`; outside press, trigger toggle and wheel dismissal; same widget suite and popup placement tests on all three platforms (§8, §18.2) |

## Linux support

| abstraction | level | notes |
| --- | --- | --- |
| Application, event loop, tasks, timers | Full | Wayland loop with timerfd pacing |
| Window roles and close request | Full | Normal, Dialog and Tool are parented toplevels; Popup uses `xdg_popup` + `xdg_positioner`; close veto is framework-enforced; a Wayland popup presents per-pixel alpha through the Vulkan swapchain or the CPU shared memory buffer, reports its card as the surface window geometry so a flip stays flush, reserves only the margin its card paints, forwards a margin press over the trigger to it and dismisses on any other press the owner receives, while an X11 popup presents through a 32-bit ARGB visual when a compositor owns `_NET_WM_CM_Sn` at creation and otherwise falls back to the opaque root visual with no margin, carrying the same press rule; a hidden window that returns to screen repeats the `xdg-shell` initial commit before any buffer, which a strict compositor accepts; the resolved chrome maps resize, minimize, fullscreen (maximize) and close onto the client-side frame capabilities, where maximize is offered only when resize and fullscreen both remain and its button is drawn disabled otherwise, a fixed window pins the xdg toplevel extent and resolves an unset minimize and maximize off, and X11 writes the matching Motif functions, while a server-side compositor or a manager that ignores the hints may still draw an action the protocol cannot remove |
| Application icon and identity | Full | the Wayland toplevel `app_id` and the X11 `WM_CLASS` follow `Application::set_application_id`; the Wayland adapter attaches the `IconSet` through `xdg-toplevel-icon-v1` where the compositor advertises it, and X11 writes `_NET_WM_ICON`; the launcher icon still comes from the installed `.desktop` entry and its hicolor PNG, so a package confined to its own directory shows the toplevel icon where the protocol exists and the compositor placeholder where it does not |
| Window modality and parent windows | Full | the framework gate enforces it before dispatch; Wayland has no native dialog role |
| Clipboard (Wayland) | Full | the `wl_data_device` text selection with per-offer MIME tracking, advertised-flavour transfer and focus-aware reads; readiness follows the seat and the data-device manager, so a headless Weston has no clipboard. 12 platform tests prove copy, paste, selection replacement, empty clears, the own copy and the advertised-flavour fallbacks; the shared 8-test `PlatformClipboardContract` suite runs here too |
| Clipboard (X11) | Full | the ICCCM `CLIPBOARD` selection on the shared connection: `TARGETS` probing, `UTF8_STRING` with `STRING` and `TEXT` fallbacks, `INCR` transfers above 64 KiB, an empty copy that disowns the selection and a local answer for a copy the process owns. 21 platform tests prove copy, paste, selection replacement, empty clears, incremental transfer and the Latin-1 targets under Xvfb; the shared 8-test `PlatformClipboardContract` suite runs here too |
| IME and text composition | Partial | `text-input-v3`; candidate anchor; surrounding text is not sent yet |
| DPI and scale factor | Full | fractional `wp_fractional_scale_v1` with `wp_viewporter`; integer output fallback, covered at scale 2 by the local container |
| Event-loop frame pacing | Full | timerfd pacing |
| Input normalization and focus | Partial | xkbcommon key and modifier mapping; command-bound accelerators resolve to Control; no scripted real-device suite yet |
| System appearance | Full | XDG portal `org.freedesktop.appearance` colour scheme over the session bus; a change reaches the window listener, and the accent stays the portable default |
| Native file dialogs | Partial | XDG portal `FileChooser` over the session bus: open, save, title, filters, initial folder, proposed name and the exported parent window; a single selection, and a host without a portal refuses the panel |
| Platform font resolution | Full | fontconfig resolves a family and weight and hands over its sfnt; embedded text never reaches it and a host without fontconfig degrades to embedded-only |
| Renderer | Full | `render-albor` on Vulkan through Wayland and XCB WSI, with host-visible readback; Blend2D CPU through `wl_shm` remains the portable fallback |
| Accessibility | Full with gaps | AT-SPI over the D-Bus accessibility bus: application root and published nodes answer role, role name, name, description, interfaces, bounds and state; action, range, text, editable text and radio-group selection are exposed; a publish that changed the structure broadcasts `children-changed` on the root, and an unchanged one stays quiet. A client request is queued and run by the next publish, so application code never runs on the dispatch thread. The launcher is asked for the accessibility bus and a host without one keeps the session bus. Gaps shared with the other two adapters: only structure is announced, so state, name, selection and focus changes raise no event; a list and a tab view do not expose container selection yet; index-based object paths can go stale after a republish. On Linux alone the extents are the published logical bounds rather than screen coordinates; menu and menu bar roles, menu row check/expanded states and popup publication are exposed (private bus suite) |
| Menu | Full | the shared in-tree card: check, radio, icon, default and accelerator rows; nested submenus with Right/Left/Escape traversal and hover delay; scrolling with `maximum_height`; outside press, trigger toggle and wheel dismissal; the popup placement is the `xdg_popup`/X11 anchor the platform already proves (§8, §18.2) |

The adapter builds only where the Wayland, xkbcommon and Pango/Cairo/D-Bus development
packages exist. The libdecor frame and the Wayland protocol XMLs are vendored, so no
libdecor package, plugin directory or `wayland-protocols` package is needed. The Linux debug,
release and coverage CI jobs are enabled with lavapipe; only the Alma 9 `linux-floor` job is
disabled. The workflow installs the packages and runs the platform suite under a headless
Weston compositor. The hide/show remap and the eviction of a dead connection were additionally
verified locally against a strict seat-bearing compositor (KWin), which CI does not run.
[Linux](linux.md) records the workflow, the Alma 9 baseline, that local check and the current limits.

## Windows support

Support levels: **Full** means implemented and covered by the Windows debug/release suites;
**Partial** means implemented with a documented limitation; **Dev/Test** means linked only in
those configurations (BDG-04); **Not supported** means there is no Windows implementation.

### Runtime and platform

| abstraction | level | notes |
| --- | --- | --- |
| Application, event loop, tasks, timers | Full | Win32 message loop and waitable timer pacing |
| Window roles and close request | Full | Normal, Dialog, Tool, Popup; close veto; a popup presents premultiplied alpha through DirectComposition (`WS_EX_NOREDIRECTIONBITMAP`), reserves the cast margin its card paints, forwards a margin press over the trigger to it, and reports the grant to the frame so the scene clears transparent; the resolved chrome maps `WS_THICKFRAME` (resize), `WS_MAXIMIZEBOX` (maximize), `WS_MINIMIZEBOX` (minimize) and the close command, a fixed frame resolves the unset dependent boxes off, and a non-closable frame keeps `WS_SYSMENU` with `SC_CLOSE` removed, so the title-bar close action is disabled while the other boxes stay |
| Application icon and identity | Full | per-window `WM_SETICON` for the title bar, Alt-Tab switcher and taskbar; `SetCurrentProcessExplicitAppUserModelID` groups the taskbar button; the executable icon remains an `.ico` resource the application embeds |
| Window modality and parent windows | Full | WindowModal and ApplicationModal are enforced before dispatch; an owned dialog closes with its parent; opening activates it and closing restores the parent control (§5.1) |
| Window events | Full | resize, DPI, close, pointer, keyboard, wheel, appearance |
| Clipboard | Full | native Win32 clipboard with bounded `OpenClipboard` retries; a failed lock or handover frees the block, and an empty copy clears the surface; 15 platform tests prove ASCII, non-Latin, emoji surrogate pairs, multiline, embedded-NUL and 1 MiB round-trips, own-copy and cross-instance reads, empty clears, a non-text selection and a foreign-window read of the published block. The shared 8-test `PlatformClipboardContract` suite runs here too |
| IME and text composition | Full | `WM_IME_*`, candidate anchor and document selection; lifecycle test |
| DPI and scale factor | Full | `WM_DPICHANGED` and authoritative metrics; 2 integration tests |
| Event-loop frame pacing | Full | waitable timer thread; live tick test |
| System appearance | Full | registry-backed light/dark scheme and accent |
| Input normalization and focus | Full | shared input/focus controllers with Win32 event mapping |
| Native file dialogs | Full | `IFileOpenDialog`/`IFileSaveDialog`; owned by the parent window |
| Layout, measure, arrange | Full | shared layout module |
| Animation and scheduling | Full | shared animation core |
| Headless platform | Full | test and CI surface |

### Rendering

| abstraction | level | notes |
| --- | --- | --- |
| Render surface, metrics, scale | Full | D3D and Blend2D windowed surfaces |
| Two-stage frame pipeline | Full | scene build and render execution separated |
| Custom rendering and retained resources | Full | `CustomRenderNode`, `RenderContext`, batch buffers, glyph cache |
| `render-albor` GPU backend | Full | Direct3D 11 on Windows, Metal on macOS and Vulkan on Linux; the Linux suite carries the offscreen smoke, the parity corpus, the allocation invariant and the Wayland/XCB windowed present, with damage culled stage one and damage-bounded partial frames. Texture-cache evictions are retired against the frame that dropped them on all three backends, so an in-flight frame never reads a destroyed texture, and the Vulkan backend keeps two frames in flight per surface with no queue drain on a steady frame |
| Blend2D windowed surface | Full | 3 windowed tests |
| Software and headless renderer | Full | screenshot reference for GPU/software parity |

### UI, text, semantics and tooling

| abstraction | level | notes |
| --- | --- | --- |
| Reactive properties and bindings | Full | shared eager-push runtime |
| UI tree, components, event routing | Full | shared UI module |
| Semantic tree and semantic provider | Full | shared semantics module |
| Standard widgets | Full | thirty layout elements, including Panel, ComboBox, Image, TextField, ListBox, ScrollView, TabView, RadioGroup, NumericStepper, Menu, MenuItem, MenuBar and ToolBar, plus the declaration-only `ContextMenu`; ComboBox prefers a native `WindowRole::Popup` list and falls back to the in-tree overlay for detached trees |
| Menu | Full | the shared in-tree card: check, radio, icon, default and accelerator rows; nested submenus with Right/Left/Escape traversal and hover delay; scrolling with `maximum_height`; outside press, trigger toggle and wheel dismissal; the D3D popup surface and its work-area placement stay the ones the platform suite proves (§8, §18.2) |
| TextField context menu | Full | the standard editing group (undo, redo, cut, copy, paste, select all) and the declarative `ContextMenu` surface compile to a native open-time builder; every request opens a fresh popup at a 1x1 owner-space anchor, closes before the action, and closes on outside press, Escape, hide, disable and teardown; keyboard traversal, `Menu`/`MenuItem` semantics, popup accessibility and automation are the shared #292 substrate (#331, #332, #333), so the feature is portable and adds no platform-specific source (§8.3, §10.1) |
| Text measurement and shaping | Full | HarfBuzz with DirectWrite resolution over ICU bidi paragraphs: a mixed paragraph is split into level runs, each shaped in its own direction and placed in visual order, and the caret follows the same levels; 8 font tests, 4 shaped-run parity tests and the mixed-direction corpus |
| `.ui` compiler, parser and typed IR | Full | platform-neutral compiler, built and tested on Windows |
| Manifest, glue generator and C++ codegen | Full | generated facades build on Windows |
| Dev runtime and hot swap | Dev/Test | excluded from Release at link time |
| LSP, preview host and inspector | Dev/Test | excluded from Release at link time |
| Automation core and MCP server | Dev/Test | named-pipe transport; 15 transport tests and ten host tests, including a deferred capture reply, a client that leaves with a reply pending, a capture that answers a budget refusal without wedging the pump, a lost device and an expired read refusal, a reply the last window's command wrote surviving the stop, and screenshots; layout bounds, pointer/key input and typed value, state and range reads |
| Accessibility | Full with gaps | UI Automation; suite tests including a client walk; range and text writes, expand/collapse and radio-group selection patterns exposed; a publish that changed the roots raises `ChildrenInvalidated` on the window; menu and menu bar roles and popup publication are exposed; only structure is announced, so state, name, selection and focus changes raise no event |
| Examples (`hello-world`, `form`, `vertical-slice`, `app-icon`) | Full | all build on Windows; the vertical slice is driven end to end through the MCP automation host and captures PNG frames; `app-icon` sets the application icon and identity from the generated asset |

Windows has a `windows-coverage` job alongside `macos-coverage`: the instrumented suite runs
under OpenCppCoverage and uploads a Cobertura report with the `windows` Codecov flag. The
`windows-debug` and `windows-release` jobs remain the authority for allocation behaviour.

## Subsystems

| area | module | state |
| --- | --- | --- |
| Application, event loop, tasks, timers | `application/` | shipped |
| Window roles, modality, close request | `window/` | shipped |
| Application icon and identity | `window/`, `application/`, `render/`, `platform/` | shipped — `IconSet`, per-window `WM_SETICON`, the AppKit application image, the Wayland `app_id` with `xdg-toplevel-icon-v1`, and the X11 `WM_CLASS`/`_NET_WM_ICON` |
| Native file dialogs | `application/`, `platform/` | shipped — appkit panels, shell dialogs, the XDG portal chooser and a scripted headless backend |
| Platform abstraction (macOS, Windows, Linux Wayland and X11, headless) | `platform/` | shipped |
| Render surface, metrics, scale factor | `render/` | shipped |
| Frame pipeline, two-stage frame | `render/` | shipped |
| Custom rendering (`CustomRenderNode`) | `render/` | shipped |
| Reactive properties, eager-push bindings | `ui/` | shipped |
| UI tree, components, event routing | `ui/` | shipped |
| Semantic tree, explicit/implicit keys | `semantics/` | shipped |
| Input normalization, focus | `input/`, `focus/` | shipped; event coalescing is an open gap |
| Layout: measure & arrange, containers | `layout/` | shipped — every container mirrors in the tree's reading direction, and Start/End follow it |
| Text, measurement, shaping | `text/` | shipped — HarfBuzz shaping over ICU bidi paragraphs, embedded faces, platform font resolvers and the direction-aware caret on all three platforms |
| Standard widgets | `widgets/` | shipped — thirty layout elements plus the declaration-only `ContextMenu` |
| Animation core | `animation/` | shipped — time-based, repeating and periodic animations with the property animation channel |
| Compiler frontend, `.ui` parser, typed IR | `compiler/` | shipped |
| Manifest parser, validator, glue generator | `manifest/` | shipped |
| C++ code generator, facade emission | `compiler/` | shipped |
| Dev runtime extension, IR loader, hot swap | `devrt/` | Dev only |
| LSP, preview host, inspector | `language-server/`, `preview/`, `inspector/` | Dev/Test only |
| Automation core, MCP server | `automation/` | Dev/Test only — unix socket on macOS and Linux, named pipe on Windows; layout bounds, pointer/key/wheel input and typed value, state and range reads |
| Python automation compatibility harness | `tools/automation-harness/`, `tests/automation/` | delivered — out-of-process client and reference suite on all three platforms, distributed as the `albor-automation` release wheel |
| Platform accessibility adapters | `accessibility/` | shipped on all three platforms — NSAccessibility, UI Automation and AT-SPI; the shared semantic tree is the single source of truth, and the menu and menu bar roles plus popup publication are shared across all three (§10.2, BDG-10) |

## Language coverage

The [`.ui` language](ui-language/index.md) is complete for every shipped element:
components and composition, typed properties, signals and handlers, expressions and bindings,
records and value sets, functions and globals, control flow (`if`, `Repeat`, virtualized
`Repeat`), commands, `ContextMenu` declarations, tooltips, native components through manifests,
and internationalization through `@tr`. Composition and inheritance with `@children` ship today:
see [Components](ui-language/components.md#composition-vs-inheritance) and
[Inheritance](ui-language/components.md#inheritance).

## Build configurations

| configuration | defines | links |
| --- | --- | --- |
| Debug | `ALBOR_DEV`, `ALBOR_AUTOMATION` | the dev runtime extension and the automation host |
| Release | — | nothing Dev/Test — excluded at link time |
| Test | `ALBOR_TEST` | the automation core, the software renderer |

## Testing

The suite is self-contained — Google Test for C++, `unittest` for Python, no external
fixtures. Beyond per-file tests the architecture defines cross-cutting suites
([Tooling](tooling.md#what-the-test-suite-covers)): dual-engine conformance, GPU/software
parity, LSP/compiler agreement, manifest consistency, build-scope checks, and the out-of-process
automation compatibility suite against the form sample. The software renderer is the screenshot
reference. Run the Python suite with
`python3 tools/automation-harness/run.py --app <application>` (or the
`albor-automation-compatibility` CMake target); the application must be named explicitly, and the
three platform debug CI jobs run the same suite. Consumers install the `albor-automation` wheel
attached to a stable release and import `albor_automation` without a path setup;
`python-package.yml` verifies that wheel from a clean virtual environment before upload.
