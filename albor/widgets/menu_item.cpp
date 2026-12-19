#include "albor/widgets/menu_item.h"

#include <algorithm>
#include <utility>

#include "albor/commands/command.h"
#include "albor/render/image_resource.h"
#include "albor/text/text_engine.h"
#include "albor/widgets/menu.h"

namespace albor
{
    namespace
    {
        // the fallback inset a menu row leaves beside its label and accelerator (§8.2)
        constexpr float MENU_ITEM_PADDING = 12.0f;

        // the fallback gap between a label and its accelerator, which keeps the two runs apart (§8.2)
        constexpr float MENU_ITEM_GAP = 24.0f;

        // the fallback height a menu row takes, because a target shorter than this is hard to point at (§8.2)
        constexpr float MENU_ITEM_MINIMUM_HEIGHT = 22.0f;

        // the fallback leading column a check, a radio mark or an icon occupies (§8.2)
        constexpr float MENU_GUTTER = 20.0f;

        // the fallback square an icon occupies inside the leading column (§8.2)
        constexpr float MENU_ICON_SIZE = 16.0f;

        // the fallback square a check or radio mark occupies inside the leading column (§8.4)
        constexpr float MENU_CHECK_SIZE = 12.0f;

        // the fallback stroke a check or radio mark draws with (§8.4)
        constexpr float MENU_CHECK_STROKE = 2.0f;

        // the fallback trailing column a submenu arrow occupies (§8.2)
        constexpr float MENU_SUBMENU_ARROW = 10.0f;
    } // namespace

