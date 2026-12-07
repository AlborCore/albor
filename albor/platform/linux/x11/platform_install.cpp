#include <optional>
#include <string>

#include "albor/core/env.h"
#include "albor/platform/linux/x11/clipboard.h"
#include "albor/platform/linux/x11/event_loop.h"

namespace
{
    // the installer that registers the xcb factories at load, so linking the adapter is the selection (§5.3, AD-16)
    struct PlatformAutoInstall
    {
        PlatformAutoInstall() {
            // the wayland session keeps its own adapter, which the umbrella links beside this one
            const std::optional<std::string> wayland_display = albor::core::get_environment_variable("WAYLAND_DISPLAY");
            const std::optional<std::string> session_type = albor::core::get_environment_variable("XDG_SESSION_TYPE");
            const bool wayland_session = wayland_display.has_value() || (session_type.has_value() && *session_type == "wayland");
            const std::optional<std::string> display = albor::core::get_environment_variable("DISPLAY");
            // an x11 host is the one with a display and no wayland session, which the factories install on
            if (wayland_session || !display.has_value() || display->empty())
                return;
            // the clipboard surface is installed before the windows, which no native object needs (§3.5)
            albor::x11::install_x11_clipboard();
            // the window and loop factories follow, which the platform owns (§5.3)
            albor::x11::install_x11_platform();
        }
    };

    // the installer is never referenced, because the load runs it before any factory is read (§5.3)
    const PlatformAutoInstall g_platform_auto_install;
} // namespace
