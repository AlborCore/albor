#include "albor/widgets/menu.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "albor/commands/command.h"
#include "albor/widgets/menu_item.h"

namespace albor
{
    namespace
    {
        // collect the visible enabled rows, which are the only keyboard stops (§18.2)
        std::vector<MenuItem*> focus_stops(const Menu& menu) {
            std::vector<MenuItem*> stops;
            for (const auto& child : menu.children()) {
                auto* item = dynamic_cast<MenuItem*>(child.get());
                if (item != nullptr && item->visible() && !item->disabled())
                    stops.push_back(item);
            }
            return stops;
        }

        // clear every row's focus, including a stale row that became hidden or disabled (§8.3)
        void clear_focus(const Menu& menu) {
            for (const auto& child : menu.children())
                if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr)
                    item->set_focused(false);
        }

        // report whether a child is the submenu the parent lays out beside its rows (§18.2)
        bool is_submenu(const UiNode& child) { return dynamic_cast<const Menu*>(&child) != nullptr; }

        // report whether a point lands inside a half open rectangle, which a hit test needs (§8.3)
        bool contains(const Rect& rect, Point point) { return !rect.empty() && point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height; }
    } // namespace

    MenuSeparator::MenuSeparator(BindingEngine* engine, std::string explicit_id) :
        Widget(engine, std::move(explicit_id)) {}

    void MenuSeparator::measure(const SizeConstraints& constraints, Size& out_size) {
        // the rule takes its thickness and asks for no width, because the menu stretches it to the full row (§8.2)
        const Size content{.width = 0.0f, .height = width()};
        // the offered constraints bind the row like any other child (§8.2)
        m_measured_size = constraints.constrain(content);
        // the preferred size follows the measured one, so the menu can query it (§8.2)
        m_preferred_size = m_measured_size;
        out_size = m_measured_size;
    }

    void MenuSeparator::paint_content(RenderContext& context) {
        // an unarranged or zero width separator draws nothing, because there is no line to record (§6.2)
        if (bounds().empty() || width() <= 0.0f)
            return;
        // the inset leaves the rule short of both row edges, which is what separates it from the card sides (§6.1)
        const float line_width = std::max(0.0f, bounds().width - inset() * 2.0f);
        // a rule with no inner width draws nothing, because the insets consumed the row (§6.1)
        if (line_width <= 0.0f)
            return;
        // the rule takes the colour the theme names, while an unthemed menu keeps the hairline it always drew (§6.1)
        const Color line = theme() != nullptr ? theme()->palette().menu_separator : Color::rgba(0.55f, 0.58f, 0.64f, 0.45f);
        // the rule is a horizontal line at the middle of the row, which is what separates groups (§6.1)
        context.draw_rect(Rect::from_origin_size(Point{.x = bounds().x + inset(), .y = bounds().y + (bounds().height - width()) * 0.5f}, Size{.width = line_width, .height = width()}), Paint{.fill = line});
    }

    bool MenuSeparator::hit_test(Point) const {
        // a separator carries no action, so no point belongs to it (§8.3)
        return false;
    }

    bool MenuSeparator::accepts_focus() const {
        // a separator is not a stop, because there is nothing to activate (§8.3)
        return false;
    }

    SemanticNode MenuSeparator::semantic_node() const {
        // the role is none, because a rule carries no meaning to a reader (§10.1)
        SemanticNode node{SemanticRole::None};
        // no name is announced, because the separator has no caption (§10.1)
        node.set_name({});
        // the node stays out of the semantic walk, which a role of none tells the tree (§10.1)
        return node;
    }

    void MenuSeparator::set_inset(float inset) {
        // the inset is clamped at zero, because a negative one would push the rule outside the row (§6.1)
        const float clamped = std::max(0.0f, inset);
        // the effective inset is read first, because an unchanged write repaints nothing (§6.1)
        const float previous = this->inset();
        // the write is stored, because an explicit value outranks the theme (§6.1)
        m_inset = clamped;
        // the write is recorded, because an authored inset outranks the theme (§6.1)
        m_inset_set = true;
        // the rule moves only when its effective inset changed (§6.1)
        if (previous != clamped)
            invalidate();
    }

    float MenuSeparator::inset() const {
        // an authored inset wins, because the author wrote it for this rule (§6.1)
        if (m_inset_set)
            return m_inset;
        // a themed rule takes the separator inset the design system names (§6.1)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_separator_inset);
        // the unthemed fallback keeps the rule full width, which is what the old menu drew (§6.1)
        return 0.0f;
    }

    void MenuSeparator::set_width(float width) {
        // the thickness is clamped at zero, because a negative one would draw no line and break the measure (§6.1)
        const float clamped = std::max(0.0f, width);
        // the effective thickness is read first, because an unchanged write remeasures nothing (§6.1)
        const float previous = this->width();
        // the write is stored, because an explicit value outranks the theme (§6.1)
        m_width = clamped;
        // the write is recorded, because an authored thickness outranks the theme (§6.1)
        m_width_set = true;
        // a new thickness changes the row height, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float MenuSeparator::width() const {
        // an authored thickness wins, because the author wrote it for this rule (§6.1)
        if (m_width_set)
            return m_width;
        // a themed rule takes the separator thickness the design system names (§6.1)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_separator_width);
        // the unthemed fallback keeps the hairline every menu drew (§6.1)
        return 1.0f;
    }

    Menu::Menu(BindingEngine* engine, TextEngine* text_engine, std::string explicit_id) :
        Widget(engine, std::move(explicit_id)), m_text_engine(text_engine) {}

    Menu::~Menu() {
        // the timer is cancelled before the rows unwind, because its tick reads the candidate (§7.3, §18.2)
        cancel_hover_timer();
    }

    MenuItem& Menu::add_item(Command& command, const ShortcutTable* shortcuts, Shortcut shortcut) {
        // the row is built over the engines the menu already carries, so the caller does not repeat them (§9.1)
        auto item = std::make_unique<MenuItem>(engine(), m_text_engine);
        // the command is bound before adoption, so the first publication reaches the row at once (§18.1)
        item->set_command(&command);
        // a named accelerator is presented as written, while the table resolves the command's own (§18.5)
        Shortcut presented = shortcut;
        if (shortcuts != nullptr && presented.key == Key::None) {
            const std::vector<Shortcut> bound = shortcuts->for_command(command.id());
            if (!bound.empty())
                presented = bound.front();
        }
        // the accelerator is spelled by the table when one is installed, which is the shared display rule (§18.5)
        if (shortcuts != nullptr && presented.key != Key::None)
            item->set_shortcut(*shortcuts, presented);
        // the raw pointer is kept for the caller, because the tree owns the object from here (§8.1)
        MenuItem* const adopted = item.get();
        // the row joins the menu, which is what lays it out and routes its events (§8.1)
        add_child(std::move(item));
        return *adopted;
    }

    MenuItem& Menu::add_item(std::string label, std::string explicit_id) {
        // the local row is built over the engines the menu already carries, so the caller does not repeat them (§9.1)
        auto item = std::make_unique<MenuItem>(engine(), m_text_engine, std::move(label), std::move(explicit_id));
        // the raw pointer is kept for the caller, because the tree owns the object from here (§8.1)
        MenuItem* const adopted = item.get();
        // the row joins the menu, which is what lays it out and routes its events (§8.1)
        add_child(std::move(item));
        return *adopted;
    }

    MenuSeparator& Menu::add_separator() {
        // the rule is built over the engine, because it still participates in layout and paint (§8)
        auto separator = std::make_unique<MenuSeparator>(engine());
        // the raw pointer is kept for the caller, because the tree owns the object from here (§8.1)
        MenuSeparator* const adopted = separator.get();
        // the rule joins the menu between the rows it separates (§18.2)
        add_child(std::move(separator));
        return *adopted;
    }

    Menu& Menu::add_submenu(std::string label, std::string explicit_id) {
        // the row is built over the engines the menu already carries, so the caller does not repeat them (§18.2)
        auto item = std::make_unique<MenuItem>(engine(), m_text_engine, std::move(label), std::move(explicit_id));
        // the child is owned by the parent menu, which keeps the cascade inside one tree and one popup (§18.2)
        auto submenu = std::make_unique<Menu>(engine(), m_text_engine);
        // the raw pointers are kept for the links, because the tree owns both objects from here (§8.1)
        MenuItem* const row = item.get();
        Menu* const child = submenu.get();
        // the row names the child and the child names the row, which is the cascade pair (§18.2)
        row->set_submenu(child);
        child->m_parent_row = row;
        // the child starts collapsed, because a submenu is only shown while its row is open (§18.2)
        child->set_visible(false);
        // the row precedes its child in the tree, so the row order stays the order the author wrote (§8.1)
        add_child(std::move(item));
        add_child(std::move(submenu));
        return *child;
    }

    Rect Menu::layout_bounds() const {
        // an arranged menu reports the card the parent gave it (§8.2)
        if (!m_card_bounds.empty())
            return m_card_bounds;
        // a measured but unarranged menu reports the box it asked for, which a query may read (§8.2)
        return Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, measured_size());
    }

    Rect Menu::card_bounds() const {
        // a menu inside a larger popup surface reports the natural card it paints (§18.2)
        return layout_bounds();
    }

    void Menu::set_popup_surface(bool surface) {
        // an unchanged mode changes no layout, because the same menu presents both ways (§18.2)
        if (m_popup_surface == surface)
            return;
        // the mode is recorded before the layout is dirtied, so the next pass reads the new surface (§18.2)
        m_popup_surface = surface;
        // the card extent follows the surface mode, so both passes run again (§8.2)
        invalidate_layout();
    }

    void Menu::set_on_dismiss(std::function<void()> handler) {
        // the hook is a surface decision, so it is replaced in place and runs at the next outside press (§5.1)
        m_on_dismiss = std::move(handler);
    }

    float Menu::content_height() const {
        // the visible rows and rules stack inside the padding, which is the content the viewport scrolls (§8.2)
        const float gap = spacing();
        // the content accumulates the stacked height of the visible children (§8.2)
        float height = 0.0f;
        // a gap joins two visible children, while the first one starts at the top (§8.2)
        bool first = true;
        for (const auto& child : children()) {
            // a hidden child and a submenu take no row space, because one is gone and one cascades (§18.2)
            if (!child->visible() || is_submenu(*child))
                continue;
            // a gap separates this child from the previous visible one (§8.2)
            if (!first)
                height += gap;
            // the measured height is what the arrange pass places, which the scroll range reads (§8.2)
            height += child->measured_size().height;
            // the first visible child is recorded, so the second one takes a gap (§8.2)
            first = false;
        }
        return height;
    }

    Rect Menu::content_viewport() const {
        // the arranged box is what the padding and the scroll bands cut into (§8.2)
        const Rect box = layout_bounds();
        // the inset is capped at the extent, so a wide padding still keeps rows inside (§8.2)
        const float inset = std::min(padding(), std::min(box.width, box.height) * 0.5f);
        // a scrolling menu reserves a band at each edge for its chevrons (§6.1)
        const float band = scroll_band();
        // the viewport is what the insets and the two bands leave (§8.2)
        return Rect::from_origin_size(Point{.x = box.x + inset, .y = box.y + inset + band}, Size{.width = std::max(0.0f, box.width - inset * 2.0f), .height = std::max(0.0f, box.height - inset * 2.0f - band * 2.0f)});
    }

    bool Menu::content_contains(Point logical_point) const {
        // a row is hit only inside the viewport the menu actually shows (§8.3)
        return contains(content_viewport(), logical_point);
    }

    bool Menu::submenu_covers(Point logical_point) const {
        // an open child card is painted above the rows, so it takes the point before them (§18.2)
        for (const auto& child : children())
            if (const auto* submenu = dynamic_cast<const Menu*>(child.get()); submenu != nullptr && submenu->visible() && submenu->hit_test(logical_point))
                return true;
        // no open child covers the point, so the rows may claim it (§18.2)
        return false;
    }

    Rect Menu::row_clip() const {
        // a menu whose rows fit clips to its card, so a row focus ring keeps its full surround (§8.3)
        const Rect card = card_bounds();
        if (!scrollable())
            return card.empty() ? content_viewport() : card;
        // a scrolling menu clips to the viewport, which is what hides the rows past its edges (§6.2)
        Rect clip = content_viewport();
        // a themed row paints its focus ring beside its bounds, so the clip leaves that reach horizontally (§8.3)
        if (theme() != nullptr) {
            const ControlMetrics& metrics = theme()->metrics();
            const float reach = metrics.focus_ring_offset + 1.0f + metrics.focus_ring_width;
            clip = Rect{.x = clip.x - reach, .y = clip.y, .width = clip.width + reach * 2.0f, .height = clip.height};
        }
        // the card is the outer bound, because nothing a menu row paints leaves its surface (§6.1)
        return card.empty() ? clip : clip.intersect(card);
    }

    float Menu::scroll_band() const {
        // a menu whose rows fit reserves no band, because there is nothing to scroll (§8.2)
        if (!scrollable())
            return 0.0f;
        // the chevron is the mark the theme named, with a breathing gap above the row (§6.1)
        const float arrow = theme() != nullptr ? std::max(0.0f, theme()->metrics().menu_scroll_arrow) : 6.0f;
        // the band holds the chevron and one pixel of air on each side (§6.1)
        return arrow + 2.0f;
    }

    Rect Menu::scroll_band_rect(bool top) const {
        // the band spans the inner width, which is the same frame the rows use (§8.2)
        const Rect box = layout_bounds();
        // the inset is capped at the extent, so a tiny card still has a place for the mark (§8.2)
        const float inset = std::min(padding(), std::min(box.width, box.height) * 0.5f);
        // the band sits at the top or bottom of the inner frame (§6.1)
        const float y = top ? box.y + inset : box.y + box.height - inset - scroll_band();
        // the band spans the inner width, which is where the rows sit (§8.2)
        return Rect::from_origin_size(Point{.x = box.x + inset, .y = y}, Size{.width = std::max(0.0f, box.width - inset * 2.0f), .height = scroll_band()});
    }

    bool Menu::scrollable() const {
        // the arranged box is what the rows have to fit inside (§8.2)
        const Rect box = layout_bounds();
        // the inset is capped at the extent, so a tiny card still has a non negative inside (§8.2)
        const float inset = std::min(padding(), std::min(box.width, box.height) * 0.5f);
        // the rows scroll only when they are taller than the space the card leaves (§8.2)
        return content_height() > std::max(0.0f, box.height - inset * 2.0f);
    }

    float Menu::maximum_scroll_offset() const {
        // the offset can move until the last row reaches the bottom of the viewport (§8.2)
        return std::max(0.0f, content_height() - content_viewport().height);
    }

    float Menu::scroll_offset() const {
        // the stored offset is what the arrange pass subtracts from the content top (§8.2)
        return m_offset;
    }

    bool Menu::scroll_by(float amount) {
        // a zero amount moves nothing, so the event stays with the owner (§8.3)
        if (amount == 0.0f)
            return false;
        // the target is the current offset moved by the amount, which scroll_to clamps (§8.3)
        return scroll_to(m_offset + amount);
    }

    bool Menu::scroll_to(float offset) {
        // the offset is clamped, because the content cannot leave its own range (§8.2)
        const float clamped = std::clamp(offset, 0.0f, maximum_scroll_offset());
        // an unchanged offset changes nothing, so the frame is not requested (§8.2)
        if (clamped == m_offset)
            return false;
        // scrolling closes the open cascade, because its rows no longer sit where the pointer left them (§18.2)
        close_all_submenus();
        // the offset is stored first, so the arrange walks a menu that already carries it (§8.2)
        m_offset = clamped;
        // the rows move without changing their measured extent, so only the arrange pass runs (§8.2)
        invalidate_arrange();
        return true;
    }

    void Menu::ensure_visible(const MenuItem& item) {
        // an unarranged menu has no viewport to bring a row into, so the next arrange settles it (§8.2)
        const Rect viewport = content_viewport();
        if (viewport.height <= 0.0f)
            return;
        // the rows are walked in content order, which is what names the row's logical top (§8.2)
        const float gap = spacing();
        float top = 0.0f;
        bool found = false;
        bool first = true;
        for (const auto& child : children()) {
            // a hidden child and a submenu take no row space, because one is gone and one cascades (§18.2)
            if (!child->visible() || is_submenu(*child))
                continue;
            // a gap separates this child from the previous visible one (§8.2)
            if (!first)
                top += gap;
            // the row the focus landed on is the one the viewport has to show (§8.3)
            if (child.get() == &item) {
                found = true;
                break;
            }
            // the next row starts below this one (§8.2)
            top += child->measured_size().height;
            // the first visible child is recorded, so the second one takes a gap (§8.2)
            first = false;
        }
        // a row that is not in this menu has no position to keep visible (§8.3)
        if (!found)
            return;
        // the row height is what the viewport must contain with the row (§8.3)
        const float height = item.measured_size().height;
        // a row above the viewport pulls the offset up to its top (§8.3)
        if (top < m_offset) {
            (void)scroll_to(top);
            return;
        }
        // a row below the viewport pushes the offset down to its bottom (§8.3)
        if (top + height > m_offset + viewport.height)
            (void)scroll_to(top + height - viewport.height);
    }

    void Menu::measure(const SizeConstraints& constraints, Size& out_size) {
        // the effective inset and gap are read once, because every row reads the same pair (§8.2)
        const float inset = padding();
        const float gap = spacing();
        // the rows see only the space the padding leaves, which keeps the menu from overflowing (§8.2)
        const Size available = m_popup_surface ? Size{.width = std::numeric_limits<float>::infinity(), .height = std::numeric_limits<float>::infinity()} : Size{.width = std::max(0.0f, constraints.maximum.width - inset * 2.0f), .height = std::max(0.0f, constraints.maximum.height - inset * 2.0f)};
        // the popup surface leaves the card its natural extent, because the surface reserves the cascade around it (§18.2)
        const SizeConstraints inner = SizeConstraints::at_most(available);
        // the leading column is shared by every row, so a check or icon in one row aligns the rest (§8.2)
        float gutter = 0.0f;
        for (const auto& child : children())
            if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->visible())
                gutter = std::max(gutter, item->needed_gutter());
        // the measured rows accumulate the widest one and the stacked height (§8.2)
        Size content{};
        // a gap joins two visible rows, while the first one starts at the top (§8.2)
        bool first = true;
        for (const auto& child : children()) {
            // a hidden row and a submenu take no row space, because one is gone and one cascades (§18.2)
            if (!child->visible() || is_submenu(*child))
                continue;
            // the row takes the shared gutter before it measures its own label (§8.2)
            if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr)
                item->m_gutter_width = gutter;
            // each row measures inside the inset space, because that is what the menu gives it (§8.2)
            Size child_size{};
            child->measure(inner, child_size);
            // the widest row decides the content width (§8.2)
            content.width = std::max(content.width, child_size.width);
            // a gap separates this row from the previous visible one (§8.2)
            if (!first)
                content.height += gap;
            // the row height joins the stack, which is the column contract (§8.2)
            content.height += child_size.height;
            // the first visible row is recorded, so the second one takes a gap (§8.2)
            first = false;
        }
        // the insets are added back, because the menu surrounds the rows it frames (§8.2)
        const float natural_height = content.height + inset * 2.0f;
        // the ceiling clamps the card, which is where the rows start scrolling instead of growing (§8.2)
        const float ceiling = maximum_height();
        const float height = ceiling > 0.0f ? std::min(natural_height, ceiling) : natural_height;
        // the offered constraints are final outside a popup surface, which the parent decides (§8.2)
        const Size natural{.width = content.width + inset * 2.0f, .height = height};
        m_measured_size = m_popup_surface ? natural : constraints.constrain(natural);
        // the preferred size follows the measured one, so a parent can query it (§8.2)
        m_preferred_size = m_measured_size;
        out_size = m_measured_size;
    }

    void Menu::arrange(const Rect& bounds) {
        // the assigned bounds replace the previous ones, which the popup surface owns (§18.2)
        m_bounds = bounds;
        // a popup surface keeps the card at the natural extent it measured, while a normal parent fills it (§18.2)
        m_card_bounds = m_popup_surface ? Rect::from_origin_size(Point{.x = bounds.x, .y = bounds.y}, Size{.width = std::min(measured_size().width, bounds.width), .height = std::min(measured_size().height, bounds.height)}) : bounds;
        // the effective inset and gap are read once, because every row reads the same pair (§8.2)
        const float inset = padding();
        const float gap = spacing();
        // the insets are capped at the extent, so a wide padding still keeps rows inside (§8.2)
        const float left = std::min(inset, m_card_bounds.width);
        const float right = std::min(inset, std::max(0.0f, m_card_bounds.width - left));
        // the viewport is what the padding and the scroll bands leave, which the offset is clamped into (§8.2)
        const Rect viewport = content_viewport();
        // the offset is clamped before the rows are placed, because a shorter card reduces the range (§8.2)
        m_offset = std::clamp(m_offset, 0.0f, maximum_scroll_offset());
        // the rows are placed from the viewport top, which the offset moves (§8.2)
        float y = viewport.y - m_offset;
        // the width is what both insets leave (§8.2)
        const float width = std::max(0.0f, m_card_bounds.width - left - right);
        // the first visible row takes the top edge, while a gap precedes every later one (§8.2)
        bool first = true;
        for (const auto& child : children()) {
            // a hidden row and a submenu are not placed in the row stack (§18.2)
            if (!child->visible() || is_submenu(*child))
                continue;
            // a gap separates this row from the previous visible one (§8.2)
            if (!first)
                y += gap;
            // the row keeps its measured height, because a menu never paints a row shorter than it measured (§8.2)
            const float height = child->measured_size().height;
            // the row takes the full inner width, because a menu row is a full-width target (§8.2)
            const Rect row = Rect::from_origin_size(Point{.x = m_card_bounds.x + left, .y = y}, Size{.width = width, .height = height});
            // a row scrolled fully out of the viewport takes no rect, so it neither paints nor hits (§8.3)
            if (row.y + row.height <= viewport.y || row.y >= viewport.y + viewport.height)
                arrange_if_changed(*child, Rect{});
            // a row that touches the viewport keeps its full rect, which the paint pass clips (§8.2)
            else
                arrange_if_changed(*child, row);
            // the next row starts below this one (§8.2)
            y += height;
            // the first visible row is recorded, so the next one takes a gap (§8.2)
            first = false;
        }
        // the visible submenus cascade beside their rows, which is the one layer the menu places outside its stack (§18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr && submenu->visible())
                place_submenu(*submenu);
        // the arranged extent is the preferred one, because the parent has now decided (§8.2)
        m_preferred_size = Size{.width = m_card_bounds.width, .height = m_card_bounds.height};
    }

    void Menu::place_submenu(Menu& submenu) {
        // the row names where the cascade starts, and a row that left, disabled or scrolled away closes the child (§18.2)
        MenuItem* const row = submenu.m_parent_row;
        if (row == nullptr || !row->visible() || row->disabled() || row->bounds().empty()) {
            submenu.close_all_submenus();
            submenu.clear_cascade_focus();
            submenu.set_visible(false);
            return;
        }
        // the child measures itself unbounded, because its card sizes to its own rows (§8.2)
        Size extent{};
        submenu.measure(SizeConstraints::unconstrained(), extent);
        // the popup root is the available area, because the cascade must stay inside the surface (§5.2, §18.2)
        const UiNode* top = &submenu;
        while (top->parent() != nullptr)
            top = top->parent();
        // a root without bounds leaves the parent card as the available area (§8.2)
        const Rect available = top->bounds().empty() ? layout_bounds() : top->bounds();
        // the child overlaps the parent card by its corner radius first, which is the native cascade (§18.2)
        const Rect card = card_bounds();
        const float overlap = std::min(corner_radius(), card.width);
        float x = card.x + card.width - overlap;
        float y = row->bounds().y;
        // a child that would leave the root flips to the left of the parent card (§18.2)
        if (x + extent.width > available.x + available.width)
            x = card.x - extent.width + overlap;
        // the child is clamped into the root, so an edge still shows the whole cascade (§18.2)
        x = std::clamp(x, available.x, std::max(available.x, available.x + available.width - extent.width));
        y = std::clamp(y, available.y, std::max(available.y, available.y + available.height - extent.height));
        // the child never measures wider or taller than the root, because it scrolls what does not fit (§8.2)
        const Size arranged{.width = std::min(extent.width, available.width), .height = std::min(extent.height, available.height)};
        // the child takes the placed rect, which is what draws it beside the row (§18.2)
        arrange_if_changed(submenu, Rect::from_origin_size(Point{.x = x, .y = y}, arranged));
    }

    SemanticNode Menu::semantic_node() const {
        // the role is a menu, because a reader announces the rows it presents (§10.1, §18.2)
        SemanticNode node{SemanticRole::Menu};
        // the author id travels with the node, because automation selects by it (AD-11)
        node.set_explicit_id(identity().explicit_id);
        // the id is the name, because a menu carries no caption of its own (§10.1, AD-11)
        node.set_name(identity().explicit_id);
        // the bounds travel with the node, because an adapter places the announcement at the menu (§10.1)
        node.set_bounds(card_bounds());
        // a container is not checkable (§10.1)
        node.set_check(CheckState::NotCheckable);
        return node;
    }

    bool Menu::accepts_focus() const {
        // a menu is a container, so the focus belongs to one of its rows (§8.3)
        return false;
    }

    Menu* Menu::active_menu() {
        // a visible submenu takes the key, because it is the deepest open level (§18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr && submenu->visible())
                return submenu->active_menu();
        // a menu with no open child is the level the key belongs to (§18.2)
        return this;
    }

    Menu* Menu::root_menu() {
        // the cascade climbs the menus, because the popup surface policy belongs to its top (§18.2)
        Menu* root = this;
        for (auto* parent = dynamic_cast<Menu*>(root->parent()); parent != nullptr; parent = dynamic_cast<Menu*>(root->parent()))
            root = parent;
        return root;
    }

    bool Menu::has_open_submenu() const {
        // any visible child menu is an open submenu, because only the cascade hides its children (§18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr && submenu->visible())
                return true;
        return false;
    }

    void Menu::close_all_submenus() {
        // every direct child is closed deepest first, because a nested popup references its parent (§18.2)
        bool closed = false;
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr && submenu->visible()) {
                submenu->close_all_submenus();
                submenu->clear_cascade_focus();
                submenu->set_visible(false);
                closed = true;
            }
        // the parent layout follows the removed cascade, because its cards no longer paint (§8.2)
        if (closed)
            invalidate_layout();
    }

    void Menu::clear_cascade_focus() {
        // the direct rows drop their rings, because the cascade is no longer active (§8.3)
        clear_focus(*this);
        // every open child drops its own rows, which is what leaves one focus in the tree (§8.3)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr)
                submenu->clear_cascade_focus();
    }

    void Menu::dispatch_event(Event& event) {
        // a press or wheel in the reserved room of a popup surface dismisses it (§5.1, §8.3)
        if (m_popup_surface && (event.kind == EventKind::PointerDown || event.kind == EventKind::Wheel) && !contains(card_bounds(), event.position) && !submenu_covers(event.position)) {
            // the surface closes itself, because the point belongs to no card in the cascade (§5.1)
            if (m_on_dismiss)
                m_on_dismiss();
            // the surface claimed the event, so no owner acts behind it (§8.3)
            event.handled = true;
            return;
        }
        // a key belongs to the deepest open level, which is the one the reader is on (§18.2)
        if (event.kind == EventKind::KeyDown) {
            if (Menu* active = active_menu(); active != this) {
                active->dispatch_event(event);
                return;
            }
        }
        // a wheel scrolls the menu while it moves the rows, which is what a viewport claims (§8.3)
        if (event.kind == EventKind::Wheel) {
            const float line = event.precision == ScrollPrecision::Point ? 1.0f : (theme() != nullptr ? std::max(1.0f, theme()->metrics().menu_item_height) : 22.0f);
            event.handled = scroll_by(-event.scroll * line);
            return;
        }
        // a press on a scroll chevron moves one row, which is the in-tree affordance (§6.1, §8.3)
        if (event.kind == EventKind::PointerDown && event.button == PointerButton::Left && scrollable()) {
            const float line = theme() != nullptr ? std::max(1.0f, theme()->metrics().menu_item_height) : 22.0f;
            const Rect top_band = scroll_band_rect(true);
            const Rect bottom_band = scroll_band_rect(false);
            if (contains(top_band, event.position) || contains(bottom_band, event.position)) {
                event.handled = scroll_by(contains(top_band, event.position) ? -line : line);
                return;
            }
        }
        // a release carries no traversal, because it names no key press (§8.3)
        if (event.kind != EventKind::KeyDown)
            return;
        // a typed character moves to the next matching row before the modifier guard, because shift types a capital (§8.3)
        const std::string typed = key_label(event.key);
        if (typed.size() == 1 && !event.modifiers.control && !event.modifiers.option && !event.modifiers.command) {
            focus_typed(typed.front(), event);
            return;
        }
        // the remaining keys are unmodified, because a modified key is an application shortcut (§18.5)
        if (!event.modifiers.none())
            return;
        // the down arrow moves to the next row, and the up arrow to the previous one (§8.3)
        if (event.key == Key::ArrowDown) {
            m_type_ahead.clear();
            focus_relative(1, event);
            return;
        }
        if (event.key == Key::ArrowUp) {
            m_type_ahead.clear();
            focus_relative(-1, event);
            return;
        }
        // home and end reach the edges of the row stack, which is the traversal a menu offers (§8.3)
        if (event.key == Key::Home) {
            m_type_ahead.clear();
            focus_edge(true, event);
            return;
        }
        if (event.key == Key::End) {
            m_type_ahead.clear();
            focus_edge(false, event);
            return;
        }
        // the page keys move the rows one viewport, which is the scrolling traversal a menu offers (§8.2, §8.3)
        if (event.key == Key::PageUp || event.key == Key::PageDown) {
            m_type_ahead.clear();
            const float page = content_viewport().height;
            event.handled = scroll_by(event.key == Key::PageDown ? page : -page);
            return;
        }
        // return and space activate the focused row, which is the same path a pointer takes (§8.3, §18.3)
        if (event.key == Key::Return || event.key == Key::Space) {
            m_type_ahead.clear();
            for (const auto& child : children()) {
                if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->focused()) {
                    item->dispatch_event(event);
                    // an open menu owns activation even when the row refuses, so the owner cannot act behind it (§8.3)
                    event.handled = true;
                    return;
                }
            }
            // a menu with no focused row runs its default row, which is the primary action of the menu (§8.3)
            if (MenuItem* fallback = default_item(); fallback != nullptr) {
                fallback->dispatch_event(event);
                // an open menu owns activation even when the default row refuses (§8.3)
                event.handled = true;
                return;
            }
            // an open menu owns the activation keys even when no row is focused (§8.3)
            event.handled = true;
            return;
        }
        // the right arrow opens the focused row's submenu, which is the horizontal traversal §18.2 adds (§8.3)
        if (event.key == Key::ArrowRight) {
            m_type_ahead.clear();
            for (const auto& child : children()) {
                if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->focused() && item->has_submenu()) {
                    open_submenu(*item, true);
                    event.handled = true;
                    return;
                }
            }
            // an open menu consumes the arrow even on a leaf, so the owner cannot move behind it (§8.3)
            event.handled = true;
            return;
        }
        // the left arrow returns from a submenu to the row that opened it, which is the other horizontal half (§18.2)
        if (event.key == Key::ArrowLeft) {
            m_type_ahead.clear();
            if (m_parent_row != nullptr)
                m_parent_row->close_submenu(true);
            // an open menu consumes the arrow at the root too, because the traversal belongs to the popup (§8.3)
            event.handled = true;
            return;
        }
        // escape closes the deepest open level, which is the dismissal chain the cascade needs (§18.2)
        if (event.key == Key::Escape) {
            m_type_ahead.clear();
            if (m_parent_row != nullptr) {
                root_menu()->m_escape_consumed = true;
                m_parent_row->close_submenu(true);
                event.handled = true;
                return;
            }
            // escape drops the row focus, which is the dismissal a menu offers without a submenu (§8.3)
            for (const auto& child : children()) {
                if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->focused()) {
                    item->set_focused(false);
                    event.handled = true;
                    return;
                }
            }
        }
    }

    bool Menu::dispatch_popup_key(Event& event) {
        // the root owns the surface policy, so the flags reset before every forwarded key (§5.1, §18.2)
        Menu* const root = root_menu();
        root->m_escape_consumed = false;
        root->m_key_kept_open = false;
        // a key that closes the only open submenu must keep the popup, which the before and after state tells (§18.2)
        const bool had_open = root->has_open_submenu();
        // the forwarded key uses the same traversal the focused tree uses, so a menu has one key path (§8.3)
        dispatch_event(event);
        // an escape that closed a submenu leaves the parent open, while one at the root dismisses (§5.1, §18.2)
        if (event.key == Key::Escape && had_open && !root->has_open_submenu())
            root->m_escape_consumed = true;
        return event.handled;
    }

    bool Menu::popup_escape_dismisses() const {
        // a root escape that only closed a submenu keeps the surface open for the next press (§18.2)
        return !m_escape_consumed;
    }

    bool Menu::popup_activation_dismisses() const {
        // an activation that only opened a submenu keeps the surface open, while a leaf action closes it (§18.2)
        return !m_key_kept_open;
    }

    void Menu::popup_did_close() {
        // the retained tree reopens with no cascade, which is the fresh state a popup expects (§5.1, §18.2)
        cancel_hover_timer();
        close_all_submenus();
        clear_cascade_focus();
        m_type_ahead.clear();
        m_offset = 0.0f;
        m_escape_consumed = false;
        m_key_kept_open = false;
        // the rows return to the top, so the arrange pass has to place them there (§8.2)
        invalidate_arrange();
        // the card and its cascade change, so the frame follows the reset (§6.1)
        invalidate();
    }

    void Menu::set_visible(bool visible) {
        // the base visibility walks the tree, which is what hides the card and its rows (§6.1)
        Widget::set_visible(visible);
        // a hidden menu cannot keep a cascade, a ring or a typed prefix, because none is on screen (§18.2, §8.3)
        if (!visible) {
            cancel_hover_timer();
            close_all_submenus();
            clear_cascade_focus();
            m_type_ahead.clear();
        }
    }

    void Menu::focus_relative(int direction, Event& event) {
        // the visible enabled rows are the only stops, because a disabled row is skipped (§18.2)
        const std::vector<MenuItem*> stops = focus_stops(*this);
        // a menu with no stop has nothing to move, so the key belongs to the application (§8.3)
        if (stops.empty())
            return;
        // moving inside the rows closes the open cascade, because the reader left its branch (§18.2)
        close_all_submenus();
        // the current row is found, because the arrow moves relative to what the reader is on (§8.3)
        const auto current = std::find_if(stops.begin(), stops.end(), [](const MenuItem* item) { return item->focused(); });
        // a menu with no focused row starts at the first or last stop, which is the traversal entry (§8.3)
        std::size_t next = direction > 0 ? 0 : stops.size() - 1;
        // a focused row moves one stop in the direction, wrapping at the ends (§8.3)
        if (current != stops.end()) {
            // the distance from the start names the current index, because the list is contiguous (§8.3)
            const std::size_t index = static_cast<std::size_t>(current - stops.begin());
            // the direction moves forward or backward with a wrap, which is what a menu does (§8.3)
            next = (index + (direction > 0 ? 1 : stops.size() - 1)) % stops.size();
        }
        // the previous row drops its ring even when it became disabled or hidden, which is the stale focus case (§8.3)
        clear_focus(*this);
        // the chosen row takes the focus, which is the one stop the reader is on (§8.3)
        stops.at(next)->set_focused(true);
        // the row is brought into the viewport, because a traversal key must show where it landed (§8.3)
        ensure_visible(*stops.at(next));
        // the key is consumed, so no ancestor also moves the focus (§8.3)
        event.handled = true;
    }

    void Menu::focus_edge(bool first, Event& event) {
        // the visible enabled rows are the only stops, because a disabled row is skipped (§18.2)
        const std::vector<MenuItem*> stops = focus_stops(*this);
        // a menu with no stop has nothing to move, so the key belongs to the application (§8.3)
        if (stops.empty())
            return;
        // moving inside the rows closes the open cascade, because the reader left its branch (§18.2)
        close_all_submenus();
        // every row drops its ring, which also clears a stale focus (§8.3)
        clear_focus(*this);
        // the first or last stop takes the focus, which is the edge the key names (§8.3)
        MenuItem* const edge = first ? stops.front() : stops.back();
        edge->set_focused(true);
        // the edge row is brought into the viewport, because the traversal must show where it landed (§8.3)
        ensure_visible(*edge);
        // the key is consumed, so no ancestor also moves the focus (§8.3)
        event.handled = true;
    }

    void Menu::focus_typed(char typed, Event& event) {
        // the visible enabled rows are the only stops, because a disabled row is skipped (§18.2)
        const std::vector<MenuItem*> stops = focus_stops(*this);
        // a menu with no stop has nothing to match, so the key belongs to the application (§8.3)
        if (stops.empty())
            return;
        // the focused row is where a fresh character starts, because a repeated key cycles the matches (§8.3)
        std::size_t focused = stops.size();
        for (std::size_t index = 0; index < stops.size(); index++)
            if (stops.at(index)->focused()) {
                focused = index;
                break;
            }
        // a label matches a prefix case insensitively, which is what a typed run names (§8.3)
        const auto matches = [](const MenuItem* item, const std::string& prefix) {
            const std::string& label = item->label();
            if (label.size() < prefix.size())
                return false;
            for (std::size_t index = 0; index < prefix.size(); index++) {
                const char left = static_cast<char>(std::toupper(static_cast<unsigned char>(label.at(index))));
                const char right = static_cast<char>(std::toupper(static_cast<unsigned char>(prefix.at(index))));
                if (left != right)
                    return false;
            }
            return true;
        };
        // a match is searched from a start stop, wrapping through the visible rows (§8.3)
        const auto find = [&stops, &matches](const std::string& prefix, std::size_t start) -> MenuItem* {
            for (std::size_t offset = 0; offset < stops.size(); offset++) {
                MenuItem* candidate = stops.at((start + offset) % stops.size());
                if (matches(candidate, prefix))
                    return candidate;
            }
            return nullptr;
        };
        // a longer run extends the prefix, which searches every row because the current match may grow (§8.3)
        const std::string candidate = m_type_ahead + typed;
        MenuItem* match = candidate.size() > 1 ? find(candidate, 0) : nullptr;
        // a matched longer run keeps the prefix, which the next character extends (§8.3)
        if (match != nullptr) {
            m_type_ahead = candidate;
        }
        // a fresh or unmatched character starts a new search after the focused row, which cycles repeats (§8.3)
        else {
            match = find(std::string(1, typed), focused < stops.size() ? focused + 1 : 0);
            // a character that matches nothing clears the run, so the next key starts fresh (§8.3)
            if (match == nullptr) {
                m_type_ahead.clear();
                return;
            }
            m_type_ahead = std::string(1, typed);
        }
        // moving inside the rows closes the open cascade, because the reader left its branch (§18.2)
        close_all_submenus();
        // every row drops its ring before the match takes it, which leaves one focused row (§8.3)
        clear_focus(*this);
        match->set_focused(true);
        // the matched row is brought into the viewport, because the typed run must show its target (§8.3)
        ensure_visible(*match);
        // the key is consumed, so no ancestor also moves the focus (§8.3)
        event.handled = true;
    }

    void Menu::notify_activating() {
        // the top of the cascade owns the popup surface, so its hook is the one that closes it (§18.3)
        Menu* const root = root_menu();
        // the hook is copied, because it may clear itself or replace the slot while it runs (§18.3)
        std::function<void()> hook = root->m_on_activating;
        // a hook that closes the popup runs before the action, which is the lifecycle a menu expects (§18.3)
        if (hook)
            hook();
    }

    void Menu::prepare_activation(MenuItem& item) {
        // a check row flips its own state, which is what a toggle menu item means (§8.4)
        if (item.check_style() == MenuItemCheckStyle::Check) {
            item.set_checked(!item.checked());
            return;
        }
        // a radio row selects itself and clears its group, which is what one choice means (§8.4)
        if (item.check_style() == MenuItemCheckStyle::Radio) {
            const std::string& group = item.radio_group();
            if (!group.empty()) {
                for (const auto& child : children())
                    if (auto* sibling = dynamic_cast<MenuItem*>(child.get()); sibling != nullptr && sibling != &item && sibling->check_style() == MenuItemCheckStyle::Radio && sibling->radio_group() == group)
                        sibling->set_checked(false);
            }
            item.set_checked(true);
        }
    }

    void Menu::open_submenu(MenuItem& row, bool focus_first) {
        // a leaf row has no child, so the request is ignored (§18.2)
        Menu* const child = row.submenu();
        if (child == nullptr)
            return;
        // an already open child keeps its rows, while a keyboard open still lands on its first row (§18.2)
        if (child->visible()) {
            if (focus_first) {
                m_type_ahead.clear();
                child->m_type_ahead.clear();
                clear_focus(*this);
                Event home{.kind = EventKind::KeyDown, .key = Key::Home};
                child->focus_edge(true, home);
            }
            return;
        }
        // a pending hover timer is spent by the explicit open, because it would open the same child (§18.2)
        cancel_hover_timer();
        // a typed prefix belonged to the parent rows, so the new branch starts a fresh run (§8.3)
        m_type_ahead.clear();
        // every other branch closes, because a menu shows one cascade at a time (§18.2)
        for (const auto& sibling : children())
            if (auto* other = dynamic_cast<Menu*>(sibling.get()); other != nullptr && other != child && other->visible()) {
                other->close_all_submenus();
                other->clear_cascade_focus();
                other->set_visible(false);
            }
        // the parent rows drop their rings, because the focus moves into the branch when it is asked to (§8.3)
        clear_focus(*this);
        // the child starts at the top with no stale ring or prefix, which is a fresh branch (§8.2, §8.3)
        child->m_offset = 0.0f;
        child->m_type_ahead.clear();
        child->clear_cascade_focus();
        // the reset offset places the rows from the top, which the child arrange pass settles (§8.2)
        child->invalidate_arrange();
        // the child becomes visible, which is the expanded state the reader announces (§10.1, §18.2)
        child->set_visible(true);
        // the root popup sees an activation that only opened a branch, so Return keeps the surface (§18.2)
        root_menu()->m_key_kept_open = true;
        // the parent places the child beside the row, which the next arrange repeats (§8.2)
        if (!bounds().empty())
            place_submenu(*child);
        // a keyboard open lands on the first row, while a hover open leaves the pointer to choose (§18.2)
        if (focus_first) {
            Event home{.kind = EventKind::KeyDown, .key = Key::Home};
            child->focus_edge(true, home);
        }
        // both cards change, so the layout and the frame follow the opened branch (§6.1, §8.2)
        invalidate_layout();
        // the hover state of the parent row is unchanged, while the child has its own first frame (§6.1)
        invalidate();
    }

    void Menu::close_submenu(MenuItem& row, bool return_focus) {
        // a leaf row has no child, so the request is ignored (§18.2)
        Menu* const child = row.submenu();
        if (child == nullptr || !child->visible())
            return;
        // the nested branch closes before its parent, which is the deepest-first dismissal chain (§18.2)
        m_type_ahead.clear();
        child->close_all_submenus();
        child->clear_cascade_focus();
        child->set_visible(false);
        // the row takes the focus back when the reader asked to return, which is what Left and Escape mean (§8.3)
        if (return_focus) {
            clear_focus(*this);
            row.set_focused(true);
            ensure_visible(row);
        }
        // the removed card changes the parent extent and frame, because the cascade no longer paints (§6.1, §8.2)
        invalidate_layout();
        invalidate();
    }

    void Menu::hover_item(MenuItem& item) {
        // a row without a child closes the open branch, because the pointer chose a leaf (§18.2)
        if (!item.has_submenu()) {
            cancel_hover_timer();
            close_all_submenus();
            return;
        }
        // an already open branch needs no timer, because the pointer is on the row that owns it (§18.2)
        if (item.expanded()) {
            cancel_hover_timer();
            return;
        }
        // a pending open of another row is replaced, because the pointer names one branch (§18.2)
        cancel_hover_timer();
        // a zero delay or a detached tree opens at once, because there is no deadline to wait for (§18.2)
        const float seconds = std::chrono::duration<float>(m_hover_delay).count();
        AnimationEngine* const engine = animation_engine();
        if (seconds <= 0.0f || engine == nullptr) {
            open_submenu(item, false);
            return;
        }
        // the candidate is recorded, because the timer opens only the row the pointer still rests on (§18.2)
        m_hover_candidate = &item;
        m_hover_engine = engine;
        // the timer ticks once after the delay, which is the hover rule the menu presents (§18.2)
        m_hover_timer = engine->schedule_periodic(
            [this]() {
                // the timer is spent by the tick it runs, because a hover open happens once (§18.2)
                m_hover_timer = 0;
                MenuItem* const candidate = m_hover_candidate;
                m_hover_candidate = nullptr;
                m_hover_engine = nullptr;
                // a row that left the menu is not a candidate any more, which the pointer compare proves (§8.3)
                bool present = false;
                for (const auto& child : children())
                    if (child.get() == candidate)
                        present = true;
                // a missing, hidden or unhovered row opens nothing, because the pointer named no live branch (§18.2)
                if (candidate == nullptr || !present || !candidate->visible() || !candidate->hovered() || !visible_in_tree())
                    return false;
                // the waiting row opens its child, while the pointer stays on the row (§18.2)
                open_submenu(*candidate, false);
                return false;
            },
            m_hover_delay);
    }

    void Menu::unhover_item(MenuItem& item) {
        // a row that loses the pointer cancels its pending open, while an open branch stays reachable (§18.2)
        if (m_hover_candidate == &item)
            cancel_hover_timer();
    }

    void Menu::cancel_hover_timer() {
        // the engine that issued the handle is the one that has to retire it (§7.3)
        if (m_hover_engine != nullptr && m_hover_timer != 0)
            (void)m_hover_engine->cancel(m_hover_timer);
        // the timer and its candidate are gone, so the next hover starts fresh (§18.2)
        m_hover_timer = 0;
        m_hover_engine = nullptr;
        m_hover_candidate = nullptr;
    }

    MenuItem* Menu::default_item() const {
        // the first visible enabled default row is the menu's primary action (§8.3)
        for (const auto& child : children())
            if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->visible() && !item->disabled() && item->is_default())
                return item;
        // a menu without a default row has no fallback action (§8.3)
        return nullptr;
    }

    void Menu::paint_children(RenderContext& context) {
        // a hidden menu records no rows and no cascade (§6.1)
        if (!visible())
            return;
        // the damage filter is in scene coordinates, which the rows are culled against (§6.1)
        const bool culling = context.has_damage_filter();
        const Rect damage = culling ? context.damage_filter() : Rect{};
        // the rows are clipped to the viewport plus the focus reach, so the ring stays visible at an edge (§6.2, §8.3)
        const Rect clip = row_clip();
        context.save();
        context.clip_rect(clip);
        for (const auto& child : children()) {
            // a hidden row and a submenu are not part of the scrolling stack (§18.2)
            if (!child->visible() || is_submenu(*child))
                continue;
            // a row that cannot reach the damage paints nothing this frame (§6.1)
            if (culling && context.transform().map(child->visual_bounds()).intersect(damage).empty())
                continue;
            // the row is recorded inside the viewport clip (§6.2)
            child->render(context);
        }
        context.restore();
        // the chevrons sit over the card edge, which is where the scrolling affordance belongs (§6.1)
        paint_scroll_arrows(context);
        // the open submenus paint after the rows, because they are the top layer of the cascade (§18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<Menu*>(child.get()); submenu != nullptr && submenu->visible())
                submenu->render(context);
        // an overlay paints above even the cascade, which is what the ordinary child walk would have done (§8.3)
        for (const auto& overlay : overlays()) {
            // a hidden overlay paints nothing, because its own state is the dismissal (§8.3)
            if (!overlay->visible())
                continue;
            // an overlay that cannot reach the damage paints nothing this frame (§6.1)
            if (culling && context.transform().map(overlay->visual_bounds()).intersect(damage).empty())
                continue;
            // the overlay is recorded above the rows and the cascade (§8.3)
            overlay->render(context);
        }
    }

    void Menu::paint_scroll_arrows(RenderContext& context) const {
        // a menu whose rows fit shows no affordance, because there is nothing to scroll (§8.2)
        if (!scrollable())
            return;
        // the mark takes the label role at reduced alpha, which is the secondary text rule (§6.1)
        Color color = Color::rgba(0.92f, 0.94f, 0.96f, 0.62f);
        if (theme() != nullptr)
            color = resolve(theme()->palette().label_foreground, color);
        // the chevron is the size the theme named, with a small floor so it stays visible (§6.1)
        const float extent = std::max(2.0f, theme() != nullptr ? theme()->metrics().menu_scroll_arrow : 6.0f);
        // the top mark points toward the hidden rows, while the bottom mark points the other way (§6.1)
        if (m_offset > 0.0f) {
            const Rect band = scroll_band_rect(true);
            const Point points[] = {Point{.x = band.x + band.width * 0.5f - extent, .y = band.y + band.height * 0.5f + extent * 0.5f}, Point{.x = band.x + band.width * 0.5f, .y = band.y + band.height * 0.5f - extent * 0.5f}, Point{.x = band.x + band.width * 0.5f + extent, .y = band.y + band.height * 0.5f + extent * 0.5f}};
            context.draw_polyline(points, StrokeStyle{.color = color, .width = 1.5f});
        }
        // the bottom mark appears while rows remain below the viewport (§6.1)
        if (m_offset < maximum_scroll_offset()) {
            const Rect band = scroll_band_rect(false);
            const Point points[] = {Point{.x = band.x + band.width * 0.5f - extent, .y = band.y + band.height * 0.5f - extent * 0.5f}, Point{.x = band.x + band.width * 0.5f, .y = band.y + band.height * 0.5f + extent * 0.5f}, Point{.x = band.x + band.width * 0.5f + extent, .y = band.y + band.height * 0.5f - extent * 0.5f}};
            context.draw_polyline(points, StrokeStyle{.color = color, .width = 1.5f});
        }
    }

    bool Menu::hit_test(Point logical_point) const {
        // a hidden menu and every ancestor below it are out of reach (§8.3)
        if (!visible_in_tree())
            return false;
        // an overlay is the topmost layer, so it takes the point before the rows and the cascade (§8.3)
        for (auto position = overlays().size(); position > 0; position--)
            if (const auto& overlay = overlays()[position - 1]; overlay->visible() && overlay->hit_test(logical_point))
                return true;
        // an open submenu is the topmost card, so it takes the point before its parent (§18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<const Menu*>(child.get()); submenu != nullptr && submenu->visible() && submenu->hit_test(logical_point))
                return true;
        // a point outside the card belongs to nothing else in this menu (§8.3)
        const Rect box = card_bounds();
        if (box.empty() || logical_point.x < box.x || logical_point.x >= box.x + box.width || logical_point.y < box.y || logical_point.y >= box.y + box.height) {
            // a popup surface claims its reserved room so a press there dismisses the surface (§5.1)
            return m_popup_surface && contains(bounds(), logical_point);
        }
        // a scrolling card claims its chevron bands, which the rows leave empty (§6.1)
        if (scrollable() && (contains(scroll_band_rect(true), logical_point) || contains(scroll_band_rect(false), logical_point)))
            return true;
        // a row scrolled out of the viewport is not a hit, because it does not paint there (§8.3)
        const Rect viewport = content_viewport();
        if (!contains(viewport, logical_point))
            return true;
        // the rows are tested topmost-first, which is the order the stack places them (§8.3)
        for (auto position = children().size(); position > 0; position--) {
            const auto& child = children()[position - 1];
            if (!child->visible() || is_submenu(*child))
                continue;
            if (child->hit_test(logical_point))
                return true;
        }
        // the card itself is a hit, which is what lets a press on its padding dismiss nothing (§8.3)
        return true;
    }

    Rect Menu::visual_bounds() const {
        // a hidden menu draws nothing, which the contract every node shares (§6.1)
        if (!visible())
            return Rect{};
        // the card is the base area, which a scrolling menu keeps whole rather than growing with its rows (§6.1)
        const Rect card = card_bounds();
        Rect visual = card;
        // a border strokes outside the plate by half its width, so the damage includes that fringe (§6.1)
        if (!card.empty() && border_width() > 0.0f)
            visual = visual.unioned(card.inflated(border_width()));
        // the cast is read once, because the reach and the offset both shape the damage (§6.2)
        const Shadow cast = painted_shadow();
        if (cast.casts() && !card.empty()) {
            // the cast's rectangle moves with the offset, which the blur fringe then grows (§6.1)
            const float reach = cast.blur_reach();
            // the damage includes the cast, because the next frame must repaint it (§6.1)
            visual = visual.unioned(Rect{.x = card.x + cast.offset.x - reach, .y = card.y + cast.offset.y - reach, .width = card.width + reach * 2.0f, .height = card.height + reach * 2.0f});
        }
        // the open submenus paint outside the parent card, so their cards join the damage (§6.1, §18.2)
        for (const auto& child : children())
            if (auto* submenu = dynamic_cast<const Menu*>(child.get()); submenu != nullptr && submenu->visible())
                visual = visual.unioned(submenu->visual_bounds());
        // an overlay paints above the cascade, so its area joins the damage too (§6.1, §8.3)
        for (const auto& overlay : overlays())
            if (overlay->visible())
                visual = visual.unioned(overlay->visual_bounds());
        // the subtree's visible area is what a change in the cascade can touch (§6.1)
        return visual;
    }

    void Menu::set_padding(float padding) {
        // the inset is clamped at zero, because a negative one would pull rows outside the menu (§8.2)
        const float clamped = std::max(0.0f, padding);
        // the effective inset is read first, because an unchanged write remeasures nothing (§8.2)
        const float previous = this->padding();
        // the write is stored, because an explicit value outranks the theme (§8.2)
        m_padding = clamped;
        // the write is recorded, because an authored inset outranks the theme (§8.2)
        m_padding_set = true;
        // a changed inset alters the space the rows receive, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float Menu::padding() const {
        // an authored inset wins, because the author wrote it for this menu (§8.2)
        if (m_padding_set)
            return m_padding;
        // a themed menu takes the menu inset the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_padding);
        // the unthemed fallback keeps the inset the menu always had (§8.2)
        return 4.0f;
    }

    void Menu::set_spacing(float spacing) {
        // the gap is clamped at zero, because a negative one would overlap rows (§8.2)
        const float clamped = std::max(0.0f, spacing);
        // the effective gap is read first, because an unchanged write remeasures nothing (§8.2)
        const float previous = this->spacing();
        // the write is stored, because an explicit value outranks the theme (§8.2)
        m_spacing = clamped;
        // the write is recorded, because an authored gap outranks the theme (§8.2)
        m_spacing_set = true;
        // a changed gap alters the stacked extent, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float Menu::spacing() const {
        // an authored gap wins, because the author wrote it for this menu (§8.2)
        if (m_spacing_set)
            return m_spacing;
        // a themed menu takes the menu gap the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_gap);
        // the unthemed fallback keeps the gap the menu always had (§8.2)
        return 2.0f;
    }

    void Menu::set_background(Color background) {
        // the write repaints only when it can change the paint, which a no-op write cannot (§6.1)
        const bool changed = authored_write_changes(m_background_set, m_background == background);
        // the face is stored first, so the invalidation walks a menu that already paints it (§6.1)
        m_background = background;
        // the write is recorded, because an explicit face outranks the theme role (§8.4)
        m_background_set = true;
        // a face change is visual only, so the layout passes are left alone (§6.1)
        if (changed)
            invalidate();
    }

    Color Menu::background() const {
        // a themed menu resolves the panel face until the author writes a face (§6.1)
        if (theme() != nullptr)
            return resolve_authored(theme()->palette().panel_background, m_background, m_background_set);
        // an unthemed menu keeps its own face, which is the surface it always had (§6.1)
        return m_background;
    }

    void Menu::set_corner_radius(float radius) {
        // an unchanged authored radius redraws nothing, because the face looks the same (§6.2)
        if (m_radius_set && m_radius == radius)
            return;
        // the radius is stored as written, because a negative one asks for the hard edge (§6.2)
        m_radius = radius;
        // the write is recorded, because an authored radius outranks the theme card (§6.2)
        m_radius_set = true;
        // a radius change is visual only, so the layout passes are left alone (§6.2)
        invalidate();
    }

    float Menu::corner_radius() const {
        // an authored radius wins, because the author wrote it for this menu (§6.2)
        if (m_radius_set)
            return std::max(0.0f, m_radius);
        // a themed menu takes the card radius the design system names (§6.2)
        if (theme() != nullptr)
            return theme()->metrics().panel_radius;
        // the unthemed fallback keeps the menu visibly rounded, which is the face it always had (§6.2)
        return 6.0f;
    }

    float Menu::border_width() const {
        // an authored stroke wins, because the author wrote it for this menu (§8.4)
        if (border_width_authored())
            return UiNode::border_width();
        // a themed menu takes the card hairline the design system names (§8.4)
        if (theme() != nullptr)
            return theme()->metrics().panel_border_width;
        // the unthemed fallback strokes nothing, which is the hard edge an unthemed menu drew (§8.4)
        return 0.0f;
    }

    Color Menu::border_color() const {
        // an authored colour wins, because the author wrote it for this menu (§8.4)
        if (border_color_authored())
            return UiNode::border_color();
        // a themed menu resolves the panel line by state, which is the card boundary (§8.4)
        if (theme() != nullptr)
            return resolve(theme()->palette().panel_border, UiNode::border_color());
        // the unthemed fallback keeps the colour the node stored (§8.4)
        return UiNode::border_color();
    }

    void Menu::set_shadow(Shadow shadow) {
        // an unchanged authored cast redraws nothing, because the menu looks the same (§6.2)
        if (m_shadow_set && m_shadow == shadow)
            return;
        // the cast is read before it changes, because a narrower one has to erase its old fringe (§6.1)
        const Rect old_visual = visual_bounds();
        // the cast is stored first, so the invalidation walks a menu that already carries it (§6.2)
        m_shadow = shadow;
        // the write is recorded, because an explicit cast outranks the theme role (§6.2)
        m_shadow_set = true;
        // both extents are damaged, because the menu previously painted the wider cast (§6.1)
        invalidate(old_visual.unioned(visual_bounds()));
    }

    Shadow Menu::shadow() const {
        // an authored cast wins, because the author named it for this menu (§6.2)
        if (m_shadow_set)
            return m_shadow;
        // the generic authored cast is the same write, which `.ui` emits through set_drop_shadow (§6.2)
        if (drop_shadow_authored())
            return drop_shadow();
        // a themed menu takes the panel cast the design system names (§6.2)
        if (theme() != nullptr)
            return theme()->metrics().panel_shadow;
        // an unthemed menu casts nothing, because no design system named a cast (§6.2)
        return Shadow{};
    }

    Shadow Menu::submenu_shadow() {
        // a submenu is a floating card over its parent, so it casts even when the window server shadows the popup (§6.2)
        return Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.28f), Point{.x = 0.0f, .y = 2.0f}, 4.0f};
    }

    Shadow Menu::painted_shadow() const {
        // a submenu always casts onto the parent card, which is what separates it from the menu it belongs to (§6.2)
        if (m_parent_row != nullptr) {
            // an authored or themed submenu cast outranks the fallback elevation cast (§6.2)
            const Shadow cast = shadow();
            return cast.casts() ? cast : submenu_shadow();
        }
        // the popup window server supplies the main card shadow, so the card paints none of its own (§5.2)
        return shadow_suppressed() ? Shadow{} : shadow();
    }

    void Menu::paint_background(RenderContext& context) {
        // a menu with no area draws nothing, which keeps an unarranged menu invisible (§6.2)
        const Rect card = card_bounds();
        if (!visible() || card.empty())
            return;
        // the cast falls behind the card, which is what lifts the popup off the surface (§6.2)
        const Shadow cast = painted_shadow();
        if (cast.casts())
            context.draw_shadow(card, corner_radius(), cast);
        // the face and the hairline are the panel tokens, which is what a floating card reads through (§6.1, §8.4)
        const Paint paint{.fill = background(), .stroke = border_color(), .stroke_width = border_width()};
        // a paint that neither fills nor strokes draws nothing, because there is nothing on it (§6.2)
        if (!paint.fills() && !paint.strokes())
            return;
        // a radius means a rounded card, which is the shape a menu draws (§6.2)
        if (corner_radius() > 0.0f)
            context.draw_rounded_rect(card, corner_radius(), paint);
        // without a radius the face is a hard rectangle, which is what an unthemed menu drew (§6.2)
        else
            context.draw_rect(card, paint);
    }

    float Menu::shadow_reach() const {
        // a suppressed cast paints nothing, so the popup reserves no margin for it (§5.2)
        if (shadow_suppressed())
            return 0.0f;
        // the reach is the cast's own, which is what the popup margin has to cover (§5.2)
        return shadow().reach();
    }

    void Menu::set_on_activating(std::function<void()> handler) {
        // the hook is a surface decision, so it is replaced in place and runs at the next activation (§18.3)
        m_on_activating = std::move(handler);
    }

    void Menu::set_maximum_height(float height) {
        // the ceiling is clamped at zero, because a negative one would mean unbounded without saying so (§8.2)
        const float clamped = std::max(0.0f, height);
        // the effective ceiling is read first, because an unchanged write relayouts nothing (§8.2)
        const float previous = maximum_height();
        // the write is stored, because an authored ceiling outranks the theme (§8.2)
        m_maximum_height = clamped;
        // the write is recorded, because an authored ceiling outranks the theme (§8.2)
        m_maximum_height_set = true;
        // a changed ceiling changes the card extent, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float Menu::maximum_height() const {
        // an authored ceiling wins, because the author wrote it for this menu (§8.2)
        if (m_maximum_height_set)
            return m_maximum_height;
        // a themed menu takes the ceiling the design system names, where zero is unbounded (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_maximum_height);
        // an unthemed menu is unbounded, because no design system named a ceiling (§8.2)
        return 0.0f;
    }

    void Menu::set_submenu_hover_delay(std::chrono::milliseconds delay) {
        // the delay is clamped at zero, because a negative wait would mean an overdue timer (§18.2)
        const std::chrono::milliseconds clamped = std::max(delay, std::chrono::milliseconds::zero());
        // an unchanged delay keeps the pending timer, because it already carries the same deadline (§18.2)
        if (m_hover_delay == clamped)
            return;
        // a changed delay cancels the pending open, because its deadline no longer applies (§18.2)
        cancel_hover_timer();
        // the delay is stored, because the next hover schedules against it (§18.2)
        m_hover_delay = clamped;
    }

    std::chrono::milliseconds Menu::submenu_hover_delay() const {
        // the delay is what the next hover waits, which a test asserts on (§18.2)
        return m_hover_delay;
    }
} // namespace albor
