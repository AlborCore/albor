#include "albor/widgets/menu_popup.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "albor/style/theme.h"
#include "albor/ui/ui_node.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/window/popup_host.h"

namespace albor
{
    namespace
    {
        // the extent a menu cascade reserves, which carries whether any branch needs a cast margin (§18.2)
        struct CascadeExtent
        {
            // the surface the menu and its branches need (§18.2)
            Size size{};

            // whether a branch exists, whose elevation cast needs room in the surface (§6.2)
            bool branch = false;
        };

        // measure one menu and every cascade it may open, which is the surface the popup must reserve (§18.2)
        CascadeExtent cascade_size(Menu& menu) {
            // the card is the menu at its natural extent, which the rows are placed in (§8.2)
            Size card{};
            menu.measure(SizeConstraints::unconstrained(), card);
            menu.arrange(Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, card));
            // the surface starts at the card it presents (§18.2)
            CascadeExtent extent{.size = card, .branch = false};
            for (const auto& child : menu.children()) {
                // a hidden row and a leaf open no branch, so they reserve no cascade (§18.2)
                const auto* row = dynamic_cast<const MenuItem*>(child.get());
                if (row == nullptr || !row->visible() || row->submenu() == nullptr)
                    continue;
                // the child branch reserves its own card and every deeper level (§18.2)
                const CascadeExtent branch = cascade_size(*row->submenu());
                // a cascade overlaps the parent by the corner radius and grows the surface to the right (§18.2)
                const float overlap = std::min(menu.corner_radius(), card.width);
                extent.size.width = std::max(extent.size.width, card.width + branch.size.width - overlap);
                // a branch that reaches below the parent card grows the surface vertically too (§18.2)
                extent.size.height = std::max(extent.size.height, row->bounds().y + branch.size.height);
                // the branch joins the cascade and carries its own elevation cast (§6.2)
                extent.branch = true;
            }
            return extent;
        }

