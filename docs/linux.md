# Linux

The Linux platform adapter is `albor/platform/linux/wayland/` for **Wayland** (Tier 1, §5.3) and
`albor/platform/linux/x11/` for **X11** (Tier 2). The GPU backend is `render-albor` on Vulkan, with Wayland
and XCB WSI through the platform HAL.

## Supported floors

The Linux baseline is **RHEL/AlmaLinux 9+**. The installed artifacts must link on that
distribution, which is why the build and the symbol check use it as the floor:

| input | baseline (RHEL/Alma 9) | current (Ubuntu 24.04) |
| --- | --- | --- |
| glibc | 2.34 | 2.39 |
| libstdc++ | GLIBCXX_3.4.29, CXXABI_1.3.13 | GLIBCXX_3.4.33, CXXABI_1.3.15 |
| compiler | GCC 11.5 | GCC 13 |
| Wayland client | 1.21 | 1.22 |
| wayland-protocols | 1.37, vendored | 1.37, vendored |

`bash build/check-linux-floor.sh <build-tree>` reads every ELF artifact and rejects a
reference above `GLIBC_2.34`, `GLIBCXX_3.4.29` or `CXXABI_1.3.13`. An artifact built on Ubuntu 24.04 or
Ubuntu 22.04 is expected to fail that check; a package for the baseline is built on the
baseline. A newer distribution runs the baseline package, because its glibc and libstdc++
are newer.

The system `libdecor` package is not a dependency or a target. Ubuntu 22.04's libdecor
0.1.0 has no usable frame in the headless test path, and no Albor consumer installs a
libdecor package or sets `LIBDECOR_PLUGIN_DIR`. Ubuntu 22.04 is not a build target either:
its glibc 2.35 and GLIBCXX 3.4.30 are above the baseline, its GitHub runner is unsupported
from 2027-04-17, and a floor package built there would be rejected by the symbol check.

## What ships

- Wayland client with `xdg-shell` toplevels, parented dialogs and tools, and `xdg_popup` +
  `xdg_positioner` popups. A Wayland popup presents per-pixel alpha through the premultiplied
  Vulkan composite mode, or through the shared memory buffer of the CPU renderer, and reports its
  card as the surface window geometry, so the compositor places the card rather than the cast
  margin and a flipped popup still lands flush. The card margin the card paints is reserved for it,
  a margin press over the trigger is forwarded to it, and a press on the owner window dismisses the
  popup even where the compositor grant is refused or ignored. X11 carries the same press rule and
  presents through the screen's 32-bit ARGB visual while a compositing manager owns
  `_NET_WM_CM_Sn`; the popup selects its visual when it is created, while the cast margin follows
  the owner window's creation-time answer. An owner created before a compositor starts therefore
  reserves no margin until it is recreated, even if a later popup takes the ARGB visual. Without a
  compositor or a 32-bit visual the popup keeps the opaque root visual and reserves no card margin,
  so a compositor-free session still shows a usable menu.
- Native `xdg-decoration` chrome first, with the vendored **libdecor 0.2.2** and its
  built-in Cairo frame as the fallback where the compositor has no `xdg-decoration`.
  The frame is compiled into `albor-platform-wayland`, so it installs with the package.
  The local Cairo plugin offers maximize only while both the resize and fullscreen
  capabilities remain, so the resolved chrome can remove maximize without losing resize;
  the button slot stays and is drawn disabled.
- The Wayland protocol XMLs (`xdg-shell`, `xdg-decoration`, `text-input-v3`,
  `xdg-activation-v1`, `fractional-scale-v1`, `viewporter`, `xdg-foreign-unstable-v2`,
  `xdg-toplevel-icon-v1`) are vendored and generated at build time, so the host's protocol
  package version cannot change the adapter's API. The set is wayland-protocols **1.37** except
  `xdg-toplevel-icon-v1`, which is **1.50** staging because no earlier release carries the
  interface.
- Native file dialogs and the system colour scheme through the XDG desktop portals over the
  session bus. The chooser is single selection; the exported `xdg-foreign` toplevel handle
  names the parent window, `color-scheme` reaches the window listener, and a host without a
  portal refuses the panel and keeps the portable dark scheme.
- `xdg-activation-v1` window activation, with a no-op fallback where the compositor does not
  offer it.
