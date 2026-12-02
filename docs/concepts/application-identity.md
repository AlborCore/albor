# Application icons and identity

Albor gives the process an application icon and a reverse-DNS application identity, and gives a
window an optional icon of its own. A native window adopts both when it is created.

## Setting the application values

```cpp
#include <memory>
#include <vector>

#include "albor/application/application.h"
#include "albor/render/icon_set.h"
#include "albor/resources/embedded_image.h"

albor::Application& application = albor::Application::instance();

std::vector<std::shared_ptr<const albor::ImageResource>> sizes;
sizes.push_back(albor::resources::ImageRegistry::load_file("icons/app-16.png"));
sizes.push_back(albor::resources::ImageRegistry::load_file("icons/app-32.png"));
sizes.push_back(albor::resources::ImageRegistry::load_file("icons/app-256.png"));

application.set_application_icon(std::make_shared<albor::IconSet>(std::move(sizes)));
application.set_application_id("org.example.app");
```

`IconSet` wraps decoded `ImageResource` handles and keeps the sizes in the order supplied. Null
handles are dropped. `largest()` picks the largest area and `closest_to(extent)` picks the nearest
width, which a platform uses when a title bar asks for a metric.

`ImageRegistry::load_file` is the development path. A compiled asset embeds the PNG bytes with
`albor_build_icon_assets` below, or registers `resources::EmbeddedImage` bytes through
`ImageRegistry::register_image`.

A window that names no icon inherits the application icon. A dialog may carry its own:

```cpp
albor::WindowOptions dialog;
dialog.title = "Preferences";
dialog.icon = preferences_icon;
```

The values are **creation-time**. Set them before creating the windows that should inherit them.
The icon is per window on Windows and X11. On macOS any titled window's icon becomes the
application image, so a dialog with its own icon changes the Dock and app-switcher image for the
whole run, and closing it does not restore the previous image.

The application identity is process-wide. When `set_application_id` names one, every window carries
it and a per-window `WindowOptions::application_id` is ignored. The per-window value applies only
when the application names none.

## Embedding icon assets

```cmake
albor_build_icon_assets(my_app
    APP_ID org.example.app
    ICONS
        16  "assets/app-16.png"
        32  "assets/app-32.png"
        48  "assets/app-48.png"
        256 "assets/app-256.png")

target_link_libraries(my_app PRIVATE albor)
```

The helper checks each PNG header and declared size, embeds the bytes, writes
`albor_embedded_icons.h` under the build directory and adds that directory to the target's include
path:

```cpp
#include "albor_embedded_icons.h"

application.set_application_icon(albor::generated::application_icon());
application.set_application_id(std::string(albor::generated::APPLICATION_ID));
```

Every declared size must be a square PNG of that exact extent, the same size may not be declared
twice, and the set must carry at least one icon. The generated accessor decodes the set once per
process.

## Platform behavior

| platform | native mechanism |
| --- | --- |
| Windows | per-window `WM_SETICON` with `ICON_SMALL` and `ICON_BIG`; `SetCurrentProcessExplicitAppUserModelID` groups the taskbar button |
| macOS | `NSApp.applicationIconImage`; AppKit has no per-window title-bar icon, so any titled window's icon becomes the process image |
| Linux Wayland | `xdg_toplevel_set_app_id` for the identity, and `xdg-toplevel-icon-v1` buffer attachment for the icon where the compositor advertises `xdg_toplevel_icon_manager_v1` |
| Linux X11 | `WM_CLASS` and `_NET_WM_ICON` on each top-level window |

A window without an icon or identity keeps the platform default, which is the behavior before
these values existed.

On Wayland the icon travels with the application when the compositor advertises
`xdg_toplevel_icon_manager_v1` (`xdg-toplevel-icon-v1`, staging at wayland-protocols 1.50). The adapter
attaches one shared-memory buffer per square size in the `IconSet`, so the title bar, the task manager
and the window switcher draw the pixels the process was built with instead of resolving a desktop
entry. The protocol carries square buffers only, so a non-square size is skipped there while X11 still
writes it. A compositor without the global keeps the desktop-entry behavior below, and Mutter has no
`xdg-toplevel-icon` implementation today.

## Packaging the framework cannot generate

The runtime values cover the live window. The file, Finder and launcher icons belong to the
application's packaging.

### Windows

The Explorer and file icon comes from an `.ico` resource embedded in the executable:

```rc
// app.rc
IDI_ICON1 ICON "app.ico"
```

```cmake
target_sources(my_app PRIVATE app.rc)
```

The window icon that the framework sets at runtime is independent of this resource.

### macOS

The Finder and launcher icon comes from an application bundle. Build the target as a bundle,
ship an `.icns`, and name it in `Info.plist`:

```cmake
set_target_properties(my_app PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
```

```xml
<key>CFBundleIdentifier</key>
<string>org.example.app</string>
<key>CFBundleIconFile</key>
<string>AppIcon</string>
```

Put `AppIcon.icns` in `Contents/Resources`. The bundle identifier is the macOS application
identity; `set_application_id` does not change it, so the two should agree.

### Linux

The compositor and the launcher resolve the icon from the desktop entry whose basename matches the
toplevel `app_id`:

```ini
# share/applications/org.example.app.desktop
[Desktop Entry]
Type=Application
Name=Example
Exec=my_app
Icon=org.example.app
```

Install the PNGs under the hicolor theme:

```text
share/icons/hicolor/16x16/apps/org.example.app.png
share/icons/hicolor/32x32/apps/org.example.app.png
share/icons/hicolor/48x48/apps/org.example.app.png
```

The desktop entry stays required for the launcher icon and for taskbar grouping, and for compositors
that do not implement `xdg-toplevel-icon-v1`. A package that may not install outside its own directory
(a KiCad plugin, an AppImage payload, an uninstalled build tree) gets its toplevel icon from the
`IconSet` on a compositor with the protocol, and keeps the compositor placeholder where there is none.

For X11, the window manager matches `WM_CLASS`; a desktop entry may name it with
`StartupWMClass=org.example.app`.

The `examples/app-icon` target in the repository is a working end-to-end example with the helper,
the generated accessor and the packaging notes.
