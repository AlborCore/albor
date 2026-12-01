#pragma once

#include <functional>
#include <memory>
#include <string_view>

#include "albor/core/native_window_handle.h"
#include "albor/ui/ui_event.h"
#include "albor/window/platform_window.h"
#include "albor/window/system_appearance.h"
#include "albor/window/window_handle.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

namespace albor
{

    // the framework half of a window, which owns the metrics, the options and the platform window (§5.1)
    class Window final : public PlatformWindowListener
    {
    public:
        // adopt a native window, which is null when the platform refused the options
        Window(WindowHandle handle, WindowOptions options, std::unique_ptr<PlatformWindow> platform);

        // take the native window down before the listener it points at disappears
        ~Window() override;

        Window(const Window&) = delete;
        Window& operator=(const Window&) = delete;
        Window(Window&&) = delete;
        Window& operator=(Window&&) = delete;

        // report whether the window owns a native window
        [[nodiscard]] bool alive() const;

        // hand out the handle that names this window
        [[nodiscard]] WindowHandle handle() const;

        // hand out the creation time options
        [[nodiscard]] const WindowOptions& options() const;

        // read the authoritative metrics the platform reports
        [[nodiscard]] WindowMetrics metrics() const;

        // put the window on screen
        void show();

        // bring the window to the front and give it key status, which a dialog open and close needs (§5.1)
        void activate();

        // take the window off screen
        void hide();

        // replace the window title
        void set_title(std::string_view title);

        // resize the window in logical pixels
        void set_size(Size size);

        // ask the platform to present another frame
        void request_frame();

        // hand the text input anchor over, which is where a candidate window is placed by (§8.3)
        void set_text_anchor(Rect anchor);

        // hand the document selection over, which is the range an input method reads and replaces (§8.3)
        void set_text_selection(TextInputRange selection);

        // hand out the native object a renderer backend attaches to (§3.5)
        [[nodiscard]] NativeWindowHandle native_handle() const;

        // hand out the native window itself, which an owned popup uses as its parent (§5.1)
        [[nodiscard]] NativeWindowHandle native_window_handle() const;

        // hand out the cast inset a popup owned by this window reserves, which the platform decides (§5.2)
        [[nodiscard]] float popup_shadow_inset() const;

        // report whether a popup owned by this window can present per pixel alpha (§5.2)
        [[nodiscard]] bool popup_presents_alpha() const;

        // report whether the window server draws the popup shadow, which the card then leaves to it (§5.2)
        [[nodiscard]] bool popup_shadow_from_window_server() const;

        // recompute the popup shadow from the frame the window server last presented (§5.2)
        void invalidate_popup_shadow();

        // replace the cast margin the popup reserves, which a surface that refuses alpha invalidates (§5.2)
        void set_content_inset(float inset);

        // dismiss a shown popup the way an outside press does, which notifies the closed handler (§5.1)
        void dismiss_popup();

        // read the appearance the system renders with, which the platform is the authority on (§5.3, §8.4)
        [[nodiscard]] SystemAppearance system_appearance() const;

        // install the callback an appearance change reaches, which is how a theme follows the system (§8.4)
        void set_appearance_handler(std::function<void(const SystemAppearance&)> handler);

        // install the callback a native close request consults before it may proceed (§5.2)
        void set_close_handler(std::function<bool()> handler);

        // install the callback a native close reports to, which is the Closed notification of §5.2
        void set_closed_handler(std::function<void()> handler);

        // install the callback a resize notification reaches
        void set_resize_handler(std::function<void(const WindowMetrics&)> handler);

        // install the callback a platform frame tick reaches
        void set_frame_handler(std::function<void()> handler);

        // install the callback a normalized input event reaches, which routes the native input of §8.3
        void set_input_handler(std::function<void(const Event&)> handler);

        // install the callback a native focus loss reaches, which cancels the drag the window held (§5.1, §8.3)
        void set_focus_lost_handler(std::function<void()> handler);