        // report whether the menu presents anything, because an empty card must not open (§8.3)
        bool has_visible_row(const Menu& menu) {
            // every child is visited, because a hidden row stays in the menu (§8.2)
            for (const auto& child : menu.children()) {
                // a hidden child is not presented, so it cannot justify the surface (§8.2)
                if (!child->visible())
                    continue;
                // a row and a separator both occupy the card, so either one presents it (§8.2)
                if (dynamic_cast<const MenuItem*>(child.get()) != nullptr || dynamic_cast<const MenuSeparator*>(child.get()) != nullptr)
                    return true;
            }
            // a menu with no visible row has nothing to show (§8.3)
            return false;
        }
    } // namespace

    MenuPopup::~MenuPopup() {
        // the surface is released before the owner dies, because its tree holds callbacks into it (§5.1)
        destroy();
    }

    bool MenuPopup::open(const UiNode& anchor, BindingEngine& engine, TextEngine& text, Point point, const Theme* theme, const MenuBuilder& builder, std::function<void()> on_closed) {
        // a new request replaces the previous surface, because the anchor and the content change (§5.1)
        destroy();
        // a process with no host has nowhere to present a context menu (§5.1)
        PopupHost* const host = window_popup_host();
        if (host == nullptr)
            return false;
        // the menu is measured over the owner engines, which resolves its rows and its card size (§8.2, §9.1)
        Menu measured(&engine, &text);
        // the theme is installed before the builder, so an authored value still wins over it (§6.1, §8.4)
        if (theme != nullptr)
            measured.set_theme(theme);
        // the builder evaluates the current component state, which is what an open-time menu shows (§8.3)
        if (builder)
            builder(measured);
        // a menu with no visible row consumes the request without opening a surface (§8.3)
        if (!has_visible_row(measured))
            return false;
        // the card and every branch it can open decide the surface the popup has to reserve (§18.2)
        CascadeExtent extent = cascade_size(measured);
        // a cascade casts its elevation shadow past the child card, which the surface has to hold (§6.2)
        if (extent.branch) {
            const float reach = Menu::submenu_shadow().reach();
            extent.size.width += reach;
            extent.size.height += reach;
        }
        const Size size = extent.size;
        // the card face is the panel role, which the menu shares with every floating surface (§6.1)
        const Color background = theme != nullptr ? theme->palette().panel_background[state_index(ControlState::Normal)] : measured.background();
        // the cast reach is the margin the card needs to keep its shadow inside the surface (§5.2, §6.2)
        const float inset = measured.shadow_reach();
        // the anchor is the press point in owner space with a non empty extent (§5.1)
        const Rect anchor_rect = Rect::from_origin_size(Point{.x = anchor.bounds().x + point.x, .y = anchor.bounds().y + point.y}, Size{.width = 1.0f, .height = 1.0f});
        // the host owns the native window, so the handle is recorded before the builder can call back (§5.1)
        m_host = host;
        // the dismissal callback is retained, because a native close is what tells the owner (§5.1)
        m_on_closed = std::move(on_closed);
        // a fresh surface is opened every time, because the platform caches the anchor and the size (§5.1)
        m_handle = host->open_popup_with_inset(
            anchor, anchor_rect, size,
            [this, theme, builder](BindingEngine& popup_engine, TextEngine& popup_text) -> std::unique_ptr<UiNode> {
                // the popup tree owns its own menu, which measures against the popup engines (§8.1, §9.1)
                auto menu = std::make_unique<Menu>(&popup_engine, &popup_text);
                // the same theme reaches the popup tree, which is separate from the owner's theme walk (§6.1)
                if (theme != nullptr)
                    menu->set_theme(theme);
                // the builder repeats against the live engines, so every row is a real widget (§8.3)
                if (builder)
                    builder(*menu);
                // the owner hides the surface before a row acts, which closes the popup first (§5.1)
                menu->set_on_activating([this] { close(); });
                // the menu keeps its card natural inside the larger surface and dismisses on an outside press (§18.2)
                menu->set_popup_surface(true);
                // a press in the reserved room closes the popup, because it is outside every card (§5.1)
                menu->set_on_dismiss([this] { close(); });
                // the menu is the whole popup tree, which the surface arranges at its natural card size (§8.1, §18.2)
                return menu;
            },
            background,
            [this] {
                // a native dismissal ends the shown state before the control hears about it (§5.1)
                m_open = false;
                // the callback is taken once, because a repeated dismissal has nothing left to tell (§5.1)
                std::function<void()> callback = std::move(m_on_closed);
                // a moved callback is cleared, so a later destroy cannot run it twice (§5.1)
                m_on_closed = {};
                // the owner is told after the state is consistent (§5.1)
                if (callback)
                    callback();
            },
            inset);
        // a host that refused the surface leaves no live popup behind (§5.1)
        if (!m_handle.valid()) {
            m_host = nullptr;
            m_on_closed = {};
            return false;
        }
        // the surface is shown by the host, so the handle reports open from here (§5.1)
        m_open = true;
        return true;
    }

    void MenuPopup::close() {
        // a surface that is already hidden has nothing to close (§5.1)
        if (!m_open)
            return;
        // the shown state is cleared first, because the host call may notify the owner (§5.1)
        m_open = false;
        // a host that is no longer current cannot reach the window it opened (§5.1)
        PopupHost* const host = window_popup_host();
        // only the host that opened the surface may hide it (§5.1)
        if (m_handle.valid() && host != nullptr && host == m_host)
            host->close_popup(m_handle);
    }

    void MenuPopup::destroy() {
        // the handle and the host are captured before they are cleared, because the host call reads them (§5.1)
        const WindowHandle handle = m_handle;
        // the host is captured with the handle, because only its registry owns the window (§5.1)
        PopupHost* const host = m_host;
        // the state is cleared first, so a callback cannot reach a half destroyed handle (§5.1)
        m_handle = WindowHandle{};
        m_host = nullptr;
        m_open = false;
        m_on_closed = {};
        // a stale host is never called, because its registry died with the application (§5.1)
        if (handle.valid() && host != nullptr && window_popup_host() == host)
            host->destroy_popup(handle);
    }
} // namespace albor
