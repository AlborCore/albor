#pragma once

#include <functional>
#include <memory>

#include "albor/core/geometry.h"
#include "albor/window/window_handle.h"

namespace albor
{
    // the reactive engine the menu rows register their properties over (§7.2)
    class BindingEngine;

    // the text engine a menu row measures its label through (§9.1)
    class TextEngine;

    // the palette and metrics a popup menu resolves its card through (§6.1)
    class Theme;

    // the node the popup hangs from, which is the control that asked for it (§8.3)
    class UiNode;

    // the menu a popup presents, which the caller fills at open time (§8.3)
    class Menu;

    // the host that owns the native surface, which is the application in a live process (§5.1)
    class PopupHost;

    // one transient menu surface, which a control opens at a point and releases with itself (§5.1, §8.3)
    class MenuPopup final
    {
    public:
        // the fill a caller contributes at each opening, which evaluates the current state (§8.3)
        using MenuBuilder = std::function<void(Menu&)>;

        // build an empty handle, which owns no surface until it is opened (§5.1)
        MenuPopup() = default;

        // release the surface through the host that opened it, if that host is still current (§5.1)
        ~MenuPopup();

        // a surface is owned by one popup handle, so a second copy would release it twice (§5.1)
        MenuPopup(const MenuPopup&) = delete;

        // a surface is owned by one popup handle, so a second copy would release it twice (§5.1)
        MenuPopup& operator=(const MenuPopup&) = delete;

        // open a fresh surface at the point, which measures the menu before it asks the host (§5.1, §8.3)
        [[nodiscard]] bool open(const UiNode& anchor, BindingEngine& engine, TextEngine& text, Point point, const Theme* theme, const MenuBuilder& builder, std::function<void()> on_closed);

        // hide the live surface without destroying its tree, which a chosen row does before acting (§5.1)
        void close();

        // destroy the surface and its tree, which the owning control does when it dies or reopens (§5.1)
        void destroy();

    private:
        // the surface this handle owns, which is invalid while none is open (§5.1)
        WindowHandle m_handle{};

        // the host that opened the surface, because only its registry may release it (§5.1)
        PopupHost* m_host = nullptr;

        // whether the surface is shown, which a close or native dismissal clears (§5.1)
        bool m_open = false;

        // the work the control installs for a native dismissal (§5.1)
        std::function<void()> m_on_closed;
    };
} // namespace albor