        // install the callback a native focus gain reaches, which restores the focus cue the window hid (§5.1, §8.3)
        void set_focus_gained_handler(std::function<void()> handler);

        // install the callback a pointer exit reaches, which ends the hover the window can no longer follow (§5.3, §8.3)
        void set_pointer_exited_handler(std::function<void()> handler);

        // install the callback a hide reaches, which cancels the drag before the surface leaves (§5.1, §8.3)
        void set_hidden_handler(std::function<void()> handler);

        // install the callback a successful show reaches, which repaints the surface it returned to (§5.1, §6.1)
        void set_shown_handler(std::function<void()> handler);

        // close the window outright, which is what a granted close request and application shutdown do (§5.2)
        void close();

        // report whether a close is still pending after the application vetoed it
        [[nodiscard]] bool close_pending() const;

        // report whether the window is currently on screen
        [[nodiscard]] bool visible() const;

        // override: report a native resize into the framework (§5.3)
        void on_platform_resize(const WindowMetrics& metrics) override;

        // override: consult the application before a native close proceeds (§5.2)
        bool on_platform_close_request() override;

        // override: report a native window close, which is the Closed notification of §5.2
        void on_platform_closed() override;

        // override: deliver a platform pacing tick to the frame handler (§4.3)
        void on_platform_frame() override;

        // override: deliver a normalized input event to the input handler (§5.3, §8.3)
        void on_platform_event(const Event& event) override;

        // override: report a native focus loss to the focus lost handler (§5.3, §8.3)
        void on_platform_focus_lost() override;

        // override: report a native focus gain to the focus gained handler (§5.3, §8.3)
        void on_platform_focus_gained() override;

        // override: report a pointer exit to the pointer exited handler (§5.3, §8.3)
        void on_platform_pointer_exited() override;

        // override: report a system appearance change to the appearance handler (§5.3, §8.4)
        void on_platform_appearance_changed(const SystemAppearance& appearance) override;

    private:
        // the handle that names this window
        WindowHandle m_handle;

        // the creation time options, kept because a role is immutable (§5.1)
        WindowOptions m_options;

        // the native window, which is null when the platform refused the options
        std::unique_ptr<PlatformWindow> m_platform;

        // the callback a close request consults, which vetoes when it returns false
        std::function<bool()> m_close_handler;

        // the callback a native window close reports to, which is null when nobody listens
        std::function<void()> m_closed_handler;

        // the callback a resize notification reaches
        std::function<void(const WindowMetrics&)> m_resize_handler;

        // the callback a platform frame tick reaches
        std::function<void()> m_frame_handler;

        // the callback a normalized input event reaches
        std::function<void(const Event&)> m_input_handler;

        // the callback a native focus loss reaches, which cancels the drag no release will finish (§8.3)
        std::function<void()> m_focus_lost_handler;

        // the callback a native focus gain reaches, which restores the cue the window hid (§8.3)
        std::function<void()> m_focus_gained_handler;

        // the callback a pointer exit reaches, which ends the hover the window can no longer follow (§8.3)
        std::function<void()> m_pointer_exited_handler;

        // the callback a hide reaches, which cancels the drag before the surface leaves (§8.3)
        std::function<void()> m_hidden_handler;

        // the callback a successful show reaches, which repaints a surface that retained nothing (§6.1)
        std::function<void()> m_shown_handler;

        // the callback an appearance change reaches, which is null when nobody listens (§8.4)
        std::function<void(const SystemAppearance&)> m_appearance_handler;

        // the last metrics the platform reported, which a null native window never updates
        WindowMetrics m_metrics;

        // whether a close was requested and vetoed, which the next frame may retry
        bool m_close_pending = false;

        // whether the framework itself closed the window, which makes the native close notification a repeat (§5.2)
        bool m_close_initiated = false;

        // whether the window is on screen
        bool m_visible = false;
    };

} // namespace albor
