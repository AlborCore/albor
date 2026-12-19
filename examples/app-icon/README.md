# Application icon

This example gives the application an icon and a reverse-DNS identity, then opens one
window. It is the working form of [Application icons and identity](../../docs/concepts/application-identity.md).

```cmake
albor_build_icon_assets(albor-app-icon
    APP_ID org.albor.examples.appicon
    ICONS
        16 app-16.png
        32 app-32.png
        48 app-48.png)

target_link_libraries(albor-app-icon PRIVATE albor)
```

The helper embeds the PNG bytes, generates `albor_embedded_icons.h`, and adds the generated
directory to the target's include path. The application applies the generated values before it
creates its first window:

```cpp
albor::Application& application = albor::Application::instance();
application.set_application_icon(albor::generated::application_icon());
application.set_application_id(std::string(albor::generated::APPLICATION_ID));
```

## What the framework shows

| platform | at runtime |
| --- | --- |
| Windows | the window icon in the title bar, Alt-Tab switcher and taskbar; the identity groups the taskbar button |
| macOS | the application image in the Dock and the application switcher; there is no per-window title-bar icon, so any titled window's icon becomes the process image |
| Linux Wayland | the toplevel `app_id`, which the compositor matches against a desktop entry, and the `IconSet` through `xdg-toplevel-icon-v1` where the compositor advertises `xdg_toplevel_icon_manager_v1` |
| Linux X11 | `WM_CLASS` and `_NET_WM_ICON`, which the window manager, taskbar and launcher read |

## What the application still packages

These artifacts are owned by the application, not by the framework, and this example does not
generate them:

### Windows — executable icon

The Explorer and file icon comes from an `.ico` resource embedded in the executable:

```rc
// app.rc
IDI_ICON1 ICON "app.ico"
```

```cmake
target_sources(albor-app-icon PRIVATE app.rc)
```

The runtime window icon is still the one set above; the `.rc` makes the executable file itself
carry an icon.

### macOS — bundle icon

The Finder and launcher icon comes from an application bundle. Build the target as a bundle,
ship an `.icns`, and name it in `Info.plist`:

```cmake
set_target_properties(albor-app-icon PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
```

```xml
<!-- Info.plist -->
<key>CFBundleIdentifier</key>
<string>org.albor.examples.appicon</string>
<key>CFBundleIconFile</key>
<string>AppIcon</string>
```

Put `AppIcon.icns` in `Contents/Resources`. The bundle identifier is the macOS platform
identity; `set_application_id` cannot replace it, so the two should agree.

### Linux — desktop entry and launcher icon

The compositor resolves the launcher icon from the `.desktop` entry whose basename matches the
toplevel `app_id`; the desktop entry remains required for the launcher icon, taskbar grouping and
compositors without `xdg-toplevel-icon-v1`:

```ini
# share/applications/org.albor.examples.appicon.desktop
[Desktop Entry]
Type=Application
Name=Albor Application Icon
Exec=albor-app-icon
Icon=org.albor.examples.appicon
```

Install the matching PNGs under the hicolor theme:

```text
share/icons/hicolor/16x16/apps/org.albor.examples.appicon.png
share/icons/hicolor/32x32/apps/org.albor.examples.appicon.png
share/icons/hicolor/48x48/apps/org.albor.examples.appicon.png
```

For X11, the window manager matches `WM_CLASS`; a desktop entry may name it with
`StartupWMClass=org.albor.examples.appicon`.

## Build

```sh
cmake --preset debug
cmake --build --preset debug --target albor-app-icon
./.build-debug/examples/app-icon/albor-app-icon
```