- The Wayland toplevel `app_id` and the X11 `WM_CLASS` follow `Application::set_application_id`,
  and X11 writes `_NET_WM_ICON` from the application icon set. Where the compositor advertises
  `xdg_toplevel_icon_manager_v1`, the Wayland adapter also attaches every square icon size as a
  shared-memory buffer to the toplevel, so a package that may not install a desktop entry still
  carries its window icon. The launcher icon and taskbar grouping still come from the installed
  `.desktop` entry and its hicolor PNG, which stay application packaging.
- `text-input-v3` IME with the candidate anchor; surrounding text is not sent yet.
- A printable key press commits its character as a `TextInput` event, which is what a text field
  inserts. The text comes from the xkb keymap under the held modifiers, so shift, caps lock and the
  layout all produce the typed glyph; `text-input-v3` only carries input-method text, so a session
  without an input method would otherwise type nothing. Enter, tab and a control/alt/logo chord
  commit no text, because the tree routes them as named keys or accelerators. Both Linux adapters
  share the rule in `albor/platform/linux/common/input_normalization.cpp`.
- Accelerators declared with the portable `command` modifier resolve to Control on Linux, because
  desktop environments reserve Meta/Super chords; menus spell them `Ctrl+...` rather than `Cmd+...`.
- The `xdg_wm_base` liveness ping is answered with a pong, so a compositor never marks the
  window unresponsive: KWin desaturates and titles such a window "Not Responding" after its
  timeout, which made a live 60 fps frame look frozen.
- The event loop reads the display with `wl_display_prepare_read`, `wl_display_read_events`
  and `wl_display_dispatch_pending`, and never blocks inside a dispatch. The Vulkan WSI reads
  the same `wl_display` on the render thread, so a blocking `wl_display_dispatch` could wait
  forever for an event on the UI thread's own queue while the render thread consumed the
  socket, freezing the window even though both stage one and stage two were running.
- A surface a renderer presents through never commits a buffer on the platform's behalf. The
  Vulkan WSI binds each `wl_surface` to an explicit sync object, so any buffer the client commits
  on it must carry an acquire point; the platform's opaque `wl_shm` placeholder was one such
  commit, and the compositor answered it with `no_acquire_point` and disconnected the client. The
  placeholder is now attached only while the window has no renderer, so the first frame the
  renderer presents maps the surface instead. A window that returns to screen asks the tree
  for a whole frame, because nothing retained the content it had.
- A surface that returns to screen repeats the protocol's initial commit before the platform
  attaches a buffer. Hiding unmaps the `xdg_surface`, which spends its map cycle, so `show()`
  commits the surface without a buffer and dispatches the answer before the placeholder is
  attached or the surface is marked mapped for the renderer; a libdecor frame carries the same
  commit through its own handler. A compositor that owes a configure sends it — KWin does — and
  it is acknowledged before the buffer; headless Weston sends none and keeps the previous cycle,
  which the adapter accepts rather than refusing a window CI must show. The Blend2D present path
  drops a frame built before the cycle completes, so a hide/show raises no
  `xdg_surface.unconfigured_buffer`.
- A connection whose display reports a fatal protocol error is evicted from the process cache,
  so the next `connect()` opens a fresh display and a later window presents again. The guarantee
  covers newly created windows: the clipboard and the event loop keep the connection they hold,
  because rebinding a data device and a keyboard needs a live seat and a new subscription.
- An `xdg_popup` is spent once it is unmapped or dismissed, and a fresh `xdg_surface` cannot
  be created for a `wl_surface` that already carried a role. A popup dismissal therefore
  releases the role and retires the surface: the renderer that still names it releases its
  WSI surface first and destroys the retired `wl_surface` afterwards, and the reopen builds a
  fresh surface and role, re-applying the viewport destination and the buffer scale.
- `wl_data_device` text clipboard and xkbcommon key and modifier normalization. Pointer motion
  reaches the app through `wl_pointer.motion`, and the departure through `wl_pointer.leave`,
  which ends the hover the pointer can no longer follow.
- Fractional scaling through `wp_fractional_scale_v1` and `wp_viewporter`, with the
  preferred scale reported in `WindowMetrics::scale_factor`. The buffer stays at buffer
  scale 1 and the viewport maps it onto the logical extent, so a 1.25 or 1.5 desktop gets
  its exact physical buffer; a compositor without both protocols falls back to the core
  preferred buffer scale, and then to the integer `wl_output` scale. Timerfd frame pacing
  rides the same surface. The Wayland surface v6 scale/transform and pointer
  relative-direction listeners are compiled only on a Wayland 1.22+ client; the pointer
  high-resolution wheel event is compiled on 1.21+.
