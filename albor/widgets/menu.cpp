#include "albor/widgets/menu.h"

#include <algorithm>
#include <cctype>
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
        // the rule is a horizontal line at the middle of the row, which is what separates groups (§6.1)
        context.draw_rect(Rect::from_origin_size(Point{.x = bounds().x + inset(), .y = bounds().y + (bounds().height - width()) * 0.5f}, Size{.width = line_width, .height = width()}), Paint{.fill = Color::rgba(0.55f, 0.58f, 0.64f, 0.45f)});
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

    MenuItem& Menu::add_item(Command& command, const ShortcutTable* shortcuts, Shortcut shortcut) {
        // the row is built over the engines the menu already carries, so the caller does not repeat them (§9.1)
        auto item = std::make_unique<MenuItem>(engine(), m_text_engine);
        // the command is bound before adoption, so the first publication reaches the row at once (§18.1)
        item->set_command(&command);
        // the accelerator is spelled by the table when one is installed, which is the shared display rule (§18.5)
        if (shortcuts != nullptr)
            item->set_shortcut(*shortcuts, shortcut);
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

    void Menu::measure(const SizeConstraints& constraints, Size& out_size) {
        // the effective inset and gap are read once, because every row reads the same pair (§8.2)
        const float inset = padding();
        const float gap = spacing();
        // the rows see only the space the padding leaves, which keeps the menu from overflowing (§8.2)
        const SizeConstraints inner = SizeConstraints::at_most(Size{.width = std::max(0.0f, constraints.maximum.width - inset * 2.0f), .height = std::max(0.0f, constraints.maximum.height - inset * 2.0f)});
        // the content accumulates the widest visible row and the stacked height (§8.2)
        Size content{};
        // a gap joins two visible rows, while the first one starts at the top (§8.2)
        bool first = true;
        for (const auto& child : children()) {
            // a hidden row takes no space, because the menu does not show it (§18.2)
            if (!child->visible())
                continue;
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
        const Size total{.width = content.width + inset * 2.0f, .height = content.height + inset * 2.0f};
        // the offered constraints are final, because the parent has the last word (§8.2)
        m_measured_size = constraints.constrain(total);
        // the preferred size follows the measured one, so a parent can query it (§8.2)
        m_preferred_size = m_measured_size;
        out_size = m_measured_size;
    }

    void Menu::arrange(const Rect& bounds) {
        // the assigned bounds replace the previous ones, which the rows sit inside (§8.2)
        m_bounds = bounds;
        // the effective inset and gap are read once, because every row reads the same pair (§8.2)
        const float inset = padding();
        const float gap = spacing();
        // the insets are capped at the extent, so a wide padding still keeps rows inside (§8.2)
        const float left = std::min(inset, bounds.width);
        const float top = std::min(inset, bounds.height);
        const float right = std::min(inset, std::max(0.0f, bounds.width - left));
        // the rows are placed top to bottom inside the inset frame (§8.2)
        float y = bounds.y + top;
        // the width is what both insets leave (§8.2)
        const float width = std::max(0.0f, bounds.width - left - right);
        // the first visible row takes the top edge, while a gap precedes every later one (§8.2)
        bool first = true;
        for (const auto& child : children()) {
            // a hidden row is not placed, because the menu draws nothing for it (§18.2)
            if (!child->visible())
                continue;
            // a gap separates this row from the previous visible one (§8.2)
            if (!first)
                y += gap;
            // the row keeps its measured height, because a menu never paints a row shorter than it measured (§8.2)
            const float height = child->measured_size().height;
            // the row takes the full inner width, because a menu row is a full-width target (§8.2)
            arrange_if_changed(*child, Rect::from_origin_size(Point{.x = bounds.x + left, .y = y}, Size{.width = width, .height = height}));
            // the next row starts below this one (§8.2)
            y += height;
            // the first visible row is recorded, so the next one takes a gap (§8.2)
            first = false;
        }
        // the arranged extent is the preferred one, because the parent has now decided (§8.2)
        m_preferred_size = Size{.width = bounds.width, .height = bounds.height};
    }

    SemanticNode Menu::semantic_node() const {
        // the role is a menu, because a reader announces the rows it presents (§10.1, §18.2)
        SemanticNode node{SemanticRole::Menu};
        // the author id travels with the node, because automation selects by it (AD-11)
        node.set_explicit_id(identity().explicit_id);
        // the id is the name, because a menu carries no caption of its own (§10.1, AD-11)
        node.set_name(identity().explicit_id);
        // the bounds travel with the node, because an adapter places the announcement at the menu (§10.1)
        node.set_bounds(bounds());
        // a container is not checkable (§10.1)
        node.set_check(CheckState::NotCheckable);
        return node;
    }

    bool Menu::accepts_focus() const {
        // a menu is a container, so the focus belongs to one of its rows (§8.3)
        return false;
    }

    void Menu::dispatch_event(Event& event) {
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
        // return and space activate the focused row, which is the same path a pointer takes (§8.3, §18.3)
        if (event.key == Key::Return || event.key == Key::Space) {
            m_type_ahead.clear();
            for (const auto& child : children()) {
                if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->focused()) {
                    item->dispatch_event(event);
                    break;
                }
            }
            // an open menu owns activation even when the row refuses, so the owner cannot act behind it (§8.3)
            event.handled = true;
            return;
        }
        // the horizontal arrows belong to the submenu slice, which owns their traversal (§18.2)
        if (event.key != Key::Escape)
            return;
        // escape drops the row focus, which is the dismissal a menu offers without a popup surface (§8.3)
        m_type_ahead.clear();
        // the focused row is cleared, because escape ends the traversal (§8.3)
        for (const auto& child : children()) {
            if (auto* item = dynamic_cast<MenuItem*>(child.get()); item != nullptr && item->focused()) {
                // the ring goes away with the focus, which repaints the row (§8.3)
                item->set_focused(false);
                // the key is consumed, so no ancestor also dismisses (§8.3)
                event.handled = true;
                return;
            }
        }
    }

    bool Menu::dispatch_popup_key(Event& event) {
        // the forwarded key uses the same traversal the focused tree uses, so a menu has one key path (§8.3)
        dispatch_event(event);
        return event.handled;
    }

    void Menu::focus_relative(int direction, Event& event) {
        // the visible enabled rows are the only stops, because a disabled row is skipped (§18.2)
        const std::vector<MenuItem*> stops = focus_stops(*this);
        // a menu with no stop has nothing to move, so the key belongs to the application (§8.3)
        if (stops.empty())
            return;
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
        // the key is consumed, so no ancestor also moves the focus (§8.3)
        event.handled = true;
    }

    void Menu::focus_edge(bool first, Event& event) {
        // the visible enabled rows are the only stops, because a disabled row is skipped (§18.2)
        const std::vector<MenuItem*> stops = focus_stops(*this);
        // a menu with no stop has nothing to move, so the key belongs to the application (§8.3)
        if (stops.empty())
            return;
        // every row drops its ring, which also clears a stale focus (§8.3)
        clear_focus(*this);
        // the first or last stop takes the focus, which is the edge the key names (§8.3)
        (first ? stops.front() : stops.back())->set_focused(true);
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
        // every row drops its ring before the match takes it, which leaves one focused row (§8.3)
        clear_focus(*this);
        match->set_focused(true);
        // the key is consumed, so no ancestor also moves the focus (§8.3)
        event.handled = true;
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

    void Menu::paint_background(RenderContext& context) {
        // a menu with no area draws nothing, which keeps an unarranged menu invisible (§6.2)
        if (!visible() || bounds().empty())
            return;
        // the cast falls behind the card, which is what lifts the popup off the surface (§6.2)
        const Shadow cast = shadow_suppressed() ? Shadow{} : shadow();
        if (cast.casts())
            context.draw_shadow(bounds(), corner_radius(), cast);
        // the face and the hairline are the panel tokens, which is what a floating card reads through (§6.1, §8.4)
        const Paint paint{.fill = background(), .stroke = border_color(), .stroke_width = border_width()};
        // a paint that neither fills nor strokes draws nothing, because there is nothing on it (§6.2)
        if (!paint.fills() && !paint.strokes())
            return;
        // a radius means a rounded card, which is the shape a menu draws (§6.2)
        if (corner_radius() > 0.0f)
            context.draw_rounded_rect(bounds(), corner_radius(), paint);
        // without a radius the face is a hard rectangle, which is what an unthemed menu drew (§6.2)
        else
            context.draw_rect(bounds(), paint);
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
        m_maximum_height = std::max(0.0f, height);
        // the write is recorded, because an authored ceiling outranks the theme (§8.2)
        m_maximum_height_set = true;
        // no frame is requested, because the in-tree layout does not consume the ceiling until it scrolls (§8.2)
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

    void Menu::notify_activating() {
        // the hook is copied before it runs, because it may clear itself while the row still acts (§18.3)
        std::function<void()> hook = m_on_activating;
        // a menu with no popup owner runs no hook, which leaves the row action unchanged (§18.3)
        if (hook)
            hook();
    }

    Rect Menu::visual_bounds() const {
        // a hidden menu draws nothing, which is the contract every node shares (§6.1)
        if (!visible())
            return Rect{};
        // the card and the rows are the base area every menu shares (§6.1)
        Rect visual = Component::visual_bounds();
        // the cast is read once, because the reach and the offset both shape the damage (§6.2)
        const Shadow cast = shadow_suppressed() ? Shadow{} : shadow();
        if (!cast.casts() || bounds().empty())
            return visual;
        // the cast's rectangle moves with the offset, which the blur fringe then grows (§6.1)
        const float reach = cast.blur_reach();
        // the damage includes the cast, because the next frame must repaint it (§6.1)
        return visual.unioned(Rect{.x = bounds().x + cast.offset.x - reach, .y = bounds().y + cast.offset.y - reach, .width = bounds().width + reach * 2.0f, .height = bounds().height + reach * 2.0f});
    }
} // namespace albor
