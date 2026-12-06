#include "albor/window/window_options.h"

namespace albor
{
    WindowChrome default_window_chrome(WindowRole role) {
        // a normal window carries the standard close, minimize, zoom and resize actions (§5.1)
        if (role == WindowRole::Normal)
            return WindowChrome{};
        // a dialog is a fixed, close-only surface unless it overrides a flag (§5.1)
        if (role == WindowRole::Dialog)
            return WindowChrome{.resizable = false, .minimizable = false, .maximizable = false, .closable = true};
        // a tool palette resizes but offers no minimize or zoom, which is the utility chrome (§5.1)
        if (role == WindowRole::Tool)
            return WindowChrome{.resizable = true, .minimizable = false, .maximizable = false, .closable = true};
        // a popup is borderless, so it carries no frame action at all (§5.1)
        return WindowChrome{.resizable = false, .minimizable = false, .maximizable = false, .closable = false};
    }

    WindowOptions::WindowOptions() {
        // the documented default is an 800 by 600 window, which is what the spec shows (§5.1)
        size = Size{800.0f, 600.0f};
    }

    const char* WindowOptions::validation_error() const {
        // a window with no title is unnamed in the window list and to assistive technology (§5.1)
        if (title.empty())
            return "window title must not be empty";
        // a window with no area cannot be laid out or presented
        if (size.width <= 0.0f || size.height <= 0.0f)
            return "window size must be positive";
        // a popup is a transient surface, so it never participates in window modality (AD-08, §5.1)
        if (role == WindowRole::Popup && modality != Modality::None)
            return "a popup window cannot be modal";
        // a tool window is a utility surface, so it never participates in window modality (AD-08, §5.1)
        if (role == WindowRole::Tool && modality != Modality::None)
            return "a tool window cannot be modal";
        // a popup draws no frame, so it never overrides the chrome it does not carry (§5.1)
        if (role == WindowRole::Popup && (resizable.has_value() || minimizable.has_value() || maximizable.has_value() || closable.has_value()))
            return "a popup window cannot override its chrome";
        // a maximized window is resized by definition, so maximize requires resize (§5.1)
        const WindowChrome resolved = chrome();
        if (resolved.maximizable && !resolved.resizable)
            return "a maximizable window must be resizable";
        // a window modal window blocks its parent, so it names one (§5.1)
        if (modality == Modality::WindowModal && !parent.valid())
            return "a window modal window needs a parent";
        // the dialog conventions describe a dialog, so no other role carries a non default set (§5.1, §8.3)
        if (role != WindowRole::Dialog && dialog != DialogConventions{})
            return "dialog conventions apply to a dialog window";
        // an inset the window cannot hold leaves no content area, which the platform would have to refuse (§5.2)
        if (!(content_inset >= 0.0f) || content_inset * 2.0f >= size.width || content_inset * 2.0f >= size.height)
            return "window content inset must leave a positive content area";
        // every creatable option set is valid once the rules above hold
        return nullptr;
    }

    bool WindowOptions::valid() const {
        // an option set is creatable exactly when it reports no reason to refuse it (§5.1)
        return validation_error() == nullptr;
    }

    bool WindowOptions::is_top_level() const {
        // only a normal and a dialog window participate in the ordinary application window layer (§5.1)
        return role == WindowRole::Normal || role == WindowRole::Dialog;
    }

    WindowChrome WindowOptions::chrome() const {
        // the role supplies every flag the caller did not override (§5.1)
        WindowChrome resolved = default_window_chrome(role);
        // an explicit resize flag outranks the role default (§5.1)
        if (resizable.has_value())
            resolved.resizable = *resizable;
        // an explicit minimize flag outranks the role default (§5.1)
        if (minimizable.has_value())
            resolved.minimizable = *minimizable;
        // an explicit maximize flag outranks the role default (§5.1)
        if (maximizable.has_value())
            resolved.maximizable = *maximizable;
        // an explicit close flag outranks the role default (§5.1)
        if (closable.has_value())
            resolved.closable = *closable;
        // a fixed frame offers no action that would resize it, so an unset dependent flag resolves false (§5.1)
        if (!resolved.resizable && !minimizable.has_value())
            resolved.minimizable = false;
        // maximize follows the same dependency, while an explicit value still wins (§5.1)
        if (!resolved.resizable && !maximizable.has_value())
            resolved.maximizable = false;
        return resolved;
    }

    bool WindowOptions::allows_resize() const {
        // the resolved chrome is the one answer, which no adapter re-derives (§5.1)
        return chrome().resizable;
    }

    bool WindowOptions::allows_minimize() const {
        // the resolved chrome is the one answer, which no adapter re-derives (§5.1)
        return chrome().minimizable;
    }

    bool WindowOptions::allows_maximize() const {
        // the resolved chrome is the one answer, which no adapter re-derives (§5.1)
        return chrome().maximizable;
    }

    bool WindowOptions::allows_close() const {
        // the resolved chrome is the one answer, which no adapter re-derives (§5.1)
        return chrome().closable;
    }
} // namespace albor