- A `NativeWindowHandle` carrying the Wayland display and surface, or the XCB connection and window, for the
  Vulkan WSI.
- The portable **Blend2D** renderer, which presents each finished frame through a `wl_shm` buffer.
- **`render-albor` on Vulkan**, the GPU backend: dynamic rendering, the committed SPIR-V container, retained
  targets and host-visible readback. Wayland presents through `VK_KHR_wayland_surface` and X11 through
  `VK_KHR_xcb_surface`. Two frames stay in flight per surface, each with its own command buffer, fence,
  semaphores, descriptor pool and uniform ring, so the UI thread never waits for the display; the queue is
  never drained on a steady frame. Batch buffers, offscreen shadow and layer targets are retained per frame
  slot and reused, and a descriptor set is written once per texture and vertex range rather than per draw.
  Every allocation path is counted, and a steady animated frame raises no device memory allocation. The
  exact composition modes use Vulkan dual-source blending, which the build gives the second fragment output
  `Location 0, Index 1`; glslang's HLSL front end emits `Location 1`, so `build/shaders.sh` rewrites that one
  decoration when it regenerates the container. The backend requires a Vulkan 1.3 device for dynamic
  rendering, while the committed container targets Vulkan 1.2 / SPIR-V 1.5 and was built with glslang
  15.1.0, so it runs on the Linux floor; [Tooling](tooling.md#the-shaders) records the toolchain. The
  offscreen smoke, parity and allocation suites run on every Linux host with a Vulkan loader; the windowed
  suite presents through Weston and Xvfb in CI.
  A window torn down while its surface still stands hands its native object to the shared surface state, so
  the last holder destroys it and an in-flight present never names a dead window or proxy. The finished
  target is copied or blitted into the swapchain image rather than rendered into it directly, because the
  retained target is what a partial frame loads and what a read back returns; Metal and Direct3D 11 present
  through the same retained-target copy.
- One display lock shared by the UI thread and the render thread, because both present through
  the same Wayland connection.

The suite runs against a headless Weston compositor. A normal desktop Wayland session is the
real target, and the remote display path below is optional. Headless Weston accepts the
hide/show remap without answering it, so a local run also drives a strict seat-bearing
compositor (KWin), which rejects a buffer attached before the configure and closes the display
connection; both compositors pass the same suite. The portal suite is self-contained:
it starts its own `dbus-daemon` with a config that declares no service directory, owns
`org.freedesktop.portal.Desktop` on that private bus, and drives the chooser and the settings
interface through it, so neither the session bus nor the host's real portal is ever touched; a
host without `dbus-daemon` skips those tests instead of failing them. The accessibility suite is
self-contained in the same way: it starts its own `dbus-daemon`, owns `org.a11y.atspi.Registry`
and `org.a11y.Bus` on it, and reads the published tree with a raw libdbus client.

## Dependencies

The adapter needs the Wayland client, its scanner, xkbcommon, D-Bus and the Pango/Cairo
libraries the vendored libdecor frame uses. The D-Bus client is a required dependency of the
adapter, because the desktop portals answer on the session bus:

| package (Debian/Ubuntu) | why |
| --- | --- |
| `libwayland-dev` | Wayland client and `wayland-scanner` |
| `libxkbcommon-dev` | key and modifier mapping |
| `libxcb1-dev` | the Tier 2 X11 window and XCB WSI |
| `libvulkan-dev` | Vulkan headers and the loader |
| `mesa-vulkan-drivers` | the lavapipe device the CI windowed suite runs on; its ICD is named `lvp_icd.json` from mesa 25 and `lvp_icd.x86_64.json` before it |
| `xvfb` | the headless X server the X11 suite runs under |
| `libpango1.0-dev`, `libcairo2-dev` | the libdecor Cairo frame |
| `libdbus-1-dev` | the desktop portal file chooser and colour scheme, and the AT-SPI accessibility bus |
| `pkg-config` | resolve the modules above |
| `autoconf`, `automake`, `libtool`, `autoconf-archive` | autotools vcpkg uses to build the `gperf` host port from source |

`wayland-protocols` is not needed: the XMLs are vendored. `libdecor-0-dev` and its plugin
package are not needed either, because the frame is built from the adapter's private
`vendor/libdecor/` copy. The autotools are build-time only: vcpkg builds `gperf` from source
with `AUTORECONF`, so a host without `aclocal`, `autoreconf` and `libtoolize` fails during
dependency installation with a message naming those programs.

On Debian/Ubuntu:

```sh
sudo apt-get install -y \
    pkg-config cmake ninja-build ccache \
    autoconf autoconf-archive automake libtool \
    libwayland-dev libxkbcommon-dev libxcb1-dev \
    libvulkan-dev mesa-vulkan-drivers xvfb \
    libpango1.0-dev libcairo2-dev libdbus-1-dev \
    weston libgl1-mesa-dri libegl1
```

A host without the frame libraries still builds the adapter; it falls back to native
`xdg-decoration` or an undecorated window. The packaged Linux build expects the frame
libraries, because a desktop distribution already carries them at runtime.

## Build on Linux

The repository presets use vcpkg. From a clone with `VCPKG_ROOT` set:

```sh
cmake --preset debug
cmake --build --preset debug
./.build-debug/tests/albor-tests
```

The Wayland adapter configures only on Linux and only when the development packages are
present. A configure without them still builds the portable tree and the headless tests.

Build a release package for the floor and check it:

```sh
cmake --preset release
cmake --build --preset release
bash build/check-linux-floor.sh .build-release
```

## Build on macOS with a container

Docker Desktop provides a Linux environment for the adapter; the macOS host itself cannot
compile or run Wayland code. Mount the repository and a Linux vcpkg checkout, then use the
same presets inside the container:

```sh
docker run --rm -it \
    -v "$PWD:/src" -w /src \
    -v "$HOME/Projects/vcpkg:/vcpkg" \
    -e VCPKG_ROOT=/vcpkg \
    ubuntu:24.04 bash
```

Inside the container install the dependencies above, then:

```sh
cmake --preset debug
cmake --build --preset debug
./.build-debug/tests/albor-tests
```

The first Linux vcpkg build is the slow part; the container and the CI cache make later
runs cheap. The CI jobs are the authoritative full-build verification.

### The AlmaLinux 9 baseline container

The floor check is only meaningful on the baseline. Enable CRB (for Ninja) and EPEL (for
ccache, Weston and Google Test), install the dependencies, and build:

```sh
docker run --rm -it -v "$PWD:/src" -w /src almalinux:9 bash
dnf install -y 'dnf-command(config-manager)'
dnf config-manager --set-enabled crb
dnf install -y epel-release
dnf install -y gcc-c++ cmake ninja-build pkgconf-pkg-config \
    libpng-devel wayland-devel libxkbcommon-devel \
    pango-devel cairo-devel dbus-devel \
    gtest-devel weston mesa-libEGL mesa-dri-drivers
cmake --preset release
cmake --build --preset release
bash build/check-linux-floor.sh .build-release
```

AlmaLinux 9 carries CMake 3.31, which satisfies the project's 3.28 minimum.

## Headless Wayland and X11 tests

The Linux platform suite is a separate binary. The linux desktop adapters share one platform
mark in `albor-platform-linux-common`, which every `-auto` target carries whole, so linking a
Wayland or X11 adapter beside the headless one still collides at link time while
`albor-platform-auto` may link both and select one from the environment. Run the Wayland half
against a headless Weston compositor:

```sh
export XDG_RUNTIME_DIR=/tmp/albor-xdg
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
weston --backend=headless-backend.so --socket=wayland-0 --idle-time=0 &
weston_pid=$!
export WAYLAND_DISPLAY=wayland-0
./.build-debug/tests/albor-linux-tests --gtest_filter='-X11Platform.*'
kill "$weston_pid"
```

Run the X11 half against Xvfb, which is what the CI job does:

```sh
Xvfb :99 -screen 0 1280x1024x24 &
xvfb_pid=$!
export DISPLAY=:99
unset WAYLAND_DISPLAY
unset XDG_SESSION_TYPE
./.build-debug/tests/albor-linux-tests --gtest_filter='X11Platform.*:AlborVulkanWindowChecks.*'
kill "$xvfb_pid"
```

The X11 popup tests claim `_NET_WM_CM_Sn` on a test window when no compositor owns it, so the ARGB
path runs under Xvfb; the fallback test covers the same display without a compositor.

The suite covers the two adapters together: window creation, show/hide/resize, metrics,
the fixed-frame size hints and the client-side decoration capabilities, a parented popup,
xkb key and modifier mapping, frame pacing, the clipboard surface, the
decoration strategy and client-side frame tests (native first, libdecor fallback, and a popup
under a decorated parent), the fractional scale mapping and its integer fallback, a real
Blend2D frame presented through `wl_shm`, including a present from a render thread while the
UI thread resizes the window, the X11 window and XCB Vulkan present, and the XDG portal suite:
an open and a save panel, a cancel, an empty result, an escaped path, the exported parent
window, a host without a portal, a bus whose service is missing, a portal that names its own
request handle, a bus that goes away while a panel runs, the colour scheme read through both
settings methods, its setting change, and a change that arrives while a panel is open.
The suite can run twice, once at the default scale and once under a Weston authoritative
output scale of 2, so the integer scale path is exercised. Weston does not advertise
`wp_fractional_scale_v1`, so the fractional case runs under a compositor that does, for
example sway 1.12 with its headless backend and `output HEADLESS-1 scale 1.5`; the suite
then asserts the reported factor, and `ALBOR_EXPECT_SCALE=1.5` makes the assertion exact
rather than a capability skip. Weston advertises neither `wp_fractional_scale_v1` nor
`xdg_toplevel_icon_manager_v1`, so the headless run asserts the icon no-global path (no icon
buffers, no protocol error) and skips only the attachment assertions. The coverage job runs the
icon tests a second time under labwc 0.20.2 in a container, which advertises the manager, so the
icon client path is measured instead of skipped; KWin 6.8 proves the same path on a desktop. The
headless compositors the CI job runs advertise `zxdg_decoration_manager_v1`, so the fixed-frame
libdecor capability assertions skip there; a compositor without it, such as GNOME, exercises the
client-side frame path. The
Linux CI jobs run the Wayland, X11 and example suites on lavapipe. A headless compositor has no real input devices or decorations, so a
compositor-driven popup dismissal and the decorated desktop path still need a real Wayland
session; the suite does not claim desktop parity.

The X11 adapter resolves its device scale once per window, in this order: `GDK_SCALE` when it
names a factor between 1 and 4, then the `Xft.dpi` value the session publishes on the root
window, then the screen's own millimetre size, then 1.0. An implausible density falls through
to the next source, and the result is rounded to a quarter step. The server sizes a window in
device pixels, so a logical request is multiplied by that factor when the window is created or
resized, a configure divides it back out for the metrics the layout measures against, and every
pointer position is divided by it before it reaches the tree; without that mapping the scene is
drawn at one extent and shown in another, which shrinks the window and its text.

A transient popup is an override-redirect window, which the window manager neither decorates nor
places: the adapter hangs it under the trigger rectangle of its owner, flips it above that
rectangle when the screen bottom leaves no room, slides it back from the screen edge, marks it
`_NET_WM_WINDOW_TYPE_POPUP_MENU` with its owner as `WM_TRANSIENT_FOR`, takes an active pointer
grab, and dismisses it on the first press outside its bounds, which raises the same closed
notification a Wayland `xdg_popup.done` does. A close request the window manager sends
(`WM_DELETE_WINDOW`) tears the native window down and raises that notification too, which is what
drops the framework stage and lets the last window end the run. X11 remains Tier 2: it has no
IME and no fractional scale protocol.

## A display on a remote X11 host

A host with only X11 is not a Wayland host. It can still host a **nested Weston** whose
backend draws into the X11 display:

```sh
weston --backend=x11-backend.so --socket=wayland-0
```

Then run the application with `WAYLAND_DISPLAY=wayland-0` on that host. `XWayland` is not a
substitute: it lets X11 applications run on a Wayland host, which is the opposite direction.

## Limits and follow-ups

- **File dialogs and system appearance** ride the XDG desktop portals over the session bus, which
  needs `dbus-1` at build time and a running `org.freedesktop.portal.Desktop` at run time. The chooser
  is single selection, because a multiple selection changes the public API; the accent colour is not
  mirrored, so only `color-scheme` reaches the window. A host without a portal refuses the panel and
  keeps the portable dark scheme.
- **Platform font resolution** resolves a family and weight through fontconfig and hands over its sfnt bytes; embedded text never reaches it, and a host without fontconfig degrades to embedded-only.
- **Vulkan** with Wayland/X11 WSI is the GPU path, and `render-albor` is the default Linux renderer when the
  Vulkan loader is present. Blend2D stays the portable fallback.
- **AT-SPI** accessibility lives in `albor/accessibility/accessibility_platform.linux.c++` and answers on the
  D-Bus accessibility bus the `org.a11y.Bus` launcher names, with the session bus as the fallback. A publish
  rebuilds the indexed object tree and broadcasts `children-changed` on the application root, but only when
  the roots actually changed. A client request is queued on the dispatch thread and run by the next publish,
  so application code never runs off the UI thread. Role, role name, name, description, interfaces, bounds,
  state, action, range, text, editable text and radio-group selection are exposed, and the adapter is
  platform neutral above that surface, so X11 applications are served by the same bridge. A write or an
  action reply reports that the request was accepted and queued for the next publish, which is when
  application code runs it; a node that changes its mind by then refuses silently, because AT-SPI carries no
  deferred answer. The gaps are shared with macOS and Windows: only structure is announced, so state, name,
  selection and focus changes raise no event; a list and a tab view do not expose container selection yet;
  and an index-based object path can go stale after a republish. On Linux alone the extents are the published
  logical bounds rather than screen coordinates, because the adapter never learns where its window sits.
  `dbus-1` is a build-time dependency.
- **X11** is the Tier 2 adapter, built from `albor/platform/linux/x11/`.
- **Clipboard** is the `wl_data_device` text selection. Each offer keeps the MIME types it
  advertised, a paste requests the flavour the offer named, and the selection is read only while
  the client holds keyboard focus; an empty copy clears the selection and the own source serves a
  copy the compositor does not offer back. A copy uses the latest input serial the client's own
  keyboard reported, so the seat accepts the selection; an unfocused programmatic copy that has no
  current serial is refused rather than installing a source the compositor cannot validate. The
  suite runs under a seat-bearing Weston, because a seatless compositor carries no clipboard. The
  shared `PlatformClipboardContract` suite runs beside it in the same seat-bearing step, while the
  seatless headless jobs exclude both.
- **X11 clipboard** is the ICCCM `CLIPBOARD` selection, owned and served from a hidden 1x1 window on
  the shared X11 connection. A copy installs the window as owner and keeps the UTF-8 text; a paste
  asks the owner for `TARGETS`, then `UTF8_STRING`, falling back to `STRING` and `TEXT` converted to
  UTF-8. A payload above 64 KiB is served and read through `INCR` in 32 KiB chunks, an empty copy
  disowns the selection even when a foreign client holds it, and a copy the process owns is answered
  from its local record without a requestor round trip. A paste pumps the shared connection with a
  500 ms bound and stashes window events it passes, which the loop drains before it reads the next
  queued event, in arrival order. A `SELECTION_CLEAR`
  is checked against the server's current owner, because the clear our own release produces can
  arrive after a later copy; the X11 suite proves both directions under Xvfb. The shared
  `PlatformClipboardContract` suite runs beside it on the same Xvfb display.
- A headless Weston has no seat, so real input devices and a compositor-driven popup dismissal
  need a desktop session; the shared clipboard contract suite and the Wayland clipboard suite are
  excluded from the seatless runs and run in the Xvfb + Weston X11 step, where the seat exists. The
  Wayland platform suite still runs on the headless compositor: it covers activation's no-op
  fallback, the popup dismissal rebuild is judged by code plus the framework's hide/show popup test,
  and an outside press in the owner window is covered by the widget suite through the real input
  dispatcher.

## CI

The Linux debug, release and coverage jobs run in `.github/workflows/build-linux.yml` with
lavapipe. Only the `linux-floor` job, which runs the floor check on `almalinux:9`, is disabled
with `if: false`. The jobs
install the Wayland, Pango, Cairo and D-Bus development packages, run `albor-linux-tests`
after `albor-tests`, add a second run under a scale-2 Weston, run the shared clipboard contract
suite and the X11 platform and clipboard suites on a bare Xvfb `:99`, and start a nested Weston
with `--backend=x11-backend.so` on the same Xvfb for the seat-bearing Wayland clipboard and
contract suites. The headless Weston runs exclude both clipboard suites, because a seatless
compositor carries no clipboard. The AlmaLinux job also ends with
`build/check-linux-floor.sh`, which rejects a newer `GLIBC`, `GLIBCXX` or `CXXABI`.
