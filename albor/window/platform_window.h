#pragma once

#include <memory>
#include <string_view>

#include "albor/core/geometry.h"
#include "albor/core/native_window_handle.h"
#include "albor/core/text_range.h"
#include "albor/ui/ui_event.h"
#include "albor/window/system_appearance.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

namespace albor
{
    // the window events a platform backend raises, which keeps a native window free of framework types (§5.3)
    class PlatformWindowListener
    {
    public:
        virtual ~PlatformWindowListener() = default;

        // report that the native window changed its size or its backing scale factor
        virtual void on_platform_resize(const WindowMetrics& metrics) = 0;

        // ask the framework whether the close request may proceed, because the application may veto it (§5.2)
        virtual bool on_platform_close_request() = 0;

        // report that the native window closed, which follows a granted close request (§5.2)
        virtual void on_platform_closed() = 0;

        // report that the platform pacing source asks for another frame
        virtual void on_platform_frame() = 0;

        // report a normalized input event, which the platform adapter produces in logical coordinates (§5.3, §8.3)
        virtual void on_platform_event(const Event& event) = 0;

        // report that the native window lost key status, which ends a drag no release can finish (§5.3, §8.3)
        virtual void on_platform_focus_lost() = 0;

        // report that the native window gained key status, which restores the focus cue (§5.3, §8.3)
        virtual void on_platform_focus_gained() {
            // a backend that carries no cue restores nothing, which is the quiet default of §8.3
        }

        // report that the pointer left the window, which ends a hover no move can end (§5.3, §8.3)
        virtual void on_platform_pointer_exited() = 0;

        // report that the appearance the system renders with changed while the window is alive (§5.3, §8.4)
        virtual void on_platform_appearance_changed(const SystemAppearance& appearance) = 0;
    };

    // the platform half of a window, which every native backend implements (§5.3)
    class PlatformWindow
    {
    public:
        virtual ~PlatformWindow() = default;

        // attach the listener the native window raises events into
        virtual void set_listener(PlatformWindowListener* listener) = 0;

        // put the native window on screen
        virtual void show() = 0;

        // bring the window to the front and give it key status, which a dialog open and close needs (§5.1)
        virtual void activate() = 0;

        // take the native window off screen
        virtual void hide() = 0;

        // replace the native window title
        virtual void set_title(std::string_view title) = 0;

        // resize the native window in logical pixels
        virtual void set_size(Size size) = 0;

        // read the authoritative native window metrics
        [[nodiscard]] virtual WindowMetrics metrics() const = 0;

        // hand out the native object a renderer backend attaches to, which is opaque here (§3.5, AD-05)
        [[nodiscard]] virtual NativeWindowHandle native_handle() const = 0;

        // hand out the native window itself, which an owned popup uses as its parent (§5.1)
        [[nodiscard]] virtual NativeWindowHandle native_window_handle() const { return NativeWindowHandle{}; }

        // hand out the cast inset a popup this window owns reserves, which the window server does not draw (§5.2)
        [[nodiscard]] virtual float popup_shadow_inset() const {
            // a platform whose window server draws the popup shadow reserves no inset (§5.2)
            return 0.0f;
        }

        // report whether a popup can present per pixel alpha, which the card margin depends on (§5.2)
        [[nodiscard]] virtual bool popup_presents_alpha() const {
            // a platform that has no transparent popup visual cannot show a card margin (§5.2)
            return false;
        }

        // report whether the window server draws a popup shadow, which the card then leaves to it (§5.2)
        [[nodiscard]] virtual bool popup_shadow_from_window_server() const {
            // a platform that draws no window shadow leaves the cast to the card (§5.2)
            return false;
        }

        // recompute the popup shadow from the frame the window server last presented (§5.2)
        virtual void invalidate_popup_shadow() {
            // a platform that draws no window shadow has nothing to recompute (§5.2)
        }

        // replace the cast margin a created popup reserves, which a surface that refuses alpha invalidates (§5.2)
        virtual void set_content_inset(float inset) {
            // a platform that reserved no margin has nothing to replace (§5.2)
            (void)inset;
        }

        // dismiss a shown popup the way an outside press does, which notifies the listener (§5.1, §5.2)
        virtual void dismiss_popup() {
            // a platform that owns no transient surface has nothing to dismiss (§5.1)
        }

        // read the appearance the system renders with, which a theme follows (§5.3, §8.4)
        [[nodiscard]] virtual SystemAppearance system_appearance() const {
            // a backend that does not query the system reports the portable default, which is a dark scheme (§5.3)
            return SystemAppearance{};
        }

        // ask the native window to present another frame
        virtual void request_frame() = 0;

        // hand the input method's anchor over, which is the caret rect a candidate window is placed by (§8.3)
        virtual void set_text_anchor(Rect anchor) {
            // the anchor is a no-op where no input method exists, which is the portable default (§8.3)
            (void)anchor;
        }

        // hand the document selection over, which is what an input method replaces by range (§8.3)
        virtual void set_text_selection(TextInputRange selection) {
            // the selection is a no-op where no input method exists, which is the portable default (§8.3)
            (void)selection;
        }

        // report whether a frame was requested and not yet drawn, which is per window pacing (AD-18b)
        [[nodiscard]] virtual bool frame_requested() const = 0;

        // report whether the native window is currently on screen
        [[nodiscard]] virtual bool visible() const = 0;

        // close the native window without raising a close request
        virtual void close() = 0;

        // build a native window from the options, returning null when the platform refuses them
        [[nodiscard]] static std::unique_ptr<PlatformWindow> create(const WindowOptions& options);
    };
} // namespace albor
