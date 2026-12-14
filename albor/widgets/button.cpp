#include "albor/widgets/button.h"

#include <algorithm>
#include <utility>

#include "albor/commands/command.h"
#include "albor/render/image_resource.h"
#include "albor/text/text_engine.h"
#include "albor/widgets/tool_bar.h"

namespace albor
{
    namespace
    {
        float icon_opacity(ControlState state) {
            // a hover brightens the icon, a press dims it and a refused button fades it (§8.4)
            return state == ControlState::Hovered ? 1.0f : state == ControlState::Pressed ? 0.7f : state == ControlState::Disabled ? 0.35f : 0.85f;
        }
    } // namespace

    Button::Button(BindingEngine* engine, TextEngine* text_engine, std::string label, std::string explicit_id) :
        Widget(engine, std::move(explicit_id)), m_text_engine(text_engine), m_label(std::move(label)) {
        // a button with no engine cannot measure, so the plate stays at its minimum extent (§9.1, AD-14)
        if (m_text_engine == nullptr)
            return;
        // the label is measured once up front, so the plate is sized before the first layout pass reaches it (§9.1, AD-14)
        m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), text_direction_for(reading_direction()));
    }

    float Button::label_font_size() const {
        // without a theme the label takes the size every other call site takes (§9.1)
        if (theme() == nullptr)
            return TextEngine::DEFAULT_FONT_SIZE;
        // the theme owns the hierarchy, so the label is set at the body size the design language decided (§8.4)
        return theme()->typography().body;
    }

    void Button::measure(const SizeConstraints& constraints, Size& out_size) {
        // a button with no engine keeps whatever it measured, because it cannot measure at all (§9.1, AD-14)
        if (m_text_engine != nullptr) {
            // the offered width bounds the run, because a narrow parent wraps the plate's label (§8.2, §9.1)
            const float offered_width = constraints.maximum.width > 0.0f ? constraints.maximum.width : 0.0f;
            // the run is measured at the hierarchy size the button carries (§9.1)
            m_label_layout = m_text_engine->measure(m_label, offered_width, label_font_size(), text_direction_for(reading_direction()));
        }
        // the minimum comes from the theme when one is installed, so a sizing decision is configured in one place (§8.2)
        const ControlMetrics& metrics = theme() != nullptr ? theme()->metrics() : default_metrics();
        // an icon sits in its own square, so the label is not the only content the plate sizes by (§6.4, §8.2)
        const bool has_icon = m_icon != nullptr;
        // the icon and label are separated when both are present, because two glyphs must not touch (§8.2)
        const float icon_gap = has_icon && !m_label_layout.empty() ? 6.0f : 0.0f;
        // the content width is the icon, the gap and the label, or just the label on the text-only path (§8.2)
        const float content_width = (has_icon ? resolved_icon_size() : 0.0f) + icon_gap + m_label_layout.size.width;
        // a padded control insets its content on both sides, which is what a native push control measures to (§8.2)
        const float padding = (has_icon || !m_label_layout.empty()) ? 2.0f * metrics.button_padding_horizontal : 0.0f;
        // a push control stays grabbable, so its content plus padding drives the plate (§8.2)
        Size content{.width = std::max(content_width + padding, metrics.button_minimum.width), .height = std::max(std::max(m_label_layout.size.height, has_icon ? resolved_icon_size() : 0.0f), metrics.button_minimum.height)};
        // the children are measured too, because a widget is a component and they are part of its content (§8.1, §8.2)
        Size children{};
        UiNode::measure(constraints, children);
        // a widget is at least as large as its own content and as its children (§8.2)
        content.width = std::max(content.width, children.width);
        content.height = std::max(content.height, children.height);
        // the result is clamped into the offered constraints, because a parent decision is final (§8.2)
        m_measured_size = constraints.constrain(content);
        // the preferred size follows the measured one, so a parent can query it without a second measure (§8.2)
        m_preferred_size = m_measured_size;
        out_size = m_measured_size;
    }

    void Button::arrange(const Rect& bounds) {
        // the component arranges its own bounds and its children, because a widget is a component (§8.2)
        Component::arrange(bounds);
    }

    void Button::paint_content(RenderContext& context) {
        // a text-only button keeps the single run label path, which places the run by its alignment (§6.2)
        if (m_icon == nullptr) {
            // an empty label draws no run, because a button may carry no text at all (§6.2)
            if (m_label_layout.empty())
                return;
            // the label colour resolves by state, so a hover and a press read differently without a second literal (§6.1)
            const Color label_color = resolve(label_colors(), Color{0.96f, 0.97f, 0.99f, 1.0f});
            // the inset the plate reserves on either side is the theme's, which a stretched row must honour (§8.2)
            const ControlMetrics& metrics = theme() != nullptr ? theme()->metrics() : default_metrics();
            // the authored alignment decides where the run starts, where an inherited value centres it (§8.2)
            const Align align = resolved_text_align();
            // a leading run starts at the inset, a trailing one ends at it, and the middle splits the spare (§8.2)
            const float origin_x = align == Align::Start ? bounds().x + metrics.button_padding_horizontal : align == Align::End ? bounds().x + bounds().width - metrics.button_padding_horizontal - m_label_layout.size.width : bounds().x + (bounds().width - m_label_layout.size.width) * 0.5f;
            // a run wider than the plate starts at its leading edge, so it never paints over a neighbour (§8.2)
            const float clamped_x = std::clamp(origin_x, bounds().x, std::max(bounds().x, bounds().x + bounds().width - m_label_layout.size.width));
            // the run is recorded over the plate, which is the last thing the frame draws for this button (§6.1)
            context.draw_text(m_label_layout, Point{.x = clamped_x, .y = bounds().y + (bounds().height - m_label_layout.size.height) * 0.5f}, {.fill = label_color});
            return;
        }
        // the icon square is the first half of the content group, which the plate centres (§6.4, §8.2)
        const float side = resolved_icon_size();
        // the gap sits between the icon and the label, while an icon-only button has no gap (§8.2)
        const float gap = m_label_layout.empty() ? 0.0f : 6.0f;
        // the group is what the plate places, because an icon-only button places its square alone (§8.2)
        const float group_width = side + gap + m_label_layout.size.width;
        // the inset the plate reserves on either side is the theme's, which a stretched row must honour (§8.2)
        const ControlMetrics& metrics = theme() != nullptr ? theme()->metrics() : default_metrics();
        // the authored alignment decides where the group starts, where an inherited value centres it (§8.2)
        const Align align = resolved_text_align();
        // a leading group starts at the inset, a trailing one ends at it, and the middle splits the spare (§8.2)
        const float group_x = std::clamp(align == Align::Start ? bounds().x + metrics.button_padding_horizontal : align == Align::End ? bounds().x + bounds().width - metrics.button_padding_horizontal - group_width : bounds().x + (bounds().width - group_width) * 0.5f, bounds().x, std::max(bounds().x, bounds().x + bounds().width - group_width));
        // the icon hangs at the content's vertical centre, which is where a push control reads (§8.2)
        const Rect icon_rect = Rect::from_origin_size(Point{.x = group_x, .y = bounds().y + (bounds().height - side) * 0.5f}, Size{.width = side, .height = side});
        // the icon fades by state through alpha, which is the only tint an image paint carries (§6.4, AD-26)
        context.draw_image(m_icon, icon_rect, Paint{.fill = Color::rgba(1.0f, 1.0f, 1.0f, icon_opacity(state()))});
        // an icon-only button has no label to draw after the square (§8.2)
        if (m_label_layout.empty())
            return;
        // the label colour resolves by state, like the text-only path (§6.1)
        const Color label_color = resolve(label_colors(), Color{0.96f, 0.97f, 0.99f, 1.0f});
        // the label sits to the right of the icon, centred on the plate height (§8.2)
        const Point label_origin{.x = group_x + side + gap, .y = bounds().y + (bounds().height - m_label_layout.size.height) * 0.5f};
        // the run is recorded after the icon, which is the visible order of the group (§6.1)
        context.draw_text(m_label_layout, label_origin, {.fill = label_color});
    }

    bool Button::hit_test(Point logical_point) const {
        // a hidden button is not a hit, because it draws nothing (§8.3)
        if (!visible())
            return false;
        // a disabled button is not a hit, because it refuses input (§8.3)
        if (disabled())
            return false;
        // bounds
        const Rect& b = bounds();
        // the press must land inside the arranged bounds, with the far edge excluded so neighbours stay separate (§8.3)
        const bool inside = logical_point.x >= b.x && logical_point.x < b.x + b.width && logical_point.y >= b.y && logical_point.y < b.y + b.height;
        // a press outside the plate falls through to whatever is behind the button (§8.3)
        return inside && !b.empty();
    }

    PointerFocusPolicy Button::pointer_focus_policy() const {
        // an authored policy wins, because a control may opt in or out of the context it sits in (§8.3)
        if (pointer_focus_policy_authored())
            return UiNode::pointer_focus_policy();
        // a strip action performs work without taking the editor's keys, which is the toolbar contract (§8.3)
        if (inside_tool_bar())
            return PointerFocusPolicy::Preserve;
        // every other button is a normal pointer target, which a dialog key and a form expect (§8.3)
        return PointerFocusPolicy::Take;
    }

    bool Button::inside_tool_bar() const {
        // the climb starts above the button, because the button itself is not its own context (§8.3)
        for (const UiNode* ancestor = parent(); ancestor != nullptr; ancestor = ancestor->parent()) {
            // the first strip on the climb is the context, because a button is placed by the surface that holds it (§8.3)
            if (dynamic_cast<const ToolBar*>(ancestor) != nullptr)
                return true;
        }
        // a button outside every strip has no action context to preserve against (§8.3)
        return false;
    }

    void Button::dispatch_event(Event& event) {
        // a hidden button takes no event at all, because it draws nothing to aim at (§8.3)
        if (!visible())
            return;
        // the transitions run first, so a press is a state before it is an activation (§8.3)
        handle_hover_transitions(event);
        // a key that activates the button is a press, which the focused button receives (§8.3)
        if (event.kind == EventKind::KeyDown && (event.key == Key::Return || event.key == Key::Space)) {
            // a disabled button does not claim the key, because it refuses input (§8.3)
            if (disabled())
                return;
            // a modified key is an application shortcut, so a plain activation ignores it (§8.3)
            if (!event.modifiers.none())
                return;
            // the event is claimed, so no ancestor reacts to the same key (§8.3)
            event.handled = true;
            // the activation runs once, which is what a key press means (§8.3)
            activate(InvocationSource::Keyboard);
            return;
        }
        // a press is the only other event that activates a button (§8.3)
        if (event.kind != EventKind::PointerDown) {
            // any other event belongs to a parent, so the button does not claim it (§8.3)
            return;
        }
        // only the primary button activates the plate, because a secondary or middle press is its own gesture (§8.3)
        if (event.button != PointerButton::Left)
            return;
        // a disabled button does not claim a press, because it refuses input (§8.3)
        if (disabled())
            return;
        // a press outside the plate belongs to whatever is behind the button (§8.3)
        if (!hit_test(event.position))
            return;
        // the event is claimed, so no ancestor reacts to the same press (§8.3)
        event.handled = true;
        // the activation runs once, which is what a press means (§8.3)
        activate(InvocationSource::Pointer);
    }

    SemanticNode Button::semantic_node() const {
        // the role is a button, because a press performs an action (§10.1)
        SemanticNode node{SemanticRole::Button};
        // the author assigned id travels with the node, because automation selects by it and by nothing else (AD-11)
        node.set_explicit_id(identity().explicit_id);
        // the name is the label, then the tooltip, then the author id, then the role word (§10.1, AD-11)
        if (!m_label.empty())
            node.set_name(m_label);
        else if (!tooltip().empty())
            node.set_name(tooltip());
        else if (!identity().explicit_id.empty())
            node.set_name(identity().explicit_id);
        else
            node.set_name("Button");
        // the bounds travel with the node, because an adapter places the announcement where it was drawn (§10.1)
        node.set_bounds(bounds());
        // a disabled button reports the disabled state, which is what refuses activation (§10.1)
        node.set_disabled(disabled());
        // the focus flag is part of the announced state, so an adapter can follow the ring (§10.1)
        node.set_focused(focused());
        // a button is not checkable, so the check state stays not checkable (§10.1)
        node.set_check(CheckState::NotCheckable);
        // the activate action runs the press handler, invoke already refuses actions on a disabled node (§10.1)
        (void)node.add_action("activate", [this] {
            // the activation routes through the shared command when one is bound, as a press does (§18.7)
            mutable_owner(this)->activate(InvocationSource::Accessibility);
        });
        return node;
    }

    void Button::set_label(std::string label) {
        // an unchanged label redraws nothing, because the button looks the same (§6.1)
        if (m_label == label)
            return;
        // the label is stored first, so the invalidation walks a button that already carries the new text (§6.1)
        m_label = std::move(label);
        // a button with no engine has nothing to remeasure, because it cannot measure at all (§9.1, AD-14)
        if (m_text_engine != nullptr)
            // the run is measured eagerly, because the plate is as wide as the text it carries (§9.1, AD-14)
            m_label_layout = m_text_engine->measure(m_label, 0.0f, label_font_size(), text_direction_for(reading_direction()));
        // a new label resizes the plate, so the layout passes must run again (§8.2)
        invalidate_layout();
    }

    const std::string& Button::label() const {
        // the label is what the semantic node announces as the name (§10.1)
        return m_label;
    }

    void Button::set_tooltip(std::string tooltip) {
        // the base node owns the hover text, because every element carries one (§8.3)
        UiNode::set_tooltip(std::move(tooltip));
    }

    const std::string& Button::tooltip() const {
        // the base node answers, so an icon-only control reads the same text a container does (§8.3)
        return UiNode::tooltip();
    }

    void Button::set_icon(std::shared_ptr<const ImageResource> icon) {
        // an unchanged handle redraws nothing, because the button shows the same picture (§6.4)
        if (m_icon == icon)
            return;
        // the handle is stored first, so the invalidation walks a button that already carries it (§6.4)
        m_icon = std::move(icon);
        // an icon changes the content extent, so the layout passes must run again (§8.2)
        invalidate_layout();
    }

    const std::shared_ptr<const ImageResource>& Button::icon() const {
        // the retained handle is what the paint records (§6.4)
        return m_icon;
    }

    void Button::set_icon_size(float size) {
        // a negative size is no size at all, so it follows the default like zero (§8.2)
        const float clamped = std::max(0.0f, size);
        // an unchanged size remeasures nothing, because the icon square did not move (§8.2)
        if (m_icon_size == clamped)
            return;
        // the size is stored first, so the invalidation walks a button that already carries it (§8.2)
        m_icon_size = clamped;
        // a new icon square changes the content extent, so the layout passes must run again (§8.2)
        invalidate_layout();
    }

    float Button::icon_size() const {
        // the resolved square is the explicit size or the compact default (§8.2)
        return resolved_icon_size();
    }

    float Button::resolved_icon_size() const {
        // an explicit size wins, because the author named it for this button (§8.2)
        if (m_icon_size > 0.0f)
            return m_icon_size;
        // the default square is the tool control icon rhythm, which keeps icon-only buttons compact (§8.2)
        return 16.0f;
    }

    void Button::set_on_click(std::function<void()> handler) {
        // the handler is swapped in place, because a press after this point must run the new work (§8.3)
        m_on_click = std::move(handler);
    }

    void Button::set_default(bool is_default) {
        // an unchanged flag repaints nothing, because the role did not move (§8.4)
        if (m_default == is_default)
            return;
        // the flag is stored first, so the invalidation walks a button that already carries the new role (§8.4)
        m_default = is_default;
        // the default control carries a role of its own, so the plate and the label have to be redrawn (§8.4)
        invalidate();
    }

    bool Button::is_default() const {
        // the default role is what return consults (§8.3)
        return m_default;
    }

    void Button::set_cancel(bool is_cancel) {
        // the flag is a dialog convention, so no pixel changes with it (§8.3)
        m_cancel = is_cancel;
    }

    bool Button::is_cancel() const {
        // the cancel role is what escape consults (§8.3)
        return m_cancel;
    }

    void Button::press() {
        // a hidden or disabled control performs nothing, which is what a click on it means (§8.3)
        if (!visible() || disabled())
            return;
        // the press runs the same activation a click runs, with the keyboard as its source (§8.3)
        activate(InvocationSource::Keyboard);
    }

    void Button::set_disabled(bool disabled) {
        // an unchanged state redraws nothing, because the button looks the same (§6.1)
        if (m_disabled == disabled)
            return;
        // the state is stored first, so unbinding a command later restores what the form declared (§18.7)
        m_disabled = disabled;
        // a bound command owns the state, so the imperative write is recorded and not applied (§18.7)
        if (command() != nullptr)
            return;
        // a disabled button fades and stops accepting presses, so the frame changes (§6.1)
        invalidate();
    }

    bool Button::disabled() const {
        // a bound command is the single answer, which is what three consumers reading one object means (§18.7)
        if (command() != nullptr)
            return !command()->state().enabled;
        // without a command the state is what the hit test and the dispatch both refuse on (§8.3)
        return m_disabled;
    }

    void Button::apply_command_state(const CommandState& state) {
        // the label is one of the three published fields, so a consumer never holds a copy of it (§18.2)
        set_label(state.label);
        // disabled reads the bound command, so applicability is the only field this control writes (§18.2)
        UiNode::set_visible(state.visible);
        // the plate and the label repaint through the disabled role, which the state resolver reads (§6.2)
        invalidate();
    }

    void Button::activate(InvocationSource source) {
        // a bound command is invoked through the shared object, so both routes record one entry (§18.4)
        if (command() != nullptr) {
            (void)command()->invoke(CommandInvocation{.command = command()->id(), .argument = {}, .selection = {}, .source = source});
            return;
        }
        // a button with no handler swallows the event without doing anything, because there is no work (§10.1)
        if (!m_on_click)
            return;
        // the handler runs once, which is what an activation means (§8.3)
        m_on_click();
    }

    void Button::set_background(Color background) {
        // the write repaints only when it can change the paint, which a no-op write cannot (§6.1)
        const bool changed = authored_write_changes(m_background_set, m_background == background);
        // the colour is stored first, so the invalidation walks a button that already paints the new plate (§6.1)
        m_background = background;
        // the write is recorded, because an explicit plate outranks the theme role (§8.4)
        m_background_set = true;
        // a plate colour change is visual only, so the layout passes are left alone (§6.1)
        if (changed)
            invalidate();
    }

    Color Button::background() const {
        // a disabled icon-only control drops its plate, so the faded icon carries the state (§8.4)
        if (theme() != nullptr && m_icon != nullptr && m_label_layout.empty() && !m_background_set && disabled())
            return Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);
        // a themed button resolves by role until the author writes a plate (§6.1)
        if (theme() != nullptr)
            return resolve_authored(plate_colors(), m_background, m_background_set);
        // an unthemed button keeps the inline fade, because it is the only visual it had (§6.1)
        if (disabled())
            return Color::rgba(m_background.red * 0.5f, m_background.green * 0.5f, m_background.blue * 0.5f, m_background.alpha);
        // the plate fill is what the base records before the label (§6.2)
        return m_background;
    }

    void Button::set_text_align(Align align) {
        // an unchanged alignment redraws nothing, because the run hangs where it hung (§6.1)
        if (m_text_align == align)
            return;
        // the alignment is stored first, so the invalidation walks a button that already carries it (§8.2)
        m_text_align = align;
        // the run moved inside the plate, so the next frame is requested without a remeasure (§6.1)
        invalidate();
    }

    Align Button::text_align() const {
        // the authored value is what an inspector reads back, and inherit means the plate centres (§8.2)
        return m_text_align;
    }

    Align Button::resolved_text_align() const {
        // an inherited value centres the run, which is what a push control has always drawn (§8.2)
        const Align align = resolve_align(m_text_align, Align::Center);
        // a run cannot stretch to fill the plate, so the wide setting pins the leading edge instead (§8.2)
        return align == Align::Stretch ? Align::Start : align;
    }

    const Color* Button::plate_colors() const {
        // without a theme the table is unused, because the resolver returns the widget's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the preset's default control role wins while it is filled, because it makes OK read as primary (§8.4)
        if (paints_default_role())
            return theme()->palette().button_plate_default;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().button_plate;
    }

    bool Button::paints_default_role() const {
        // an authored plate owns the whole control, so the preset role steps aside for its label and border too (§8.4)
        if (!m_default || m_background_set || theme() == nullptr)
            return false;
        // the role is a pair, because a plate without a label would draw an invisible caption (§8.4)
        const Palette& palette = theme()->palette();
        // the plate is the gate, because a preset that leaves it empty keeps the neutral tables (§8.4)
        if (palette.button_plate_default[state_index(ControlState::Normal)].alpha <= 0.0f)
            return false;
        // the label is the second half, because a half filled role must fall back rather than hide its text (§8.4)
        return palette.button_label_default[state_index(ControlState::Normal)].alpha > 0.0f;
    }

    const Color* Button::label_colors() const {
        // without a theme the table is unused, because the resolver returns the widget's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // a filled default role carries its own label, which reads over the accent plate (§8.4)
        if (paints_default_role())
            return theme()->palette().button_label_default;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().button_label;
    }

    const Color* Button::border_colors() const {
        // without a theme the table is unused, because the resolver returns the node's own stroke (§8.4)
        if (theme() == nullptr)
            return nullptr;
        // a filled default role strokes its own border, which an accent plate usually leaves empty (§8.4)
        if (paints_default_role())
            return theme()->palette().button_border_default;
        // the installed palette answers, because the border is a role like the plate (§8.4)
        return theme()->palette().button_border;
    }

    float Button::border_width() const {
        // an authored stroke or no theme keeps the width the node stored (§8.1)
        if (border_width_authored() || theme() == nullptr)
            return UiNode::border_width();
        // the theme owns the width, because a border is a sizing decision like the plate (§8.4)
        return theme()->metrics().button_border_width;
    }

    Color Button::border_color() const {
        // an authored border wins, otherwise the theme resolves it by state like the plate (§8.4)
        return resolve_authored(border_colors(), UiNode::border_color(), border_color_authored());
    }

} // namespace albor
