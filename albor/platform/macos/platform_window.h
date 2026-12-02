#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

#include "albor/core/geometry.h"
#include "albor/core/native_window_handle.h"
#include "albor/window/platform_window.h"
#include "albor/window/system_appearance.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

namespace albor
{
    // the opaque native state of one macOS window, defined only in the objective c++ translation unit (§3.5)
    struct MacosWindowState;

    // the appkit window that attaches a CAMetalLayer and reports resize, close and scale changes (§5.3, AD-16)
    class MacosPlatformWindow final : public PlatformWindow
    {
    public:
        // build the native window for the options, reporting a refusal by returning null
        [[nodiscard]] static std::unique_ptr<MacosPlatformWindow> create(const WindowOptions& options);

        // take the native window and its display link down
        ~MacosPlatformWindow() override;

        MacosPlatformWindow(const MacosPlatformWindow&) = delete;
        MacosPlatformWindow& operator=(const MacosPlatformWindow&) = delete;
        MacosPlatformWindow(MacosPlatformWindow&&) = delete;
        MacosPlatformWindow& operator=(MacosPlatformWindow&&) = delete;

        // override: attach the listener the native window raises events into
        void set_listener(PlatformWindowListener* listener) override;

        // override: put the native window on screen
        void show() override;

        // override: bring the window forward and give it key status (§5.1)
        void activate() override;

        // override: take the native window off screen
        void hide() override;

        // override: replace the native window title
        void set_title(std::string_view title) override;

        // override: resize the native window in logical pixels
        void set_size(Size size) override;

        // override: read the authoritative native window metrics
        [[nodiscard]] WindowMetrics metrics() const override;

        // override: hand out the metal layer a renderer backend attaches to (§3.5)
        [[nodiscard]] NativeWindowHandle native_handle() const override;

        // override: hand out the appkit window an owned popup attaches to (§5.1)
        [[nodiscard]] NativeWindowHandle native_window_handle() const override;

        // override: read the appearance the system renders with, which appkit is the authority on (§5.3, §8.4)
        [[nodiscard]] SystemAppearance system_appearance() const override;

        // override: ask the display link for another frame (§4.3, AD-16)
        void request_frame() override;

        // override: hand the text anchor over, which the content view holds for the input system (§8.3)
        void set_text_anchor(Rect anchor) override;

        // override: hand the document selection over, which the content view answers the selected query with (§8.3)
        void set_text_selection(TextInputRange selection) override;

        // override: report whether a frame was requested and not yet drawn (AD-18b)
        [[nodiscard]] bool frame_requested() const override;

        // override: report whether the native window is currently on screen
        [[nodiscard]] bool visible() const override;

        // override: the popup panel is non opaque, so its layer presents the frame alpha (§5.2)
        [[nodiscard]] bool popup_presents_alpha() const override;

        // override: appkit shadows the popup panel itself, so the card leaves the cast to it (§5.2)
        [[nodiscard]] bool popup_shadow_from_window_server() const override;

        // override: recompute the panel shadow from the frame appkit last presented (§5.2)
        void invalidate_popup_shadow() override;

        // override: replace the cast margin the popup reserves, which a surface that refuses alpha invalidates (§5.2)
        void set_content_inset(float inset) override;

        // override: dismiss the popup the way an outside press does, which notifies the control (§5.1)
        void dismiss_popup() override;

        // report how many times the window shadow was recomputed, which a test reads (§5.2)
        [[nodiscard]] std::uint64_t shadow_invalidation_count() const;

        // override: close the native window without raising a close request
        void close() override;

    private:
        // build the native window over its opaque state
        explicit MacosPlatformWindow(std::shared_ptr<MacosWindowState> state);

        // the opaque appkit state, which the notification blocks share so that they stay valid (§4.2)
        std::shared_ptr<MacosWindowState> m_state;
    };
} // namespace albor