    MenuItem::MenuItem(BindingEngine* engine, TextEngine* text_engine, std::string label, std::string explicit_id) :
        Widget(engine, std::move(explicit_id)), m_text_engine(text_engine), m_label(std::move(label)) {
        // the label is measured once up front, so the row has a height before the first layout pass (§9.1)
        if (m_text_engine == nullptr)
            return;
        // the run is measured unbounded, because the row sizes to its content (§9.1)
        m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), label_font_spec(), text_direction_for(reading_direction()));
    }

    float MenuItem::label_font_size() const {
        // a themed item takes the body size the design language declared (§8.4)
        if (theme() != nullptr)
            return theme()->typography().body;
        // an unthemed item takes the same size every call site does (§9.1)
        return TextEngine::DEFAULT_FONT_SIZE;
    }

    FontSpec MenuItem::label_font_spec() const {
        // the default row carries the emphasis the platform gives its primary action (§8.3)
        FontSpec spec;
        // a default row is bold, while every other row keeps the regular face (§8.3, §9.1)
        spec.weight = m_default ? FontWeight::Bold : FontWeight::Regular;
        // the selection is handed over whole, because the engine may resolve a family as well (§9.1)
        return spec;
    }

    void MenuItem::measure(const SizeConstraints& constraints, Size& out_size) {
        // a row with no engine keeps the minimum extent, because it cannot measure its text (§9.1)
        if (m_text_engine != nullptr) {
            // the label is one line measured unbounded, so the menu widens to its widest row rather than wrapping (§9.1)
            m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), label_font_spec(), text_direction_for(reading_direction()));
            // the accelerator is a short run that never wraps, because it is one spelling (§18.5)
            m_shortcut_layout = m_text_engine->measure(m_shortcut, 0.0f, label_font_size(), text_direction_for(reading_direction()));
        }
        // the accelerator takes a gap only when it carries text, because two empty runs must not widen the row (§18.5)
        const float shortcut_width = m_shortcut_layout.empty() ? 0.0f : accelerator_gap() + m_shortcut_layout.size.width;
        // the leading column is the one the menu aligned, or the row's own need while it stands alone (§8.2)
        const float gutter = m_gutter_width >= 0.0f ? m_gutter_width : needed_gutter();
        // the trailing column belongs to the submenu chevron, which a leaf row does not reserve (§18.2)
        const float arrow = trailing_arrow_extent();
        // the mark decides a row taller than its text, because the icon must fit (§8.4)
        const float mark = leading_mark_size();
        // the effective inset and minimum height are read from the theme until the author writes them (§8.2)
        const float inset = padding();
        const float minimum = minimum_height();
        // the row is the gutter, the label, the accelerator, the arrow and both insets (§8.2)
        Size content{.width = gutter + m_label_layout.size.width + shortcut_width + arrow + inset * 2.0f, .height = std::max({m_label_layout.size.height, m_shortcut_layout.size.height, mark, minimum})};
        // the offered constraints are final, because the menu has the last word on width (§8.2)
        m_measured_size = constraints.constrain(content);
        // the preferred size follows the measured one, so the menu can query it (§8.2)
        m_preferred_size = m_measured_size;
        out_size = m_measured_size;
    }

    void MenuItem::arrange(const Rect& bounds) {
        // the component arranges its bounds, because a menu item has no children (§8.2)
        Component::arrange(bounds);
    }

    float MenuItem::accelerator_gap() const {
        // a themed row takes the gap the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_accelerator_gap);
        // the unthemed fallback keeps the gap the row always had (§8.2)
        return MENU_ITEM_GAP;
    }

    float MenuItem::needed_gutter() const {
        // a row without a mark or a picture reserves no leading column (§8.2)
        if (m_check_style == MenuItemCheckStyle::None && !m_icon)
            return 0.0f;
        // a themed row takes the gutter the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_gutter);
        // the unthemed fallback keeps the compact column the row always had (§8.2)
        return MENU_GUTTER;
    }

    float MenuItem::leading_mark_size() const {
        // a check or radio mark is the square the theme names (§8.4)
        if (m_check_style != MenuItemCheckStyle::None) {
            if (theme() != nullptr)
                return std::max(0.0f, theme()->metrics().menu_check_size);
            return MENU_CHECK_SIZE;
        }
        // an icon is the theme square, which no mark replaces (§6.4)
        if (m_icon) {
            if (theme() != nullptr)
                return std::max(0.0f, theme()->metrics().menu_icon_size);
            return MENU_ICON_SIZE;
        }
        // a plain row carries no leading square (§8.2)
        return 0.0f;
    }

    float MenuItem::trailing_arrow_extent() const {
        // a leaf row reserves no trailing column, because it opens nothing (§18.2)
        if (m_submenu == nullptr)
            return 0.0f;
        // a themed row takes the arrow column the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_submenu_arrow);
        // the unthemed fallback keeps the column the arrow always needed (§8.2)
        return MENU_SUBMENU_ARROW;
    }

    void MenuItem::paint_content(RenderContext& context) {
        // a hidden or scrolled out row records nothing, because the menu already skipped it (§6.1)
        if (!visible() || bounds().empty())
            return;
        // the label colour follows the state, so a disabled row fades without a second literal (§6.1)
        Color label_color = Color{0.92f, 0.94f, 0.96f, 1.0f};
        // a themed row takes the role colour the palette carries (§6.1)
        if (theme() != nullptr)
            label_color = resolve(theme()->palette().label_foreground, label_color);
        // an unthemed disabled row keeps its inline fade, while a themed row reads its disabled role (§6.1)
        if (disabled() && theme() == nullptr)
            label_color = Color::rgba(label_color.red * 0.55f, label_color.green * 0.55f, label_color.blue * 0.55f, label_color.alpha);
        // the effective inset and gutter are read once, because the leading column and the runs share them (§8.2)
        const float inset = padding();
        const float gutter = m_gutter_width >= 0.0f ? m_gutter_width : needed_gutter();
        // the leading mark sits at the row edge, centred on the row height (§8.4)
        paint_leading_mark(context);
        // the label sits after the leading column, centred on the row height (§8.2)
        if (!m_label_layout.empty()) {
            // the origin is the top left of the run box, which the row centres vertically (§9.1)
            const Point origin{.x = bounds().x + inset + gutter, .y = bounds().y + (bounds().height - m_label_layout.size.height) * 0.5f};
            // the run is recorded over the row plate (§6.1)
            context.draw_text(m_label_layout, origin, Paint{.fill = label_color});
        }
        // the accelerated text sits before the submenu chevron, because the arrow owns the trailing edge (§18.2)
        const float arrow = trailing_arrow_extent();
        // an item with no accelerator draws none, because there is no text to place (§18.5)
        if (!m_shortcut_layout.empty()) {
            // the accelerator is dimmer than the label, because it is secondary information (§18.5)
            const Color shortcut_color = disabled() ? label_color : Color::rgba(label_color.red, label_color.green, label_color.blue, 0.62f);
            // the run sits at the trailing inset before the arrow, centred on the same row (§18.5)
            const Point origin{.x = bounds().x + bounds().width - inset - arrow - m_shortcut_layout.size.width, .y = bounds().y + (bounds().height - m_shortcut_layout.size.height) * 0.5f};
            // the accelerator is recorded after the label, which is the reading order (§18.5)
            context.draw_text(m_shortcut_layout, origin, Paint{.fill = shortcut_color});
        }
        // a submenu row draws its chevron after the accelerator, which names where the row leads (§18.2)
        if (m_submenu != nullptr)
            paint_submenu_arrow(context);
    }

    void MenuItem::paint_leading_mark(RenderContext& context) const {
        // a row without a gutter has no leading column to paint (§8.4)
        if (m_check_style == MenuItemCheckStyle::None && !m_icon)
            return;
        // the mark square is the one the theme named (§8.4)
        const float extent = leading_mark_size();
        // a zero square leaves nothing to draw (§8.4)
        if (extent <= 0.0f)
            return;
        // the square is centred on the row, at the leading inset (§8.4)
        const Rect square = Rect::from_origin_size(Point{.x = bounds().x + padding(), .y = bounds().y + (bounds().height - extent) * 0.5f}, Size{.width = extent, .height = extent});
        // the mark and the icon take the label colour, so a disabled row dims them with the text (§6.1)
        Color mark_color = Color{0.92f, 0.94f, 0.96f, 1.0f};
        // a themed row takes the role colour the palette carries (§6.1)
        if (theme() != nullptr)
            mark_color = resolve(theme()->palette().label_foreground, mark_color);
        // an unthemed disabled row dims the mark with the label, because the two are one state (§18.2)
        if (disabled() && theme() == nullptr)
            mark_color = Color::rgba(mark_color.red * 0.55f, mark_color.green * 0.55f, mark_color.blue * 0.55f, mark_color.alpha);
        // a check row draws the mark the platform uses for an independent toggle (§8.4)
        if (m_check_style == MenuItemCheckStyle::Check) {
            // an unchecked row leaves the column empty, because the check is the state itself (§8.4)
            if (!m_checked)
                return;
            // the check starts at the left quarter where the short leg begins (§8.4)
            const Point start{.x = square.x + square.width * 0.12f, .y = square.y + square.height * 0.55f};
            // the check bends at the bottom centre, which is where the two legs meet (§8.4)
            const Point elbow{.x = square.x + square.width * 0.40f, .y = square.y + square.height * 0.82f};
            // the check ends at the right quarter where the long leg reaches (§8.4)
            const Point end{.x = square.x + square.width * 0.92f, .y = square.y + square.height * 0.16f};
            // the three points join into one check mark stroke (§8.4)
            const Point points[] = {start, elbow, end};
            // the mark strokes with the width the theme names (§8.4)
            context.draw_polyline(points, StrokeStyle{.color = mark_color, .width = menu_check_stroke()});
            return;
        }
        // a radio row draws a ring and a centred dot, which is the single choice mark (§8.4)
        if (m_check_style == MenuItemCheckStyle::Radio) {
            // the ring is the choice boundary, so it stays readable while the dot is absent (§8.4)
            context.draw_rounded_rect(square, square.height * 0.5f, Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), .stroke = mark_color, .stroke_width = menu_check_stroke()});
            // an unchecked row draws no dot, because the ring alone names an unselected choice (§8.4)
            if (!m_checked)
                return;
            // the dot is a little over half the ring, which leaves the boundary visible (§8.4)
            const float dot_extent = std::max(2.0f, square.width * 0.48f);
            // the dot is centred inside the ring, which is the radio mark (§8.4)
            const Rect dot = Rect::from_origin_size(Point{.x = square.x + (square.width - dot_extent) * 0.5f, .y = square.y + (square.height - dot_extent) * 0.5f}, Size{.width = dot_extent, .height = dot_extent});
            // the dot fills with the label colour, because it reads as the chosen state (§8.4)
            context.draw_rounded_rect(dot, dot_extent * 0.5f, Paint{.fill = mark_color});
            return;
        }
        // the icon is drawn as a square, because a menu gutter is a compact mark column (§6.4)
        if (m_icon && !m_icon->pixels().empty()) {
            // the picture keeps its own colours, while a disabled row fades it through alpha (§6.4)
            context.draw_image(m_icon, square, Paint{.fill = Color::rgba(1.0f, 1.0f, 1.0f, disabled() ? 0.45f : 1.0f)});
        }
    }

    void MenuItem::paint_submenu_arrow(RenderContext& context) const {
        // the arrow column is the one the row reserved, which is zero on a leaf (§18.2)
        const float column = trailing_arrow_extent();
        // a row with no column draws no chevron (§18.2)
        if (column <= 0.0f)
            return;
        // the chevron is dimmer than the label, because it is a hint rather than the action (§18.5)
        Color color = Color{0.92f, 0.94f, 0.96f, 0.62f};
        // a themed row takes the label role at reduced alpha, which is the same secondary text rule (§18.5)
        if (theme() != nullptr)
            color = resolve(theme()->palette().label_foreground, color);
        // an unthemed disabled row fades the chevron with the label (§18.2)
        if (disabled() && theme() == nullptr)
            color = Color::rgba(color.red * 0.55f, color.green * 0.55f, color.blue * 0.55f, color.alpha);
        // the chevron sits at the trailing inset, centred on the row (§18.2)
        const float extent = std::max(2.0f, column * 0.45f);
        const float right = bounds().x + bounds().width - padding() - extent * 0.5f;
        const float centre = bounds().y + bounds().height * 0.5f;
        // the upper and lower legs join at the right point, which makes the chevron point into the submenu (§18.2)
        const Point points[] = {Point{.x = right - extent, .y = centre - extent}, Point{.x = right, .y = centre}, Point{.x = right - extent, .y = centre + extent}};
        // the chevron strokes with the theme decided mark width, which keeps it visible (§8.4)
        context.draw_polyline(points, StrokeStyle{.color = color, .width = menu_check_stroke()});
    }

    float MenuItem::menu_check_stroke() const {
        // a themed row takes the mark stroke the design system names (§8.4)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_check_stroke);
        // the unthemed fallback keeps the stroke the mark always had (§8.4)
        return MENU_CHECK_STROKE;
    }

    bool MenuItem::hit_test(Point logical_point) const {
        // a hidden item is not a hit, because it draws nothing (§8.3)
        if (!visible())
            return false;
        // a disabled item stays in place but refuses input (§18.2)
        if (disabled())
            return false;
        // an open child card is the top layer, so a parent row under it must not claim the point (§18.2)
        if (const auto* owner = dynamic_cast<const Menu*>(parent()); owner != nullptr && owner->submenu_covers(logical_point))
            return false;
        // a row the menu viewport clips is not a hit in the clipped band (§8.3)
        if (const auto* owner = dynamic_cast<const Menu*>(parent()); owner != nullptr && !owner->content_contains(logical_point))
            return false;
        // the point must land inside the arranged row (§8.3)
        const Rect& b = bounds();
        return !b.empty() && logical_point.x >= b.x && logical_point.x < b.x + b.width && logical_point.y >= b.y && logical_point.y < b.y + b.height;
    }

    void MenuItem::dispatch_event(Event& event) {
        // a hidden item takes no event at all, because it draws nothing to aim at (§8.3)
        if (!visible())
            return;
        // the hover transitions run first, so the row plate is in the right state (§8.3)
        handle_hover_transitions(event);
        // a row that the pointer enters asks its menu to open the submenu after the hover delay (§8.3, §18.2)
        if (event.kind == EventKind::PointerEnter) {
            if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
                owner->hover_item(*this);
            return;
        }
        // a row the pointer leaves cancels a pending submenu, while an open one stays (§18.2)
        if (event.kind == EventKind::PointerLeave) {
            if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
                owner->unhover_item(*this);
            return;
        }
        // return and space activate the focused row, which is what a keyboard route means (§8.3)
        if (event.kind == EventKind::KeyDown && (event.key == Key::Return || event.key == Key::Space)) {
            // a disabled item refuses the key, because it refuses activation (§18.2)
            if (disabled())
                return;
            // a modified key belongs to an application shortcut, so activation ignores it (§18.5)
            if (!event.modifiers.none())
                return;
            // the key is claimed, so no ancestor reacts to it (§8.3)
            event.handled = true;
            // a submenu row opens its child, while a leaf row runs the action it carries (§18.2)
            if (m_submenu != nullptr)
                open_submenu();
            else
                activate(InvocationSource::Menu);
            return;
        }
        // a pointer press inside the row activates it (§8.3)
        if (event.kind != EventKind::PointerDown || event.button != PointerButton::Left || disabled() || !hit_test(event.position))
            return;
        // the press is claimed, so no ancestor reacts to it (§8.3)
        event.handled = true;
        // a submenu row opens its child, while a leaf row runs the action it carries (§18.2)
        if (m_submenu != nullptr)
            open_submenu();
        else
            activate(InvocationSource::Menu);
    }

    PointerFocusPolicy MenuItem::pointer_focus_policy() const {
        // an authored policy wins, because a caller may opt in or out of pointer focus (§8.3)
        if (pointer_focus_policy_authored())
            return UiNode::pointer_focus_policy();
        // the menu owns the row ring by default, so a pointer press must not take focus a second time (§8.3, §18.2)
        return PointerFocusPolicy::None;
    }

    bool MenuItem::accepts_focus() const {
        // a visible enabled row is a focus stop, which is what arrow traversal moves between (§8.3)
        return visible() && !disabled();
    }

    SemanticNode MenuItem::semantic_node() const {
        // the role is a menu item, because a reader announces what the row is (§10.1)
        SemanticNode node{SemanticRole::MenuItem};
        // the author assigned id travels with the node, because automation selects by it (AD-11)
        node.set_explicit_id(identity().explicit_id);
        // the label is the accessible name, and the id stands in for a row with no text (§10.1, AD-11)
        node.set_name(m_label.empty() ? identity().explicit_id : m_label);
        // the bounds travel with the node, because an adapter places the announcement at the row (§10.1)
        node.set_bounds(bounds());
        // a disabled row reports the state that refuses activation (§10.1)
        node.set_disabled(disabled());
        // the focus flag follows the traversal ring (§10.1)
        node.set_focused(focused());
        // the accelerator is the value a reader speaks beside the name (§18.5)
        node.set_value(m_shortcut);
        // a check or radio row reports its mark, while a plain row stays not checkable (§10.1, §8.4)
        node.set_check(m_check_style == MenuItemCheckStyle::None ? CheckState::NotCheckable : m_checked ? CheckState::Checked : CheckState::Unchecked);
        // a radio row reports the choice it carries, which a selection reader follows (§10.1)
        node.set_selected(m_check_style == MenuItemCheckStyle::Radio && m_checked);
        // a submenu row reports whether its child is open, while a leaf stays collapsed (§10.1, §18.2)
        node.set_expanded(expanded());
        // the activate action runs the same path a press runs, while the node refuses it when disabled (§10.1, §18.3)
        (void)node.add_action("activate", [this] { mutable_owner(this)->activate(InvocationSource::Accessibility); });
        // a check or radio row offers the toggle a reader asks for, which is the same activation path (§10.1, §10.2)
        if (m_check_style != MenuItemCheckStyle::None)
            (void)node.add_action("toggle", [this] { mutable_owner(this)->activate(InvocationSource::Accessibility); });
        // a submenu row offers the open and close actions the platform patterns name (§10.1, §10.2, §18.2)
        if (m_submenu != nullptr) {
            (void)node.add_action("expand", [this] { mutable_owner(this)->open_submenu(); });
            (void)node.add_action("collapse", [this] { mutable_owner(this)->close_submenu(true); });
        }
        return node;
    }

    void MenuItem::set_label(std::string label) {
        // an unchanged label redraws nothing, because the row looks the same (§6.1)
        if (m_label == label)
            return;
        // the label is stored first, so the invalidation walks a row that already carries it (§6.1)
        m_label = std::move(label);
        // a new label is measured eagerly, because the row width follows its text (§9.1)
        if (m_text_engine != nullptr)
            m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), label_font_spec(), text_direction_for(reading_direction()));
        // a new label changes the row extent, so both layout passes run (§8.2)
        invalidate_layout();
    }

    const std::string& MenuItem::label() const {
        // the label is what the row draws and announces (§10.1)
        return m_label;
    }

    void MenuItem::set_shortcut(const ShortcutTable& table, Shortcut shortcut) {
        // the table spells the accelerator, which is the one text a menu may present (§18.5)
        set_shortcut_text(table.display(shortcut));
    }

    void MenuItem::set_shortcut_text(std::string text) {
        // an unchanged spelling redraws nothing, because the row looks the same (§18.5)
        if (m_shortcut == text)
            return;
        // the text is stored first, so the invalidation walks a row that already carries it (§18.5)
        m_shortcut = std::move(text);
        // a new accelerator is measured eagerly, because the row width follows it (§9.1)
        if (m_text_engine != nullptr)
            m_shortcut_layout = m_text_engine->measure(m_shortcut, 0.0f, label_font_size(), text_direction_for(reading_direction()));
        // a new accelerator changes the row extent, so both layout passes run (§8.2)
        invalidate_layout();
    }

    const std::string& MenuItem::shortcut_text() const {
        // the spelling is what the row draws beside its label (§18.5)
        return m_shortcut;
    }

    void MenuItem::set_on_invoke(std::function<void()> handler) {
        // the handler is swapped in place, because a later press must run the new work (§8.3)
        m_on_invoke = std::move(handler);
    }

    void MenuItem::set_on_activate(std::function<void()> handler) {
        // the declarative signal and the imperative setter share one slot, because they mean one action (§8.3)
        m_on_invoke = std::move(handler);
    }

    void MenuItem::set_disabled(bool disabled) {
        // an unchanged state redraws nothing, because the row looks the same (§6.1)
        if (m_disabled == disabled)
            return;
        // the state is stored first, so unbinding a command restores what the author declared (§18.7)
        m_disabled = disabled;
        // a bound command owns applicability, so the imperative write is recorded and not applied (§18.7)
        if (command() != nullptr)
            return;
        // a disabled row leaves the focus stops, so its ring drops at once (§18.2, §8.3)
        if (m_disabled)
            set_focused(false);
        // a disabled row fades and leaves focus traversal, so the frame changes (§6.1)
        invalidate();
    }

    bool MenuItem::disabled() const {
        // a bound command is the one answer every consumer shares (§18.7)
        if (command() != nullptr)
            return !command()->state().enabled;
        // without a command the row owns its own state (§8.3)
        return m_disabled;
    }

    void MenuItem::set_checkable(bool checkable) {
        // a checkable row carries a check mark, while an unchecked one returns to a plain row (§8.4)
        set_check_style(checkable ? MenuItemCheckStyle::Check : MenuItemCheckStyle::None);
    }

    bool MenuItem::checkable() const {
        // either mark makes the row checkable, because both present a state (§8.4)
        return m_check_style != MenuItemCheckStyle::None;
    }

    void MenuItem::set_check_style(MenuItemCheckStyle style) {
        // an unchanged mark redraws nothing, because the row looks the same (§6.1)
        if (m_check_style == style)
            return;
        // the mark is stored first, so the invalidation walks a row that already carries it (§8.4)
        m_check_style = style;
        // a non radio row carries no group, and a plain row carries no marked state (§8.4)
        if (style != MenuItemCheckStyle::Radio)
            m_radio_group.clear();
        if (style == MenuItemCheckStyle::None)
            m_checked = false;
        // the leading column appears or leaves with the mark, so both layout passes run (§8.2)
        invalidate_layout();
    }

    MenuItemCheckStyle MenuItem::check_style() const {
        // the mark is what the leading column and the reader both announce (§8.4)
        return m_check_style;
    }

    void MenuItem::set_checked(bool checked) {
        // a plain row has no state to mark, so the write is refused rather than stored silently (§8.4)
        if (m_check_style == MenuItemCheckStyle::None && !checked)
            return;
        // an unchanged state redraws nothing, because the mark looks the same (§6.1)
        if (m_checked == checked)
            return;
        // a write to a plain row makes it checkable, because a state needs a mark to present it (§8.4)
        const bool became_checkable = m_check_style == MenuItemCheckStyle::None;
        if (became_checkable)
            m_check_style = MenuItemCheckStyle::Check;
        // the state is stored first, so the invalidation walks a row that already carries it (§8.4)
        m_checked = checked;
        // a mark that appears changes the leading column, so both layout passes run (§8.2)
        if (became_checkable)
            invalidate_layout();
        // an existing mark changes only its paint, so the layout passes are left alone (§6.1)
        else
            invalidate();
    }

    bool MenuItem::checked() const {
        // the stored state is what the mark presents and the reader announces (§8.4)
        return m_checked;
    }

    void MenuItem::set_radio_group(std::string group) {
        // an unchanged group keeps the row as it is, because the selection it joins did not move (§8.4)
        if (m_radio_group == group)
            return;
        // the group is stored first, so the invalidation walks a row that already carries it (§8.4)
        m_radio_group = std::move(group);
        // a named group makes the row a radio choice, while an empty one leaves the mark it already carries (§8.4)
        if (!m_radio_group.empty())
            m_check_style = MenuItemCheckStyle::Radio;
        // the leading column may appear with the radio mark, so both layout passes run (§8.2)
        invalidate_layout();
    }

    const std::string& MenuItem::radio_group() const {
        // the group is what the menu uses to uncheck the row's siblings (§8.4)
        return m_radio_group;
    }

    void MenuItem::set_icon(std::shared_ptr<const ImageResource> icon) {
        // an unchanged handle redraws nothing, because the picture is the same (§6.4)
        if (m_icon == icon)
            return;
        // the handle is stored first, so the invalidation walks a row that already carries it (§6.4)
        m_icon = std::move(icon);
        // a picture appears or leaves the leading column, so both layout passes run (§8.2)
        invalidate_layout();
    }

    const std::shared_ptr<const ImageResource>& MenuItem::icon() const {
        // the retained picture is what the leading column draws (§6.4)
        return m_icon;
    }

    void MenuItem::set_default(bool is_default) {
        // an unchanged mark changes no face, because the label is already what it should be (§8.3)
        if (m_default == is_default)
            return;
        // the state is stored first, so the remeasure walks a row that already carries it (§8.3)
        m_default = is_default;
        // a bold label measures differently, so the row extent follows the face (§9.1)
        if (m_text_engine != nullptr)
            m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), label_font_spec(), text_direction_for(reading_direction()));
        // the face is the only change, so both layout passes run through the new run (§8.2)
        invalidate_layout();
    }

    bool MenuItem::is_default() const {
        // the mark is what the menu reads when Return arrives with no focused row (§8.3)
        return m_default;
    }

    void MenuItem::set_submenu(Menu* submenu) {
        // an unchanged child changes no column, because the row already points at it (§18.2)
        if (m_submenu == submenu)
            return;
        // the child is borrowed, because the menu owns the tree and outlives the row (§18.2)
        m_submenu = submenu;
        // the trailing arrow appears or leaves with the child, so both layout passes run (§8.2)
        invalidate_layout();
    }

    Menu* MenuItem::submenu() const {
        // the child is what Right and a press open (§18.2)
        return m_submenu;
    }

    bool MenuItem::has_submenu() const {
        // a row with a child is the one that draws a chevron and opens it (§18.2)
        return m_submenu != nullptr;
    }

    void MenuItem::open_submenu() {
        // a leaf row has nothing to open, so the request is ignored (§18.2)
        if (m_submenu == nullptr)
            return;
        // the owning menu owns the cascade, so it decides placement and focus (§18.2)
        if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
            owner->open_submenu(*this, true);
    }

    void MenuItem::close_submenu(bool return_focus) {
        // a leaf row has nothing to close, so the request is ignored (§18.2)
        if (m_submenu == nullptr)
            return;
        // the owning menu owns the cascade, so it hides the child and restores the ring (§18.2)
        if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
            owner->close_submenu(*this, return_focus);
    }

    bool MenuItem::expanded() const {
        // a child reports the open state, while a leaf is always collapsed (§10.1, §18.2)
        return m_submenu != nullptr && m_submenu->visible();
    }

    void MenuItem::set_padding(float padding) {
        // the inset is clamped at zero, because a negative one would push the runs outside the row (§8.2)
        const float clamped = std::max(0.0f, padding);
        // the effective inset is read first, because an unchanged write remeasures nothing (§8.2)
        const float previous = this->padding();
        // the write is stored, because an explicit value outranks the theme (§8.2)
        m_padding = clamped;
        // the write is recorded, because an authored inset outranks the theme (§8.2)
        m_padding_set = true;
        // a changed inset alters the row extent, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float MenuItem::padding() const {
        // an authored inset wins, because the author wrote it for this row (§8.2)
        if (m_padding_set)
            return m_padding;
        // a themed row takes the menu item inset the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_item_padding);
        // the unthemed fallback keeps the inset the row always had (§8.2)
        return MENU_ITEM_PADDING;
    }

    void MenuItem::set_minimum_height(float height) {
        // the height is clamped at zero, because a negative one would invert the row layout (§8.2)
        const float clamped = std::max(0.0f, height);
        // the effective height is read first, because an unchanged write remeasures nothing (§8.2)
        const float previous = minimum_height();
        // the write is stored, because an explicit value outranks the theme (§8.2)
        m_minimum_height = clamped;
        // the write is recorded, because an authored height outranks the theme (§8.2)
        m_minimum_height_set = true;
        // a changed height alters the row extent, so both layout passes run (§8.2)
        if (previous != clamped)
            invalidate_layout();
    }

    float MenuItem::minimum_height() const {
        // an authored height wins, because the author wrote it for this row (§8.2)
        if (m_minimum_height_set)
            return m_minimum_height;
        // a themed row takes the menu item height the design system names (§8.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_item_height);
        // the unthemed fallback keeps the height the row always had (§8.2)
        return MENU_ITEM_MINIMUM_HEIGHT;
    }

    Color MenuItem::background() const {
        // a themed row resolves the plate the design system names for its state (§6.1)
        if (theme() != nullptr)
            return resolve(theme()->palette().menu_item_plate, Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
        // an unthemed disabled row draws no hover plate, because it cannot be chosen (§18.2)
        if (disabled())
            return Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);
        // a pressed row is stronger than a hovered one, which is the state hierarchy §8.3 describes (§6.1)
        if (pressed())
            return Color::rgba(0.20f, 0.55f, 0.90f, 0.28f);
        // a hovered row shows the accent fill softly, which marks where a press would land (§6.1)
        if (hovered())
            return Color::rgba(0.20f, 0.55f, 0.90f, 0.16f);
        // an idle row is transparent, so the menu surface shows through (§6.1)
        return Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);
    }

    float MenuItem::corner_radius() const {
        // a themed row takes the hover plate radius the design system names (§6.2)
        if (theme() != nullptr)
            return std::max(0.0f, theme()->metrics().menu_item_radius);
        // an unthemed row keeps the hard rectangle the plate always drew (§6.2)
        return 0.0f;
    }

    void MenuItem::apply_command_state(const CommandState& state) {
        // the published label is the one the row presents, which is the sharing §18.7 promises (§18.2)
        if (!state.label.empty())
            set_label(state.label);
        // applicability is the other published field, which the row follows without a copy (§18.2)
        UiNode::set_visible(state.visible);
        // a row that became disabled or hidden leaves the focus stops, so its ring drops at once (§18.2, §8.3)
        if (!state.enabled || !state.visible)
            set_focused(false);
        // the disabled state changes the plate and the text, so the row repaints (§6.1)
        invalidate();
    }

    void MenuItem::activate(InvocationSource source) {
        // a submenu row opens its child rather than running an action, because the row names a branch (§18.2)
        if (m_submenu != nullptr) {
            open_submenu();
            return;
        }
        // the bound command and the local action are read before the hook, because the hook closes the surface (§18.3)
        Command* const bound = command();
        // the id travels by value, so a hook that closes the popup cannot invalidate the invocation (§18.3)
        const CommandId id = bound != nullptr ? bound->id() : invalid_command_id();
        // the local action is copied, because a hook or the action may replace the row's handler (§8.3)
        std::function<void()> action = m_on_invoke;
        // a marked row carries state work even with no command, so a check-only row is still an action (§8.4)
        const bool marks_state = m_check_style != MenuItemCheckStyle::None;
        // a row with neither a command, a handler nor a mark has no work, so no surface closes (§10.1)
        if (bound == nullptr && !action && !marks_state)
            return;
        // the owning menu settles the radio choice and the check state before the surface closes (§8.4)
        if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
            owner->prepare_activation(*this);
        // the owner closes its surface before the action runs, which is what the popup lifecycle expects (§18.3)
        if (auto* owner = dynamic_cast<Menu*>(parent()); owner != nullptr)
            owner->notify_activating();
        // a bound command is invoked through the shared object, so a menu, a button and a key record one entry (§18.3)
        if (bound != nullptr) {
            (void)bound->invoke(CommandInvocation{.command = id, .argument = {}, .selection = {}, .source = source});
            return;
        }
        // the local handler runs once, which is what a press means (§8.3)
        if (action)
            action();
        // a state-only row has already changed its mark, so the frame follows the state write (§6.1)
        else
            invalidate();
    }
} // namespace albor
