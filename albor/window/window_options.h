#pragma once

#include <memory>
#include <optional>
#include <string>

#include "albor/core/geometry.h"
#include "albor/core/native_window_handle.h"
#include "albor/window/window_handle.h"

namespace albor
{
    // the raster sizes a window icon carries, which the platform picks from (§5.1)
    class IconSet;

    // the inset a popup reserves around its card for the cast the framework draws, in logical pixels (§5.2, §6.2)
    inline constexpr float POPUP_CONTENT_INSET = 24.0f;

    // the immutable creation time OS window style of a window (AD-08, §5.1)
    enum class WindowRole
    {
        // standard top level application window
        Normal,

        // secondary window, typically with a parent
        Dialog,

        // floating utility palette or inspector window
        Tool,

        // temporary non activating surface
        Popup
    };

    // the framework enforced behavioural constraint of a window, which is separate from its role (§5.1)
    enum class Modality
    {
        // the window takes no input away from the others
        None,

        // the window blocks its parent window only
        WindowModal,

        // the window blocks every window of the application
        ApplicationModal
    };

    // the keyboard and focus conventions a dialog follows, which is what makes a dialog behave like one (§5.1, §8.3)
    struct DialogConventions
    {
        // whether escape dismisses the dialog unless a child popup consumed it
        bool escape_dismisses = true;

        // whether return runs the default control when nothing claimed the key
        bool return_invokes_default = true;

        // whether the first focusable control takes focus once the tree is arranged
        bool focus_first_control = true;

        // compare two convention sets field by field
        friend bool operator==(const DialogConventions& lhs, const DialogConventions& rhs) = default;
    };

    // the native frame actions a window offers, which the role defaults supply unless an option overrides them (§5.1)
    struct WindowChrome
    {
        // whether the user may resize the frame, where false pins its extent
        bool resizable = true;

        // whether the frame offers the minimize action
        bool minimizable = true;

        // whether the frame offers the maximize action, which requires resize
        bool maximizable = true;

        // whether the frame offers the title bar close action
        bool closable = true;

        // compare two chrome sets field by field
        friend bool operator==(const WindowChrome& lhs, const WindowChrome& rhs) = default;
    };

    // the chrome the role carries when an option does not override it (§5.1)
    [[nodiscard]] WindowChrome default_window_chrome(WindowRole role);

    // the creation time description of a window, which the platform turns into a native window (§5.1)
    struct WindowOptions
    {
        // the window title, which the window manager and assistive technology announce (§5.1)
        std::string title = "Albor Application";

        // the window icon, where null inherits the application icon (§5.1)
        std::shared_ptr<const IconSet> icon;

        // the reverse-DNS identity the platform associates with the window, which the application id overrides (§5.3)
        std::string application_id;

        // the logical size the window opens at
        Size size;

        // the immutable OS window style
        WindowRole role = WindowRole::Normal;

        // the framework enforced modality
        Modality modality = Modality::None;

        // the keyboard and focus conventions a dialog follows, which is default for every other role (§5.1, §8.3)
        DialogConventions dialog{};

        // whether the user may resize the window, where unset adopts the role default and false pins the frame (§5.1)
        std::optional<bool> resizable;

        // whether the frame offers minimize, where unset adopts the role default (§5.1)
        std::optional<bool> minimizable;

        // whether the frame offers maximize, where unset adopts the role default and true requires resize (§5.1)
        std::optional<bool> maximizable;

        // whether the frame offers the title bar close action, where unset adopts the role default (§5.1)
        std::optional<bool> closable;

        // whether the window is on screen as soon as it is created
        bool visible = true;

        // the framework handle of the owner a transient surface follows, which is invalid for a top level window (§5.1)
        WindowHandle parent{};

        // the native owner the registry resolves from parent before the platform creates the window (§5.1)
        NativeWindowHandle native_parent{};

        // the owner content rectangle a popup anchors to, in logical content coordinates (§5.1)
        Rect anchor{};

        // the inset the platform leaves around a popup card, which the cast it paints falls into (§5.2, §6.2)
        float content_inset = 0.0f;

        // the default construction of the documented 800 by 600 window
        WindowOptions();

        // report whether the options describe a creatable window
        [[nodiscard]] bool valid() const;

        // report why the options are not creatable, which is empty when they are
        [[nodiscard]] const char* validation_error() const;

        // report whether the role participates in the ordinary application window layer
        [[nodiscard]] bool is_top_level() const;

        // resolve the four frame flags once against the role defaults (§5.1)
        [[nodiscard]] WindowChrome chrome() const;

        // report whether the native frame may be resized (§5.1)
        [[nodiscard]] bool allows_resize() const;

        // report whether the native frame offers the minimize action (§5.1)
        [[nodiscard]] bool allows_minimize() const;

        // report whether the native frame offers the maximize action (§5.1)
        [[nodiscard]] bool allows_maximize() const;

        // report whether the native frame offers the close action (§5.1)
        [[nodiscard]] bool allows_close() const;

        // compare two option sets field by field
        friend bool operator==(const WindowOptions& lhs, const WindowOptions& rhs) = default;
    };
} // namespace albor
