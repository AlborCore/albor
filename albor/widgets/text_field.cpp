#include "albor/widgets/text_field.h"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

#include "albor/animation/animation_engine.h"
#include "albor/commands/command.h"
#include "albor/i18n/catalog.h"
#include "albor/text/line_break.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/widgets/scroll_thumb.h"
#include "albor/widgets/scroll_wheel.h"

namespace albor
{
    namespace
    {
        // how long one half of a caret blink lasts, which is the period of its toggle (§8.3)
        constexpr long CARET_BLINK_MS = 530;

        // a run this short is cheaper to paint whole than to split into a visible subset (§6.2)
        constexpr std::size_t TEXT_CULL_THRESHOLD = 64;

        // how close to the end still counts as following it, which absorbs float rounding (§8.2)
        constexpr float FOLLOW_END_EPSILON = 0.5f;

        // count the logical lines the value contains, including an empty line after a trailing break (§8.2)
        std::size_t logical_line_count(std::string_view value) {
            std::size_t count = 1;
            for (std::size_t index = 0; index < value.size();) {
                // a hard break opens the next logical line and advances over the whole sequence (§9.1)
                const std::size_t length = hard_line_break_length(value, index);
                // ordinary text advances one byte, because a break may begin at a later byte (§9.1)
                if (length == 0) {
                    index++;
                    continue;
                }
                // every hard break, including a paired CRLF, counts once (§8.2)
                count++;
                index += length;
            }
            return count;
        }

        // report whether a shaped row begins a logical line rather than a wrapped continuation (§9.1)
        bool begins_logical_line(std::string_view value, std::size_t byte) { return byte == 0 || (byte <= value.size() && hard_line_break_start_before(value, byte) != byte); }

        // report whether a byte is whitespace, the fallback word boundary of §8.3
        bool is_space_byte(char value) { return value == ' ' || value == '\t' || value == '\n' || value == '\r' || value == '\v' || value == '\f'; }

        // report whether a byte is a control code a field cannot hold, where a tab and the hard breaks are text (§8.3)
        bool is_unholdable_control(unsigned char byte) { return byte == 0x7F || (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\v' && byte != '\f' && byte != '\r'); }

        // report whether a committed text carries such a byte, which names a key rather than a character (§8.3)
        bool holds_control_code(std::string_view text) {
            // a control byte stands for a code point of its own, because no utf8 continuation byte is (§9.1)
            for (const char byte : text) {
                // one unholdable code refuses the whole commit, because a field inserts text or nothing at all (§8.3)
                if (is_unholdable_control(static_cast<unsigned char>(byte)))
                    return true;
            }
            // every byte belongs to text the field holds, which is what a commit carries (§9.1)
            return false;
        }
    } // namespace

    TextField::TextField(BindingEngine* engine, TextEngine* text_engine, std::string value, std::string explicit_id) :
        Widget(engine, std::move(explicit_id)), m_text_engine(text_engine), m_value(std::move(value)) {
        // the runs are laid out once up front, so a field is sized before the first layout pass reaches it (§9.1)
        remeasure();
    }

    void TextField::measure(const SizeConstraints& constraints, Size& out_size) {
        // the follow policy reads the position before the new run changes the range (§8.2)
        const bool was_at_end = at_scroll_end();
        // the direction the tree declares is what every run of the field is shaped in (§9.2)
        const TextDirection direction = text_direction_for(reading_direction());
        // a single line field keeps its run between edits, so a changed direction reshapes it here (§9.2)
        if (!m_multiline && m_text_engine != nullptr && m_measure_direction != direction)
            remeasure();
        // the metrics are asked for once, because every dimension reads them (§8.2)
        const ControlMetrics& m = metrics();
        // both gutters are reserved before wrapping, so neither a bar nor a number column reflows the run (§8.2)
        const float gutter = (bar_reserved() ? bar_extent() : 0.0f) + line_number_gutter_width();
        // a multi line field wraps at the width the parent offers, which is the ceiling the measure phase carries (§8.2)
        if (m_multiline && m_text_engine != nullptr) {
            // the ceiling is honoured in run space, because the inset and the gutter sit outside the run (§8.2)
            const float ceiling = constraints.maximum.width > 0.0f ? std::max(0.0f, constraints.maximum.width - m.text_field_padding * 2.0f - gutter) : 0.0f;
            // the ceiling is remembered, because the edit path must wrap at the same width the paint does (§8.2)
            m_measure_width = ceiling;
            // the runs were shaped in the direction the tree declares, which a later measure compares against (§9.2)
            m_measure_direction = direction;
            // both runs are laid out at that ceiling, because the hint wraps like the value (§8.2)
            m_layout = m_text_engine->measure(m_value, ceiling, m_font_size, m_font_spec, direction);
            // a trailing hard break names one final empty row, which the text engine does not emit (§8.2)
            complete_trailing_line(m_layout, m_value);
            m_placeholder_layout = m_text_engine->measure(m_placeholder, ceiling, m_font_size, m_font_spec, direction);
            // a trailing break in the hint also owns its final row (§8.2)
            complete_trailing_line(m_placeholder_layout, m_placeholder);
            // a composition is rewrapped too when its temporary labels widened the gutter (§8.2, §8.3)
            if (m_line_numbers && has_marked_text() && !m_marked_composed.empty()) {
                m_marked_layout = m_text_engine->measure(m_marked_composed, ceiling, m_font_size, m_font_spec, direction);
                complete_trailing_line(m_marked_layout, m_marked_composed);
            }
        }
        // the content is the widest of the value run and the hint run, because an empty field shows the hint (§8.2)
        const float run_width = std::max(m_layout.size.width, m_placeholder_layout.size.width) + m.text_field_padding * 2.0f + gutter;
        // the height includes the number labels, because an empty field may still show its first line (§8.2)
        const float line_number_height = m_line_number_layouts.empty() ? 0.0f : m_line_number_layouts.front().size.height;
        const float run_height = std::max(std::max(m_layout.size.height, m_placeholder_layout.size.height), line_number_height);
        // the content is at least the minimum extent the metrics carry, and at least the children (§8.2)
        Size content{.width = std::max(run_width, m.text_field_minimum.width), .height = std::max(run_height, m.text_field_minimum.height)};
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
        // the new run may have grown the range, so a view that followed the end stays there (§8.2)
        apply_follow(was_at_end);
    }

    void TextField::arrange(const Rect& bounds) {
        // the follow policy reads the old viewport before the new bounds replace it (§8.2)
        const bool was_at_end = at_scroll_end();
        // the component arranges its own bounds and its children, because a widget is a component (§8.2)
        Component::arrange(bounds);
        // the new viewport may have changed the range, so a view that followed the end stays there (§8.2)
        apply_follow(was_at_end);
    }

    void TextField::paint_content(RenderContext& context) {
        // a field with no area draws nothing, which keeps an unarranged field invisible (§6.1)
        if (bounds().empty())
            return;
        // the text starts after the inset and optional number column, because neither may overlap the run (§8.2)
        const Point origin = text_origin();
        // the value is what the field shows when it has one, the hint beside nothing, and the mark over both (§8.3)
        const bool shows_placeholder = !has_marked_text() && m_value.empty() && !m_placeholder.empty();
        // the run that paints is the one the present state displays (§6.1)
        const TextLayout& displayed = has_marked_text() ? m_marked_layout : (shows_placeholder ? m_placeholder_layout : m_layout);
        // the run hangs where the value hangs, so the text and the caret share one top, carried up by the scroll (§8.2)
        const float draw_y = displayed_top(displayed);
        // the content is clipped into the plate, because a run wider than the field must not bleed over it (§6.2)
        context.save();
        context.clip_rect(bounds());
        // the clip decides which lines are worth recording, because a long log only shows a window of itself (§6.2, §9.1)
        const TextLayout visible = visible_layout(displayed, context.clip(), draw_y);
        // the styled ranges belong to the value, while a placeholder or a composition keeps the plain path (§9.1)
        const bool shows_value = !has_marked_text() && !shows_placeholder;
        // the range bands sit under the selection, because a selected token must keep the selection visible (§9.1)
        if (shows_value && !m_decorations.empty())
            paint_decoration_backgrounds(context, visible, Point{.x = origin.x, .y = draw_y}, draw_y);
        // the selection is painted under the value, because a highlight sits behind the text it covers (§6.1)
        paint_selection(context);
        // the labels follow the same visible rows as the value, without joining its selection (§8.2)
        paint_line_numbers(context, displayed, draw_y);
        // the hint or the value or the mark records at the inset and the scrolled top (§6.1)
        if (!visible.empty())
            context.draw_text(visible, Point{.x = origin.x, .y = draw_y}, {.fill = resolve(has_marked_text() ? value_colors() : (shows_placeholder ? placeholder_colors() : value_colors()), has_marked_text() ? m_foreground : (shows_placeholder ? m_placeholder_foreground : m_foreground))});
        // the range glyphs paint over the base run, which is what gives a token its own colour (§9.1)
        if (shows_value && !m_decorations.empty())
            paint_decoration_foregrounds(context, visible, Point{.x = origin.x, .y = draw_y}, draw_y);
        // the range underlines follow the glyphs, because a diagnostic marks the text it describes (§9.1)
        if (shows_value && !m_decorations.empty())
            paint_decoration_underlines(context, visible, Point{.x = origin.x, .y = draw_y}, draw_y);
        // the mark rides under the provisional string, which is what a composition announces with (§8.3)
        if (has_marked_text())
            paint_mark_underline(context);
        // the caret is drawn only where a focused field shows one, because an unfocused field has no caret to show (§8.3)
        if (shows_caret())
            paint_caret(context);
        // the clip is restored, so nothing after the field paints clipped by it (§6.2)
        context.restore();
        // the bar paints in the gutter the measure reserved, which is what reports the offset (§8.2)
        paint_scrollbar(context);
    }

    TextInputRange TextField::selection_range() const {
        // the span is resolved first, because a collapsed selection is a caret at its own byte (§8.3)
        const std::size_t start = selection_start();
        // the document is addressed in utf16 units, so the first end is converted once (§8.3)
        const std::size_t location = utf16_offset_for_byte(m_value, start);
        // the length is the difference of the two converted ends, which is what an input method replaces (§8.3)
        const std::size_t length = utf16_offset_for_byte(m_value, selection_end()) - location;
        // the range travels whole, because the platform stores it as it is given (§8.3)
        return TextInputRange{.location = location, .length = length};
    }

    TextField::~TextField() {
        // the blink is ended before the field dies, because the engine holds a callback that calls into it (§7.3)
        stop_blink();
        // the menu is released before the field dies, because its rows hold callbacks into it (§5.1)
        m_menu_popup.destroy();
        // the live stack drops the entries and tells its observers, because the field no longer restores (§18)
        if (UndoStack* stack = live_undo_stack(); stack != nullptr && m_undo_owner != nullptr)
            stack->remove_owner(m_undo_owner);
        // a field with no live stack still revokes, because a folded group may hold a copied entry (§18)
        else if (m_undo_owner != nullptr)
            m_undo_owner->revoke();
    }

    bool TextField::caret_paints() const {
        // a hidden, disabled or read only field paints no caret, because it is not edited here (§8.3)
        if (disabled() || !visible() || m_read_only)
            return false;
        // a field with a selection shows the highlight rather than a bar (§8.3)
        if (has_selection())
            return false;
        // a caret belongs to the focused field of a key window, which is where editing happens (§8.3)
        return focused() && m_window_active;
    }

    bool TextField::shows_caret() const {
        // the caret shows only where the blink can paint, which is the state the tick reads (§8.3)
        if (!caret_paints())
            return false;
        // a blink that is in its hidden phase shows nothing this frame (§8.3)
        return m_caret_visible;
    }

    void TextField::set_focused(bool focused) {
        // the change is read before the base records it, because the base is what stores the flag (§8.3)
        const bool changed = Widget::focused() != focused;
        // the base records the focus and repaints the ring, which every widget does the same way (§8.3)
        Widget::set_focused(focused);
        // an unchanged focus changes nothing, because the caret is already in that state (§8.3)
        if (!changed)
            return;
        // losing the focus ends the blink and hides the caret, because nothing is editing any more (§8.3)
        if (!focused) {
            stop_blink();
            m_caret_visible = false;
            invalidate();
            return;
        }
        // taking the focus shows the caret at once while the window is key, because a late caret reads as absent (§8.3)
        m_caret_visible = m_window_active;
        // the blink starts on the engine the tree was handed, because time is its to advance (§7.3)
        start_blink();
        invalidate();
    }

    void TextField::set_window_active(bool active) {
        // an unchanged key status changes nothing, so the blink is left alone (§8.3)
        if (m_window_active == active)
            return;
        // the status is stored first, because the caret state reads it (§8.3)
        m_window_active = active;
        // losing key status ends the blink and hides the caret, because nothing is editing any more (§8.3)
        if (!active) {
            // the caret is read before the blink clears it, so only a visible one asks for a repaint (§6.1)
            const bool was_visible = m_caret_visible;
            // the blink ends with the key status, because no clock should run in an inactive window (§7.3)
            stop_blink();
            // the caret hides with the blink, because a window without key status shows none (§8.3)
            m_caret_visible = false;
            // a hidden caret leaves nothing to repaint, so an already hidden one asks for no frame (§6.1)
            if (was_visible)
                invalidate();
            return;
        }
        // an unfocused field has no caret to restore, because the focus owns it (§8.3)
        if (!focused())
            return;
        // the caret returns at once on activation, because one that appears a frame later reads as absent (§8.3)
        m_caret_visible = true;
        // the blink resumes on the engine the tree hands down, because the window is key again (§7.3)
        start_blink();
        // the restored caret is a visual change, so it asks for one frame (§6.1)
        invalidate();
    }

    void TextField::start_blink() {
        // the blink is stopped first, because a fresh phase owns the old handle (§7.3)
        stop_blink();
        // a window without key status shows no caret, so no clock runs until it returns (§8.3)
        if (!m_window_active)
            return;
        // a field with no engine has no clock to run against, so the caret stays solid (§7.3)
        AnimationEngine* engine = animation_engine();
        if (engine == nullptr)
            return;
        // the engine that issues the handle is remembered, because a later tree move may hand another one (§7.3)
        m_blink_engine = engine;
        // the blink toggles once per half-period for as long as the field holds the focus (§7.3)
        m_blink = engine->schedule_periodic(
            [this] {
                // each deadline flips the half, which is the whole of a caret blink (§8.3)
                m_caret_visible = !m_caret_visible;
                // a caret no state can paint leaves the frame alone, because only a visible bar changes one (§6.1)
                if (!caret_paints())
                    return true;
                // the field clips the bar, so only the visible part of it can change a pixel (§6.2)
                const Rect bar = caret_rect().intersect(bounds());
                // a caret scrolled out of the field changes nothing, so the tick asks for no frame (§6.1)
                if (bar.empty())
                    return true;
                // the bar is the only pixel the tick changes, so the frame is bounded to it (§6.1, §8.3)
                invalidate(bar);
                // the blink keeps running until the focus leaves, which cancel is for (§7.3)
                return true;
            },
            std::chrono::milliseconds(CARET_BLINK_MS));
    }

    void TextField::stop_blink() {
        // a field that never blinked holds no handle, so there is nothing to end (§7.3)
        if (m_blink == 0) {
            m_blink_engine = nullptr;
            return;
        }
        // the issuing engine is asked even after the tree dropped it, because the handle came from there (§7.3)
        if (m_blink_engine != nullptr)
            (void)m_blink_engine->cancel(m_blink);
        // the handle is spent, so the next blink schedules a fresh one (§7.3)
        m_blink = 0;
        m_blink_engine = nullptr;
    }

    void TextField::on_animation_engine_changed(AnimationEngine* engine) {
        // the old handle is cancelled through the engine that issued it, which is the only safe path (§7.3)
        stop_blink();
        // a focused field starts its blink again on the engine the tree just handed down (§7.3)
        if (engine != nullptr && focused())
            start_blink();
    }

    void TextField::restart_blink() {
        // the caret shows again while the window is key, because a move or an edit brings it back (§8.3)
        m_caret_visible = m_window_active;
        // a field that holds no focus is not blinking at all (§8.3)
        if (!focused())
            return;
        // the phase restarts, which is what makes typing hold the caret solid (§7.3)
        start_blink();
    }

    void TextField::paint_selection(RenderContext& context) {
        // an empty selection has no span to highlight, which is what collapse means (§8.3)
        if (!has_selection())
            return;
        // a run the engine did not shape has no x to read, so the highlight draws nothing (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return;
        // the span is resolved once, because every line reads the same pair (§8.3)
        const std::size_t span_start = selection_start();
        const std::size_t span_end = selection_end();
        // every line the span crosses contributes its own highlight, which is what a selection over lines is (§8.3)
        for (std::size_t index = 0; index < m_layout.run->lines().size(); index++) {
            // the band is the line's part of the span, which a line outside it answers empty (§9.1)
            const Rect band = selection_rect(index, span_start, span_end);
            // a line the span does not touch highlights nothing (§8.3)
            if (band.empty())
                continue;
            // the highlight is one rect over the covered span of the line (§6.2)
            context.draw_rect(band, {.fill = resolve(selection_colors(), m_selection_foreground)});
        }
    }

    void TextField::paint_line_numbers(RenderContext& context, const TextLayout& displayed, float draw_y) const {
        // a single line field or an unshaped column has no labels to record (§8.2, §9.1)
        if (!m_multiline || !m_line_numbers || m_line_number_layouts.empty())
            return;
        // a composition uses its own row map and labels until the input method commits (§8.3, §9.1)
        const bool composing = has_marked_text() && !m_marked_composed.empty() && m_marked_layout.run != nullptr && !m_marked_line_number_layouts.empty();
        const std::vector<TextLayout>& labels = composing ? m_marked_line_number_layouts : m_line_number_layouts;
        const float column_width = composing ? std::max(m_line_number_column_width, m_marked_line_number_column_width) : m_line_number_column_width;
        if (column_width <= 0.0f)
            return;
        const TextLayout& rows = composing ? m_marked_layout : (m_value.empty() && displayed.run != nullptr ? displayed : m_layout);
        // row byte offsets belong to whichever string produced the displayed run (§9.1)
        const std::string_view row_text = composing ? std::string_view(m_marked_composed) : std::string_view(m_value);
        // an empty field still has a first logical line, even when neither the value nor hint shaped a row (§8.2)
        if (rows.run == nullptr || rows.run->lines().empty()) {
            const TextLayout& label = labels.front();
            if (label.run == nullptr || label.run->lines().empty())
                return;
            // the label aligns to the field's resolved content position when no value row supplies a baseline (§8.2)
            const float top = aligned_top(label);
            // the label sits at the leading inset and ends at the number column's trailing edge (§8.2)
            const float x = bounds().x + metrics().text_field_padding + column_width - label.size.width;
            // the number uses its dedicated palette role, with the subdued field colour as the unthemed fallback (§6.1)
            context.draw_text(label, Point{.x = x, .y = top}, {.fill = resolve(line_number_colors(), m_placeholder_foreground)});
            return;
        }
        // the inset starts the number column, which the text origin follows after the reserved gap (§8.2)
        const float column_left = bounds().x + metrics().text_field_padding;
        // the active clip bounds number labels just as it bounds the text (§6.2)
        const Rect clip = context.clip();
        // the value's first row is logical line one, which later hard breaks advance (§8.2)
        std::size_t logical_line = 1;
        const std::vector<ShapedRun::Line>& rows_now = rows.run->lines();
        for (std::size_t index = 0; index < rows_now.size(); index++) {
            // the row is read once, because its byte start distinguishes a hard break from a wrap (§9.1)
            const ShapedRun::Line& row = rows_now[index];
            // a continuation row keeps its logical number, while a hard break opens the next one (§8.2)
            const bool starts_line = begins_logical_line(row_text, row.start_byte);
            if (index > 0 && starts_line)
                logical_line++;
            // a wrapped continuation has no duplicate label (§8.2)
            if (!starts_line || logical_line > labels.size())
                continue;
            // a label without a shaped glyph run has no text to draw (§9.1)
            const TextLayout& label = labels[logical_line - 1];
            if (label.run == nullptr || label.run->lines().empty())
                continue;
            // the label line carries its own baseline, which is aligned to the corresponding text row (§9.1)
            const ShapedRun::Line& label_row = label.run->lines().front();
            const float top = draw_y + row.origin.y - label_row.origin.y;
            // a label outside the clip records no visible pixels (§6.2)
            if (top + label.size.height < clip.y || top > clip.y + clip.height)
                continue;
            // the label is right aligned within the reserved number column (§8.2)
            const float x = column_left + column_width - label.size.width;
            // the label uses its dedicated palette role, independent of placeholder styling (§6.1)
            context.draw_text(label, Point{.x = x, .y = top}, {.fill = resolve(line_number_colors(), m_placeholder_foreground)});
        }
    }

    Rect TextField::selection_rect(std::size_t index, std::size_t span_start, std::size_t span_end) const {
        // a run without the line names nothing to paint, which a stale index can ask for (§9.1)
        if (m_layout.run == nullptr || index >= m_layout.run->lines().size())
            return Rect{};
        // the line is read for its own bytes, which is what the span clamps against (§9.1)
        const ShapedRun::Line& line = m_layout.run->lines()[index];
        // a line the span does not touch highlights nothing (§8.3)
        if (line.end_byte <= span_start || line.start_byte >= span_end)
            return Rect{};
        // the text origin carries the inset and optional line-number gutter (§8.2)
        const float origin_x = text_origin().x;
        // the highlight covers the span within the line, which the bytes of this line bound (§8.3)
        const std::size_t first = std::max(span_start, line.start_byte);
        // the highlight stops at the last byte the span reaches on this line (§8.3)
        const std::size_t last = std::min(span_end, line.end_byte);
        // the highlight covers every character the span intersects, which is what a mixed direction range needs (§9.2)
        const std::pair<float, float> extent = m_layout.run->span_extent(index, first, last);
        // the highlight starts at the first covered character's near edge, in visual order (§9.2)
        const float start_x = origin_x + line.origin.x + extent.first;
        // the highlight stops at the far edge of the last covered character (§9.2)
        const float end_x = origin_x + line.origin.x + extent.second;
        // the run hangs where the text paint places it, carried up by the scroll (§8.2)
        const float draw_y = content_top() - m_scroll_offset;
        // the line box ties the highlight to the ascent and descent the line was measured at (§9.1)
        const float top = draw_y + line.origin.y - line.ascent;
        // the highlight is one rect over the covered span of the line (§6.2)
        return Rect{.x = start_x, .y = top, .width = std::max(0.0f, end_x - start_x), .height = line.ascent + line.descent};
    }

    Rect TextField::selection_bounds(std::size_t span_start, std::size_t span_end) const {
        // a span with no bytes or a run without lines covers no pixel (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty() || span_start >= span_end)
            return Rect{};
        // the union starts empty, because no line has contributed a band yet (§6.1)
        Rect area{};
        // every line the span crosses contributes its own band, which the union bounds (§8.3)
        for (std::size_t index = 0; index < m_layout.run->lines().size(); index++) {
            // the band is the line's part of the span, which a line outside it answers empty (§9.1)
            const Rect band = selection_rect(index, span_start, span_end);
            // a line outside the span contributes no area (§8.3)
            if (band.empty())
                continue;
            // the union is the damage a change of this span can touch (§6.1)
            area = area.unioned(band);
        }
        // the paint is clipped to the plate, so the damage is clipped the same way (§6.2)
        return area.intersect(bounds());
    }

    void TextField::paint_caret(RenderContext& context) {
        // the rect the caret draws at is asked for as the only geometry, which is what an overlay reads too (§9.1)
        const Rect rect = caret_rect();
        // a caret of no extent draws nothing, which is what an unarranged field carries (§6.2)
        if (rect.empty())
            return;
        // the bar is one rect, because a caret is nothing but a bar (§6.2)
        context.draw_rect(rect, {.fill = resolve(caret_colors(), m_caret_foreground)});
    }

    bool TextField::hit_test(Point logical_point) const {
        // a hidden field is not a hit, because it draws nothing (§8.3)
        if (!visible())
            return false;
        // a disabled field is not a hit, because it refuses input (§8.3)
        if (disabled())
            return false;
        // the press must land inside the arranged bounds, with the far edge excluded so neighbours stay separate (§8.3)
        const Rect& b = bounds();
        const bool inside = logical_point.x >= b.x && logical_point.x < b.x + b.width && logical_point.y >= b.y && logical_point.y < b.y + b.height;
        // a press outside the plate falls through to whatever is behind the field (§8.3)
        return inside && !b.empty();
    }

    void TextField::dispatch_event(Event& event) {
        // a hidden field takes no event at all, because it draws nothing to aim at (§8.3)
        if (!visible())
            return;
        // the transitions run first, so the hover and press flags mean the same thing they mean elsewhere (§8.3)
        handle_hover_transitions(event);
        // a disabled field takes no key and no press, because it refuses everything (§18.7)
        if (disabled())
            return;
        // the wheel moves the viewport the field keeps, which is what lets it scroll without a container (§8.3)
        if (event.kind == EventKind::Wheel) {
            // a single line field has no range, so the wheel belongs to whatever encloses it (§8.3)
            if (!m_multiline)
                return;
            // the policy is the themed distance one notch moves, which every scrollable widget shares (§8.3)
            const float line = theme() != nullptr ? theme()->metrics().scroll_line_extent : SCROLL_LINE_EXTENT;
            // a positive wheel turns toward the start, so it subtracts from the offset (§8.3)
            event.handled = scroll_by(-event.scroll * wheel_scale(event, line));
            return;
        }
        // the keyboard edits come through the key kind, which the focused walk delivers (§8.3)
        if (event.kind == EventKind::KeyDown) {
            // a shift arrow is a selection extension, which the plain caret keys do not collapse (§8.3)
            if (event.modifiers.shift && !event.modifiers.control && !event.modifiers.option && !event.modifiers.command && (event.key == Key::ArrowLeft || event.key == Key::ArrowRight || event.key == Key::Home || event.key == Key::End || event.key == Key::ArrowUp || event.key == Key::ArrowDown)) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // the caret is the active end, which stays where it is while the anchor holds (§8.3)
                if (event.key == Key::ArrowLeft)
                    extend_caret(step_backward_byte(m_caret));
                else if (event.key == Key::ArrowRight)
                    extend_caret(step_forward_byte(m_caret));
                else if (event.key == Key::ArrowUp)
                    extend_caret(step_up_byte(m_caret));
                else if (event.key == Key::ArrowDown)
                    extend_caret(step_down_byte(m_caret));
                else if (event.key == Key::Home)
                    extend_caret(line_start_byte(m_caret));
                else
                    extend_caret(line_end_byte(m_caret));
                return;
            }
            // the clipboard and undo keys are the bindings a field answers when no shortcut took them (§18.5, §18)
            if (!event.modifiers.none()) {
                // an option chord is platform text, which no editing binding claims (§18.5)
                if (event.modifiers.option || (!event.modifiers.control && !event.modifiers.command))
                    return;
                // the document keys reach the ends of the value, which the line keys cannot (§8.3)
                if (event.key == Key::Home || event.key == Key::End) {
                    // the event is claimed, because the caret reaches a place the line keys do not (§8.3)
                    event.handled = true;
                    // the destination is the edge the key names, which is the whole value (§8.3)
                    const std::size_t destination = event.key == Key::Home ? 0 : m_value.size();
                    // a shift chord extends to the edge, while a plain chord places the caret (§8.3)
                    if (event.modifiers.shift)
                        extend_caret(destination);
                    else
                        set_caret(destination);
                    return;
                }
                // the copy key copies whatever the field holds, which a read only field still answers (§8.3)
                if (event.key == Key::C) {
                    event.handled = true;
                    copy();
                    return;
                }
                // the cut key removes what it copies, which a read only field refuses
                if (event.key == Key::X && !m_read_only) {
                    event.handled = true;
                    cut();
                    return;
                }
                // the paste key substitutes the clipboard, which a read only field refuses (§8.3)
                if (event.key == Key::V && !m_read_only) {
                    event.handled = true;
                    paste();
                    return;
                }
                // the select all key spans the value, which a read only field still answers (§8.3)
                if (event.key == Key::A) {
                    event.handled = true;
                    select_all();
                    return;
                }
                // the undo key reverses one edit, which a field with no live stack declines (§18)
                if (event.key == Key::Z && live_undo_stack() != nullptr) {
                    event.handled = true;
                    if (event.modifiers.shift)
                        redo();
                    else
                        undo();
                    return;
                }
                // the return chord is the explicit commit of a multi line field, which plain return is not (§8)
                if (event.key == Key::Return && m_multiline) {
                    // the event is claimed, so no ancestor reacts to the same key (§8.3)
                    event.handled = true;
                    // the handler runs only when one was installed, because a bare field commits to nothing (§8)
                    if (m_on_commit)
                        m_on_commit(m_value);
                    return;
                }
                // any other chord belongs to the application, so the field refuses to claim it (§18.5)
                return;
            }
            // the caret keys are the arrows, the home and the end, which a read only field still moves (§8.3)
            if (event.key == Key::ArrowLeft) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // a selection collapses to its nearer end, which is what a plain arrow does to it (§8.3)
                if (has_selection()) {
                    set_caret(selection_start());
                    return;
                }
                // the caret steps back over one character, which the line map crosses (§9.1)
                set_caret(step_backward_byte(m_caret));
                return;
            }
            if (event.key == Key::ArrowRight) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // a selection collapses to its nearer end, which is what a plain arrow does to it (§8.3)
                if (has_selection()) {
                    set_caret(selection_end());
                    return;
                }
                // the caret steps forward over one character, which the line map crosses (§9.1)
                set_caret(step_forward_byte(m_caret));
                return;
            }
            // the up key moves the caret one line above, which a multi line field answers (§8.3)
            if (event.key == Key::ArrowUp && m_multiline) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // the move collapses at the byte above, which the column goal is searched at (§8.3)
                const std::size_t next = step_up_byte(std::min(m_caret, m_value.size()));
                if (next != std::min(m_caret, m_value.size())) {
                    m_caret = next;
                    m_anchor = next;
                    // the viewport follows the caret, so a move onto a hidden line scrolls it on screen (§8.3)
                    ensure_caret_visible();
                    invalidate();
                }
                return;
            }
            // the down key moves the caret one line below, which a multi line field answers (§8.3)
            if (event.key == Key::ArrowDown && m_multiline) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // the move collapses at the byte below, which the column goal is searched at (§8.3)
                const std::size_t next = step_down_byte(std::min(m_caret, m_value.size()));
                if (next != std::min(m_caret, m_value.size())) {
                    m_caret = next;
                    m_anchor = next;
                    // the viewport follows the caret, so a move onto a hidden line scrolls it on screen (§8.3)
                    ensure_caret_visible();
                    invalidate();
                }
                return;
            }
            // the paging keys move the caret a page and carry the run with it, which is what a document expects (§8.3)
            if ((event.key == Key::PageDown || event.key == Key::PageUp) && m_multiline) {
                // the column the page keeps is the one the caret holds, which is what a repeated page reuses (§8.3)
                m_goal_x = caret_goal_x();
                // the page names the byte it reaches and how far the run moves with it (§8.3)
                const std::pair<std::size_t, float> page = page_target(event.key == Key::PageDown);
                // the caret moves only when the page reached a new byte, which is what an end does not (§8.3)
                const bool caret_moved = page.first != std::min(m_caret, m_value.size());
                // the run moves by the distance the page named, which the clamp bounds at the ends (§8.3)
                const bool offset_moved = move_offset(m_scroll_offset + page.second);
                // a page that reached nothing leaves the key, so an enclosing viewport takes it (§8.3)
                if (!caret_moved && !offset_moved)
                    return;
                // the event is claimed, because the page moved the caret or the run (§8.3)
                event.handled = true;
                // a page move collapses the selection, because the caret lands on a new byte (§8.3)
                m_caret = page.first;
                m_anchor = page.first;
                // the caret comes back into view, because a page is a move like any other (§8.3)
                ensure_caret_visible();
                // a page move is visual only, because the value did not change (§6.1)
                invalidate();
                return;
            }
            // the home key puts the caret where its own line begins, which a read only field still moves (§8.3)
            if (event.key == Key::Home) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                set_caret(line_start_byte(m_caret));
                return;
            }
            // the end key puts the caret where its own line ends, which a read only field still moves (§8.3)
            if (event.key == Key::End) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                set_caret(line_end_byte(m_caret));
                return;
            }
            // the return key is the explicit commit, which is what a form field is finalised by (§8)
            if (event.key == Key::Return) {
                // a read only multi line field takes no break, because a break is an edit (§8.3)
                if (m_multiline && m_read_only)
                    return;
                // a multi line field inserts the break the line count needs, which claims the key (§8)
                if (m_multiline) {
                    // the event is claimed, because the break is the edit the key asked for (§8.3)
                    event.handled = true;
                    // the break replaces the selection when one is active, and splits at the caret when none is (§8.3)
                    const std::size_t start = has_selection() ? selection_start() : m_caret;
                    const std::size_t end = has_selection() ? selection_end() : m_caret;
                    // the break is one edit, which records as one step (§18)
                    replace_range(start, end, "\n");
                    return;
                }
                // the handler runs only when one was installed, because a bare field commits to nothing (§8)
                if (m_on_commit)
                    m_on_commit(m_value);
                // a single line field commits but leaves the key, so a dialog default can follow (§8.3)
                return;
            }
            // a read only field still moves its caret and still commits, but it refuses every edit (§8.3)
            if (m_read_only)
                return;
            // the backspace key removes the selection when one is active, or one character (§8.3)
            if (event.key == Key::Backspace) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // a selection removes whole, which is what backspacing a span means (§8.3)
                if (has_selection()) {
                    remove_range(selection_start(), selection_end());
                    return;
                }
                // the removal is over the character or the break the step lands before (§9.1)
                const std::size_t step = step_backward_byte(m_caret);
                remove_range(step, m_caret);
                return;
            }
            // the delete key removes the selection when one is active, or one character (§8.3)
            if (event.key == Key::Delete) {
                // the event is claimed, so no ancestor reacts to the same key (§8.3)
                event.handled = true;
                // a selection removes whole, which is what deleting a span means (§8.3)
                if (has_selection()) {
                    remove_range(selection_start(), selection_end());
                    return;
                }
                // the removal is over the character or the break the step lands after (§9.1)
                const std::size_t step = std::min(step_forward_byte(m_caret), m_value.size());
                remove_range(m_caret, step);
                return;
            }
            // any other key belongs to the text channel, so the field refuses to claim it (§8.3)
            return;
        }
        // the committed text replaces the run at the caret, or the selection it lands over (§8.3)
        if (event.kind == EventKind::TextInput) {
            // a read only field takes no commit, because it refuses every edit (§8.3)
            if (m_read_only)
                return;
            // an empty commit inserts nothing, which is not an edit to answer (§8.3)
            if (event.text.empty())
                return;
            // a commit that carries a control code names a key rather than text, which no field holds (§8.3)
            if (holds_control_code(event.text))
                return;
            // the event is claimed, so no ancestor reacts to the same text (§8.3)
            event.handled = true;
            // a replacement range an input method asked for wins, because reconversion names the span it means (§8.3)
            const std::pair<std::size_t, std::size_t> asked = replacement_span(event.replacement);
            // the insertion spans the range the input system asked for, else the selection, else the caret (§8.3)
            const std::size_t start = asked.first;
            // the span ends where the range ends, which a collapsed range shares with its start (§8.3)
            const std::size_t end = asked.second;
            // the commit resolves the mark, because the provisional string never entered the value (§8.3)
            m_marked.clear();
            m_marked_composed.clear();
            m_marked_line_number_layouts.clear();
            m_marked_line_number_column_width = 0.0f;
            m_marked_layout = TextLayout{};
            // the replacement is one edit, which signals once (§8)
            replace_range(start, end, event.text);
            return;
        }
        // the marked text a composition holds shows at the caret, which the value keeps holding (§8.3)
        if (event.kind == EventKind::Composing) {
            // a read only field takes no composition, because it refuses every edit (§8.3)
            if (m_read_only)
                return;
            // the event is claimed, so no ancestor reacts to the same mark (§8.3)
            event.handled = true;
            // the old width is compared with the provisional column after its labels are shaped (§8.2)
            const float previous_gutter_width = line_number_gutter_width();
            // the mark replaces the held one, which an empty one renounces (§8.3)
            m_marked = event.text;
            // the display run is what the composed text measures as one (§9.1)
            if (m_text_engine != nullptr) {
                // the composed string is the value with the mark over the span the commit replaces (§8.3)
                const std::pair<std::size_t, std::size_t> asked = replacement_span(event.replacement);
                // the span the mark replaces is the one the commit will replace, which the two must agree on (§8.3)
                const std::size_t span_start = asked.first;
                // the span ends where the range ends (§8.3)
                const std::size_t span_end = asked.second;
                // the value before the span, which the mark follows (§8.3)
                std::string composed = m_value.substr(0, span_start);
                // the value after the span, which the mark precedes (§8.3)
                composed.append(m_value, span_end, std::string::npos);
                // the mark sits where the replaced span stood, which is what an insertion method does (§8.3)
                composed.insert(span_start, m_marked);
                // the mark run shapes at the ceiling the value used, so it wraps the same way (§9.1)
                m_marked_layout = m_text_engine->measure(composed, m_measure_width, m_font_size, m_font_spec, text_direction_for(reading_direction()));
                // a composed string ending in a hard break also owns its final empty row (§8.2)
                complete_trailing_line(m_marked_layout, composed);
                // a non-empty mark gets labels for every provisional logical line (§8.2)
                if (!m_marked.empty())
                    refresh_marked_line_number_layouts(composed);
                else {
                    // a cleared mark releases its temporary label cache (§8.3)
                    m_marked_line_number_layouts.clear();
                    // a cleared mark leaves no temporary column extent (§8.2)
                    m_marked_line_number_column_width = 0.0f;
                }
                // the row map must read the same bytes the composed layout shaped (§9.1)
                m_marked_composed = std::move(composed);
            }
            else {
                // no engine means no display run, which is what an unmeasurable mark is (§9.1)
                m_marked_layout = TextLayout{};
                // an unmeasurable mark has no label rows to resolve (§9.1)
                m_marked_line_number_layouts.clear();
                m_marked_line_number_column_width = 0.0f;
                m_marked_composed.clear();
            }
            // a changed temporary extent reflows the mark and the value together (§8.2)
            if (line_number_gutter_width() != previous_gutter_width)
                invalidate_layout();
            else
                invalidate();
            return;
        }
        // a press inside the plate puts the caret on the byte it lands over (§8.3, §9.1)
        if (event.kind == EventKind::PointerDown) {
            // only the primary button places the caret, because the others are their own gesture (§8.3)
            if (event.button != PointerButton::Left)
                return;
            // a press outside the plate belongs to whatever is behind it (§8.3)
            if (!hit_test(event.position))
                return;
            // a press on the reserved gutter belongs to the bar, so it never places a caret (§8.3)
            if (bar_reserved() && event.position.x >= bounds().x + bounds().width - drawn_bar_extent()) {
                // a press on the thumb starts the drag that maps travel onto the offset (§8.3)
                const Rect thumb = thumb_rect();
                if (scrollbar_visible() && event.position.y >= thumb.y && event.position.y < thumb.y + thumb.height) {
                    // the event is claimed, because the drag it starts owns the pointer (§8.3)
                    event.handled = true;
                    // the drag is alive, which the following moves steer (§8.3)
                    m_dragging_thumb = true;
                    // the pointer position is the origin the drag measures against (§8.3)
                    m_drag_origin = event.position;
                    // the offset is the other half of that measurement, so the thumb does not jump (§8.3)
                    m_drag_origin_offset = m_scroll_offset;
                }
                // a press that missed the thumb is left to whatever encloses the field (§8.3)
                return;
            }
            // the event is claimed, so no ancestor reacts to the same press (§8.3)
            event.handled = true;
            // the press starts a drag, which a release ends (§8.3)
            m_dragging = true;
            // the caret reads a press only over a run the engine drew, which an empty value keeps at the start (§9.1)
            if (m_layout.run == nullptr || m_layout.run->lines().empty() || m_value.empty()) {
                set_caret(0);
                return;
            }
            // the press is resolved against the row it landed on, because a multi line field has more than one (§9.1)
            const std::size_t byte = byte_at_point(event.position);
            // a triple click covers the line, as does a double click on a break (§8.3)
            if (event.click_count >= 3 || (event.click_count >= 2 && is_line_break_byte(byte))) {
                select_line_at(byte, event.modifiers.shift);
                return;
            }
            // a double click selects the word under the pointer, which is the gesture this field now owns (§8.3)
            if (event.click_count >= 2) {
                select_word_at(byte, event.modifiers.shift);
                return;
            }
            // a shift press extends the selection, while a plain press places the caret (§8.3)
            if (event.modifiers.shift)
                extend_caret(byte);
            else
                set_caret(byte);
            return;
        }
        // a move that continues a thumb drag steers the offset, which is what dragging the bar means (§8.3)
        if (event.kind == EventKind::PointerMove && m_dragging_thumb) {
            // the event is claimed, so no ancestor reacts to the same move (§8.3)
            event.handled = true;
            // the travel the pointer covered becomes the offset, because the bar maps one onto the other (§8.3)
            drag_thumb_to(event.position);
            return;
        }
        // a move while a press drag is alive extends the selection, which is what dragging means (§8.3)
        if (event.kind == EventKind::PointerMove && m_dragging) {
            // a move over a run the engine did not shape extends nothing, which an empty value gives (§9.1)
            if (m_layout.run == nullptr || m_layout.run->lines().empty() || m_value.empty())
                return;
            // a pointer past an edge scrolls the content, so a drag can reach a line outside the viewport (§8.3)
            autoscroll_for_drag(event.position);
            // the move is resolved against the row it landed on, which is what a drag across rows means (§9.1)
            extend_caret(byte_at_point(event.position));
            return;
        }
        // a cancel ends a thumb drag without a release, which leaves the offset where the drag put it (§8.3)
        if (event.kind == EventKind::PointerCancel && m_dragging_thumb) {
            // the drag ends with the cancel, so the next press starts a fresh one (§8.3)
            m_dragging_thumb = false;
            // the event is claimed, because the press that started the drag claimed it too (§8.3)
            event.handled = true;
            return;
        }
        // a cancel ends a selection drag, which leaves the selection where the last move put it (§8.3)
        if (event.kind == EventKind::PointerCancel && m_dragging) {
            // the drag is over, which the next press restarts (§8.3)
            m_dragging = false;
            return;
        }
        // a release ends a thumb drag, which leaves the offset where the drag put it (§8.3)
        if (event.kind == EventKind::PointerUp && m_dragging_thumb) {
            // the drag ends with the release, so the next press starts a fresh one (§8.3)
            m_dragging_thumb = false;
            // the event is claimed, because the press that started the drag claimed it too (§8.3)
            event.handled = true;
            return;
        }
        // a release ends the drag, whether or not it landed over the plate (§8.3)
        if (event.kind == EventKind::PointerUp) {
            // the drag is over, which the next press restarts (§8.3)
            m_dragging = false;
            // a release is not claimed, because the capture that carried it is dropped either way (§8.3)
        }
        // every other event belongs to a parent, so the field does not claim it (§8.3)
    }

    SemanticNode TextField::semantic_node() const {
        // the role is a text field, because the control edits text (§10.1)
        SemanticNode node{SemanticRole::TextField};
        // the author assigned id travels with the node, because automation selects by it and by nothing else (AD-11)
        node.set_explicit_id(identity().explicit_id);
        // the accessible name is the identity, because a field is named by its label, not its content (§10.1, AD-11)
        node.set_name(identity().explicit_id);
        // the value is what the node edits, which is the text the field carries (§10.1)
        node.set_value(m_value);
        // the selection travels beside the value, because a client reads the edited range the same way (§10.1)
        node.set_selection(selection_start(), selection_end());
        // the bounds travel with the node, because an adapter places the announcement where it was drawn (§10.1)
        node.set_bounds(bounds());
        // the focus flag is part of the announced state, so an adapter can follow the caret (§10.1)
        node.set_focused(focused());
        // the states are written directly, which is what a freshly built node is (§10.1)
        node.mutable_states().disabled = disabled();
        // the read only state travels beside disabled, because the two refuse different things (§10.1)
        node.set_read_only(m_read_only);
        // the multi line state travels beside the value, because a reader announces a document (§10.1)
        node.set_multiline(m_multiline);
        // the value write is the text a client typed, which replaces the whole value through the edit path (§10.1, §10.2)
        node.set_value_action([this](std::string_view text, SemanticValueState& written) {
            // the field refuses the write while it is read only or disabled, which the node already announces (§10.1)
            TextField* field = mutable_owner(this);
            if (field->m_read_only || field->disabled())
                return false;
            // the whole value is replaced, because a set value means the text a client wrote (§10.2)
            field->replace_range(0, field->m_value.size(), text);
            // the state the control now holds is what the publication follows, not the text it was asked for (§10.2)
            written.value = field->m_value;
            written.selection_start = field->selection_start();
            written.selection_end = field->selection_end();
            return true;
        });
        // the select all action is the selection a reader can ask for, which the keyboard reaches the same way (§10.1)
        (void)node.add_action("select_all", [this] {
            // the action body carries no read only guard, because the state belongs to the node it belongs to (§10.1)
            mutable_owner(this)->select_all();
        });
        // the caret movements are the four moves a reader drives, which are the keys that make them (§10.1)
        (void)node.add_action("move_caret_left", [this] {
            // the action steps the caret the way the left key does, across lines included (§10.1, §8.3)
            mutable_owner(this)->set_caret(step_backward_byte(std::min(m_caret, m_value.size())));
        });
        (void)node.add_action("move_caret_right", [this] {
            // the action steps the caret the way the right key does, across lines included (§10.1, §8.3)
            mutable_owner(this)->set_caret(step_forward_byte(std::min(m_caret, m_value.size())));
        });
        (void)node.add_action("move_caret_up", [this] {
            // the action climbs a line the way the up key does, keeping the column goal (§10.1, §8.3)
            mutable_owner(this)->set_caret(step_up_byte(std::min(m_caret, m_value.size())));
        });
        (void)node.add_action("move_caret_down", [this] {
            // the action descends a line the way the down key does, keeping the column goal (§10.1, §8.3)
            mutable_owner(this)->set_caret(step_down_byte(std::min(m_caret, m_value.size())));
        });
        // a document that overflows is scrollable by a reader, which is what the wheel does for a pointer (§10.1)
        if (m_multiline && !disabled()) {
            // the down action moves the view one line, which is the notch a screen reader sends (§10.1)
            (void)node.add_action("scroll_down", [this] {
                // the metric comes from the theme the field resolved, which is the one the wheel reads (§8.3)
                TextField* field = mutable_owner(this);
                const float line = field->theme() != nullptr ? field->theme()->metrics().scroll_line_extent : SCROLL_LINE_EXTENT;
                field->scroll_by(line);
            });
            // the up action moves the view the other way, which completes the pair a client expects (§10.1)
            (void)node.add_action("scroll_up", [this] {
                // the metric comes from the theme the field resolved, which is the one the wheel reads (§8.3)
                TextField* field = mutable_owner(this);
                const float line = field->theme() != nullptr ? field->theme()->metrics().scroll_line_extent : SCROLL_LINE_EXTENT;
                field->scroll_by(-line);
            });
        }
        return node;
    }

    void TextField::set_value(std::string value) {
        // a single line field strips the breaks it was handed, because it edits one line (§8.3)
        value = strip_line_breaks(std::move(value));
        // an unchanged value changes nothing, because the field looks and reads the same (§9.1)
        if (m_value == value)
            return;
        // an appended value reuses the shaped prefix, because a growing log only shapes its new tail (§9.1)
        if (append_layout(value)) {
            // the appended text becomes the value the caret and the paint read (§8.3)
            m_value = std::move(value);
            // the caret cannot live past the value, so it is pulled back before anything else reads it (§8.3)
            m_caret = std::min(m_caret, m_value.size());
            // the selection collapses with the value, because a stale span is no selection at all (§8.3)
            m_anchor = m_caret;
            // a policy that follows the end owns the viewport, so a programmatic write does not chase the caret (§8.2)
            if (!m_follow_end)
                ensure_caret_visible();
            return;
        }
        // the value is stored first, so the invalidation walks a field that already shows the new value (§6.1)
        m_value = std::move(value);
        // the caret cannot live past the value, so it is pulled back before anything else reads it (§8.3)
        m_caret = std::min(m_caret, m_value.size());
        // the selection collapses with the value, because a stale span is no selection at all (§8.3)
        m_anchor = m_caret;
        // a new value has a new run, so the layout passes must run again (§8.2, §9.1)
        remeasure();
        // a policy that follows the end owns the viewport, so a programmatic write does not chase the caret (§8.2)
        if (!m_follow_end)
            ensure_caret_visible();
    }

    const std::string& TextField::value() const {
        // the edited text is what the semantic node publishes and what a handler reads (§8)
        return m_value;
    }

    void TextField::set_placeholder(std::string placeholder) {
        // an unchanged hint changes nothing, because the field looks the same (§9.1)
        if (m_placeholder == placeholder)
            return;
        // the hint is stored first, so the invalidation walks a field that already knows it (§6.1)
        m_placeholder = std::move(placeholder);
        // a new hint has a run of its own, so the layout passes must run again (§8.2, §9.1)
        remeasure();
    }

    const std::string& TextField::placeholder() const {
        // the hint is what an empty field draws (§8)
        return m_placeholder;
    }

    void TextField::set_read_only(bool read_only) {
        // an unchanged state changes nothing, because the field answers the same (§8.3)
        if (m_read_only == read_only)
            return;
        // the state is stored first, so unbinding a command later restores what the form declared (§18.7)
        m_read_only = read_only;
        // a read only field shows no caret and paints its disabled text, so the frame changes (§6.1)
        invalidate();
    }

    bool TextField::read_only() const {
        // the state is what the edits and the paint refuse on (§8.3)
        return m_read_only;
    }

    void TextField::set_disabled(bool disabled) {
        // an unchanged state redraws nothing, because the field looks the same (§6.1)
        if (m_disabled == disabled)
            return;
        // a field that refuses input also closes the menu it opened (§5.1)
        if (disabled)
            close_context_menu();
        // the state is stored first, so unbinding a command later restores what the form declared (§18.7)
        m_disabled = disabled;
        // a bound command owns the state, so the imperative write is recorded and not applied (§18.7)
        if (command() != nullptr)
            return;
        // the focus ring and the hit test read the state, so the frame changes (§8.3)
        invalidate();
    }

    bool TextField::disabled() const {
        // a bound command is the single answer, which is what three consumers reading one object means (§18.7)
        if (command() != nullptr)
            return !command()->state().enabled;
        // without a command the state is what the hit test and the dispatch both refuse on (§8.3)
        return m_disabled;
    }

    void TextField::set_visible(bool visible) {
        // a hidden field closes its menu first, because the trigger left the frame (§5.1)
        if (!visible)
            close_context_menu();
        // the base stores the flag and invalidates the frame, which every widget shares (§6.1)
        Widget::set_visible(visible);
    }

    void TextField::set_context_menu_builder(std::function<void(Menu&)> builder) {
        // the generated body is stored, because it evaluates current state at each open (§8.3)
        m_context_menu_builder = std::move(builder);
    }

    bool TextField::request_context_menu(Point logical_point) {
        // an authored handler owns the request before the built-in menu is considered (§8.3)
        if (UiNode::request_context_menu(logical_point))
            return true;
        // a hidden, disabled, unarranged or composing field has no menu to present (§8.3)
        if (disabled() || !visible_in_tree() || bounds().empty() || m_text_engine == nullptr || has_marked_text())
            return false;
        // the point must land on the field, because a request outside it belongs to another control (§8.3)
        if (!hit_test(logical_point))
            return false;
        // the built-in request is consumed even when the menu turns out empty, so it cannot bubble (§8.3)
        open_context_menu(Point{.x = logical_point.x - bounds().x, .y = logical_point.y - bounds().y});
        return true;
    }

    void TextField::open_context_menu(Point local_point) {
        // a field without an engine cannot build a menu, because the rows need the reactive runtime (§7.2)
        BindingEngine* const binding = engine();
        if (binding == nullptr || m_text_engine == nullptr)
            return;
        // the menu is opened fresh at the point, and the helper owns its lifecycle (§5.1)
        (void)m_menu_popup.open(*this, *binding, *m_text_engine, local_point, theme(), [this](Menu& menu) { build_context_menu(menu); }, [this] { invalidate(); });
    }

    void TextField::close_context_menu() {
        // the helper hides the surface without destroying it, which the next open or teardown releases (§5.1)
        m_menu_popup.close();
    }

    void TextField::build_context_menu(Menu& menu) {
        // a generated declaration owns the whole menu, including its standard group (§8.3)
        if (m_context_menu_builder) {
            m_context_menu_builder(menu);
            return;
        }
        // a field with no declaration shows the framework editing group on its own (§8.3)
        append_standard_context_menu(menu);
    }

    void TextField::append_standard_context_menu(Menu& menu) {
        // the live stack decides whether history exists, because a destroyed stack cannot answer (§8.3)
        UndoStack* const stack = live_undo_stack();
        // history rows are omitted when no stack is bound, which is the native menu shape (§8.3)
        if (stack != nullptr) {
            // the undo row runs the same method the chord does, so one undo path exists (§8.3)
            MenuItem& undo_item = menu.add_item(i18n::translate("Undo"), "standard_undo");
            undo_item.set_disabled(!stack->can_undo());
            undo_item.set_on_activate([this] { undo(); });
            // the redo row is the pair member and follows the same stack (§8.3)
            MenuItem& redo_item = menu.add_item(i18n::translate("Redo"), "standard_redo");
            redo_item.set_disabled(!stack->can_redo());
            redo_item.set_on_activate([this] { redo(); });
            // the rule separates history from the clipboard group (§8.2)
            menu.add_separator();
        }
        // the clipboard is resolved once, because readiness and content decide four rows (§3.5)
        Clipboard* const surface = clipboard();
        const bool clipboard_ready = surface != nullptr && surface->ready();
        const bool selection = has_selection();
        // cut removes the selection, so it needs an editable field and a live clipboard (§8.3)
        MenuItem& cut_item = menu.add_item(i18n::translate("Cut"), "standard_cut");
        cut_item.set_disabled(m_read_only || !selection || !clipboard_ready);
        cut_item.set_on_activate([this] { cut(); });
        // copy keeps the selection, which a read only field still answers (§8.3)
        MenuItem& copy_item = menu.add_item(i18n::translate("Copy"), "standard_copy");
        copy_item.set_disabled(!selection || !clipboard_ready);
        copy_item.set_on_activate([this] { copy(); });
        // paste needs an editable field and a clipboard that carries text (§3.5, §8.3)
        MenuItem& paste_item = menu.add_item(i18n::translate("Paste"), "standard_paste");
        paste_item.set_disabled(m_read_only || !clipboard_ready || !surface->has_text());
        paste_item.set_on_activate([this] { paste(); });
        // the rule separates the clipboard group from the selection group (§8.2)
        menu.add_separator();
        // select all needs a value, because an empty field has no span to select (§8.3)
        MenuItem& select_item = menu.add_item(i18n::translate("Select All"), "standard_select_all");
        select_item.set_disabled(m_value.empty());
        select_item.set_on_activate([this] { select_all(); });
    }

    void TextField::set_multiline(bool multiline) {
        // an unchanged mode remeasures nothing, because the runs and the plate are the same (§8.2)
        if (m_multiline == multiline)
            return;
        // the mode is stored first, so the layout pass sees a field that already wraps (§6.1)
        m_multiline = multiline;
        // a new run shape remeasures, because the plate may grow past its single line (§8.2, §9.1)
        remeasure();
        // a field that follows its end starts on the last line as soon as the mode opens a range (§8.2)
        if (multiline && m_follow_end)
            (void)move_offset(maximum_scroll_offset());
    }

    bool TextField::multiline() const {
        // the mode is what the caret lines and the return key answer (§8.3)
        return m_multiline;
    }

    void TextField::set_line_numbers(bool line_numbers) {
        // an unchanged option needs no new layout or frame (§8.2)
        if (m_line_numbers == line_numbers)
            return;
        // the option is stored first, so the measure pass sees the requested gutter (§8.2)
        m_line_numbers = line_numbers;
        // the number column changes the available wrap width and the paint (§8.2)
        remeasure();
    }

    bool TextField::line_numbers() const {
        // the getter reports the authored option, even while the field is single-line (§8.2)
        return m_line_numbers;
    }

    void TextField::set_content_align(Align align) {
        // an unchanged alignment redraws nothing, because the run hangs where it hung (§6.1)
        if (m_content_align == align)
            return;
        // the alignment is stored first, so the invalidation walks a field that already places its run (§6.1)
        m_content_align = align;
        // the run moved inside the plate without being reshaped, so the next frame is requested (§6.1)
        invalidate();
    }

    Align TextField::content_align() const {
        // the authored value is what an inspector reads back, and inherit means the mode decides (§8.2)
        return m_content_align;
    }

    void TextField::set_font_size(float font_size) {
        // an unchanged size remeasures nothing, because the metrics did not change (§9.1)
        if (m_font_size == font_size)
            return;
        // the size is stored first, so the invalidation walks a field that already knows its metrics (§9.1)
        m_font_size = font_size;
        // the cached labels use the old size, so the next measure reshapes them (§9.1)
        m_line_number_layouts.clear();
        m_line_number_column_width = 0.0f;
        // a size change resizes both runs, so the layout passes must run again (§8.2, §9.1)
        remeasure();
    }

    float TextField::font_size() const {
        // the size is what the runs were last measured at (§9.1)
        return m_font_size;
    }

    void TextField::set_font_family(std::string family) {
        // the family is stored, because the next measure resolves the face through it (§9.1, AD-34)
        m_font_spec.family = std::move(family);
        // the cached labels use the old face, so the next measure reshapes them (§9.1)
        m_line_number_layouts.clear();
        m_line_number_column_width = 0.0f;
        // a family change may resize both runs, so the layout passes must run again (§8.2, §9.1)
        remeasure();
    }

    void TextField::set_font_weight(FontWeight weight) {
        // the weight is stored, because the next measure resolves the face through it (§9.1, AD-34)
        m_font_spec.weight = weight;
        // the cached labels use the old weight, so the next measure reshapes them (§9.1)
        m_line_number_layouts.clear();
        m_line_number_column_width = 0.0f;
        // a weight change may resize both runs, so the layout passes must run again (§8.2, §9.1)
        remeasure();
    }

    void TextField::set_font_fallback(std::vector<std::string> fallback) {
        // the fallback chain is stored, because the next measure resolves the face through it (§9.1, AD-34)
        m_font_spec.fallback = std::move(fallback);
        // the cached labels use the old fallback, so the next measure reshapes them (§9.1)
        m_line_number_layouts.clear();
        m_line_number_column_width = 0.0f;
        // a fallback change may resize both runs, so the layout passes must run again (§8.2, §9.1)
        remeasure();
    }

    void TextField::set_caret(std::size_t byte) {
        // an offset past the value clamps to its end, because there is no character to stand at (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // an unchanged pair draws nothing new, because the paint is the same (§6.1)
        if (m_caret == clamped && m_anchor == clamped)
            return;
        // the old highlight is read before the state moves, because it is what the collapse erases (§6.1)
        const Rect old_selection = selection_bounds(selection_start(), selection_end());
        // the old caret bar joins it, because the bar moves with the state (§6.1)
        const Rect old_caret = caret_rect().intersect(bounds());
        // the offset is remembered, because a caret follow that scrolls shifts every line (§8.2)
        const float old_scroll = m_scroll_offset;
        // the offset is stored first, so the invalidation walks a field that already places the caret (§6.1)
        m_caret = clamped;
        // a placement dissolves the selection, because the anchor follows the caret to it (§8.3)
        m_anchor = clamped;
        // a placement also aims the column at the byte's own x, which is what a vertical move keeps (§8.3)
        m_goal_x = caret_goal_x();
        // the caret comes back into view, which is what every move does on every platform (§8.3)
        restart_blink();
        // the viewport follows the caret, so a move into a hidden line scrolls it on screen (§8.3)
        ensure_caret_visible();
        // a scrolled viewport repaints every line, because the whole run moved under the clip (§6.1, §8.2)
        if (m_scroll_offset != old_scroll) {
            invalidate();
            return;
        }
        // the erased highlight and both caret bars are the only pixels a move changes (§6.1)
        const Rect damage = old_selection.unioned(old_caret).unioned(caret_rect().intersect(bounds()));
        // a move that lands on no visible pixel changes nothing, so it asks for no frame (§6.1)
        if (damage.empty())
            return;
        // the caret move is visual only, because the value did not change (§6.1)
        invalidate(damage);
    }

    std::size_t TextField::step_backward_byte(std::size_t byte) const {
        // an offset past the value clamps to its end, because there is no character to step from (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // a run the engine did not shape steps by raw byte, which keeps a plain value honest (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return clamped > 0 ? clamped - 1 : clamped;
        // the line the caret stands on is what the boundary is taken within (§9.1)
        const std::size_t line = m_layout.run->line_at_byte(clamped);
        // the boundary the step lands before is the next step down (§9.1)
        const std::size_t candidate = m_layout.run->previous_boundary_byte(line, clamped);
        // a step that moved stands where the boundary is (§9.1)
        if (candidate != clamped)
            return candidate;
        // a line with nothing before it steps past the break that ended the line behind it (§9.1)
        if (line > 0)
            return caret_byte_on_line(line - 1, m_layout.run->lines()[line - 1].end_byte);
        // a caret at the very start has nothing to step to (§9.1)
        return clamped;
    }

    std::size_t TextField::step_forward_byte(std::size_t byte) const {
        // an offset past the value clamps to its end, because there is no character to step from (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // a run the engine did not shape steps by raw byte, which keeps a plain value honest (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return std::min(clamped + 1, m_value.size());
        // the line the caret stands on is what the boundary is taken within (§9.1)
        const std::size_t line = m_layout.run->line_at_byte(clamped);
        // the boundary the step lands after is where the caret goes (§9.1)
        const std::size_t boundary = m_layout.run->next_boundary_byte(line, clamped);
        // a break is not a caret stop, so the row end folds onto the row's last glyph (§9.1)
        const std::size_t candidate = caret_byte_on_line(line, boundary);
        // a step that advanced stands where the boundary is (§9.1)
        if (candidate > clamped)
            return candidate;
        // a line with nothing after it steps past the break that ended the line itself (§9.1)
        if (line + 1 < m_layout.run->lines().size())
            return m_layout.run->lines()[line + 1].start_byte;
        // a caret at the very end has nothing to step to (§9.1)
        return clamped;
    }

    std::pair<std::size_t, std::size_t> TextField::replacement_span(const std::optional<TextInputRange>& range) const {
        // a range the input system named is the span, converted back into the bytes the field edits in (§8.3)
        if (range.has_value()) {
            // the start is the named location in the unit the document is addressed in (§8.3)
            const std::size_t start = std::min(byte_for_utf16_offset(m_value, range->location), m_value.size());
            // the end is the start plus the named length, clamped into the value (§8.3)
            const std::size_t end = std::min(start + byte_for_utf16_offset(std::string_view(m_value).substr(start), range->length), m_value.size());
            // the pair is returned in reading order, because an input method may name it either way round (§8.3)
            return {start, end};
        }
        // without a range the selection is the span, and a collapsed one is the caret (§8.3)
        if (has_selection())
            return {selection_start(), selection_end()};
        // a caret is a span of no length at its own byte (§8.3)
        return {std::min(m_caret, m_value.size()), std::min(m_caret, m_value.size())};
    }

    std::size_t TextField::line_at_y(float pointer_y) const {
        // a run the engine did not shape has no row to resolve against, so the first one stands (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return 0;
        // the run hangs where the text paint places it, carried up by the scroll (§8.2)
        const float top = content_top();
        // the pointer is a plate coordinate, so it is turned back into the content space the run lives in (§8.3)
        const float content_y = pointer_y + m_scroll_offset;
        // every row is asked which band of the run the pointer fell in (§8.3)
        const std::vector<ShapedRun::Line>& lines = m_layout.run->lines();
        for (std::size_t index = 0; index < lines.size(); index++) {
            // the band runs from above the ascent to below the descent of the row (§9.1)
            const float band_top = top + lines[index].origin.y - lines[index].ascent;
            // a pointer above this band belongs to an earlier row (§8.3)
            if (content_y < band_top)
                return index == 0 ? 0 : index - 1;
        }
        // a pointer past the last band clamps to the last row, because the plate ends there (§8.3)
        return lines.size() - 1;
    }

    std::size_t TextField::byte_at_point(Point logical_point) const {
        // the row the pointer fell in is resolved first, because x means nothing on another row (§8.3)
        const std::size_t index = line_at_y(logical_point.y);
        // a run the engine did not shape resolves nothing, so the start of the value stands (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return 0;
        // the row hangs at its own origin after the number gutter, which is where x is measured from (§8.2)
        const float x = logical_point.x - (text_origin().x + m_layout.run->lines()[index].origin.x);
        // the run maps the position on that row to a byte, clamping past both ends (§9.1)
        return caret_byte_on_line(index, m_layout.run->byte_at_x(index, std::max(0.0f, x)));
    }

    std::size_t TextField::step_up_byte(std::size_t byte) const {
        // an offset past the value clamps to its end, because there is no line to leave (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // a run the engine did not shape has no line to move across (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return clamped;
        // the line the caret stands on is the one the move leaves (§8.3)
        const std::size_t line = m_layout.run->line_at_byte(clamped);
        // a caret on the first line clamps to where that line begins (§8.3)
        if (line == 0)
            return m_layout.run->lines().front().start_byte;
        // the column goal is what the line above is searched at (§8.3)
        return caret_byte_on_line(line - 1, m_layout.run->byte_at_x(line - 1, m_goal_x));
    }

    std::size_t TextField::step_down_byte(std::size_t byte) const {
        // an offset past the value clamps to its end, because there is no line to leave (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // a run the engine did not shape has no line to move across (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return clamped;
        // the line the caret stands on is the one the move leaves (§8.3)
        const std::size_t line = m_layout.run->line_at_byte(clamped);
        // a caret on the last line has nothing below to reach (§8.3)
        if (line + 1 >= m_layout.run->lines().size())
            return clamped;
        // the column goal is what the line below is searched at (§8.3)
        return caret_byte_on_line(line + 1, m_layout.run->byte_at_x(line + 1, m_goal_x));
    }

    std::size_t TextField::line_start_byte(std::size_t byte) const {
        // a run the engine did not shape begins at the start of the text (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return 0;
        // the line the caret stands on is the one the key answers (§8.3)
        const std::size_t line = m_layout.run->line_at_byte(std::min(byte, m_value.size()));
        // the line begins at the byte its first character carries (§9.1)
        return m_layout.run->lines()[line].start_byte;
    }

    std::size_t TextField::line_end_byte(std::size_t byte) const {
        // a run the engine did not shape ends at the end of the text (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return m_value.size();
        // the line the caret stands on is the one the key answers (§8.3)
        const std::size_t line = m_layout.run->line_at_byte(std::min(byte, m_value.size()));
        // the line ends where the break that ended it starts (§9.1)
        return caret_byte_on_line(line, m_layout.run->lines()[line].end_byte);
    }

    std::size_t TextField::caret_byte_on_line(std::size_t line, std::size_t byte) const {
        // a run the engine did not shape has no row to fold, so the byte stands as it was named (§9.1)
        if (m_layout.run == nullptr || line >= m_layout.run->lines().size())
            return std::min(byte, m_value.size());
        // the row the byte is clamped into is the one whose span the fold reads (§9.1)
        const ShapedRun::Line& row = m_layout.run->lines()[line];
        // the byte is clamped into the row, because a caller may name one past its span (§9.1)
        const std::size_t clamped = std::min(byte, std::min(row.end_byte, m_value.size()));
        // a break is not a caret stop, so the caret sits before it on the row the break ends (§9.1)
        if (clamped == row.end_byte && clamped > row.start_byte) {
            // a carriage return before a newline folds with it, because neither is a caret stop (§9.1)
            std::size_t stop = clamped;
            // the walk stops at the first byte that is not part of the break (§9.1)
            while (stop > row.start_byte && is_line_break_byte(stop - 1))
                stop--;
            // a break at the row start folds to the row start, which is the only stop it has (§9.1)
            return stop;
        }
        // every other byte is a caret stop exactly where it stands (§9.1)
        return clamped;
    }

    float TextField::caret_goal_x() const {
        // a run the engine did not shape has no x to read, so the goal stays at the origin (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return 0.0f;
        // the goal is the x of the caret within the line it stands on (§8.3)
        const std::size_t clamped = std::min(m_caret, m_value.size());
        const std::size_t line = m_layout.run->line_at_byte(clamped);
        return m_layout.run->x_at_byte(line, clamped);
    }

    float TextField::content_top() const {
        // the run hangs where the content alignment places it, and from the plate top while it overflows (§8.2)
        return aligned_top(m_layout);
    }

    Align TextField::resolved_content_align() const {
        // a multi line field pins its first line to the top, which is what an editor surface wants (§8.2)
        const Align fallback = m_multiline ? Align::Start : Align::Center;
        // an inherited alignment takes the default its mode implies, which keeps a single line form field centred (§8.2)
        const Align resolved = resolve_align(m_content_align, fallback);
        // a run cannot stretch to fill the plate, so the wide setting pins the leading edge instead (§8.2)
        return resolved == Align::Stretch ? Align::Start : resolved;
    }

    float TextField::aligned_top(const TextLayout& run) const {
        // the spare height is what the alignment divides, and an overflowing run has none of it (§8.2)
        const float spare = std::max(0.0f, bounds().height - run.size.height);
        // the alignment is resolved once, because the mode answers for an inherited value (§8.2)
        const Align align = resolved_content_align();
        // the trailing edge hangs the run from the bottom of the plate (§8.2)
        if (align == Align::End)
            return bounds().y + spare;
        // the middle centres the run in the space it does not fill (§8.2)
        if (align == Align::Center)
            return bounds().y + spare * 0.5f;
        // the leading edge keeps the first line at the plate top, which is the editor default (§8.2)
        return bounds().y;
    }

    float TextField::displayed_top(const TextLayout& displayed) const {
        // a run the value backs hangs where the value run hangs, so the text, the caret and the selection agree (§8.2)
        if (m_layout.size.height > 0.0f)
            return content_top() - m_scroll_offset;
        // a run with no value behind it takes the same alignment, so a hint lands where a first line would (§8.2)
        return aligned_top(displayed) - m_scroll_offset;
    }

    float TextField::clamped_scroll_offset(float offset) const {
        // the offset never leaves the range the content defines, which is what keeps the plate honest (§8.2)
        return std::clamp(offset, 0.0f, maximum_scroll_offset());
    }

    bool TextField::at_scroll_end() const {
        // a single line field has no end to follow, because it never scrolls (§8.2)
        if (!m_multiline)
            return false;
        // content that fits sits at its end, which is what lets the first arrange pin the plate (§8.2)
        return m_scroll_offset >= maximum_scroll_offset() - FOLLOW_END_EPSILON;
    }

    void TextField::apply_follow(bool was_at_end) {
        // the policy only moves a view that was at the end, so a reader who scrolled away keeps the place (§8.2)
        const float target = m_follow_end && was_at_end ? maximum_scroll_offset() : m_scroll_offset;
        // the destination is written through the one clamp, because a shrink still bounds it (§8.2)
        const float clamped = clamped_scroll_offset(target);
        // an unchanged offset changes no pixels, so the frame stays as it is (§6.1)
        if (clamped == m_scroll_offset)
            return;
        // the content moved under the viewport, so the frame changes (§6.1)
        m_scroll_offset = clamped;
        // the scroll moved every line, which is a full repaint (§6.1, §8.2)
        invalidate();
    }

    void TextField::reveal_byte(std::size_t byte) {
        // a single line field never scrolls, because its run is the one row it shows (§8.2)
        if (!m_multiline)
            return;
        // a run the engine did not shape has no line to reveal, so nothing scrolls (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return;
        // an unarranged field has no viewport to scroll within (§6.2)
        if (bounds().empty())
            return;
        // the byte clamps into the value, because a stale offset names no character (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // the line the byte sits on is the one that must be on screen (§8.3)
        const std::size_t index = m_layout.run->line_at_byte(clamped);
        // the line is read once, because its box is what the viewport test measures (§9.1)
        const ShapedRun::Line& line = m_layout.run->lines()[index];
        // the line box sits in content space, which is where the byte is before the scroll carries it (§9.1)
        const float content_origin = content_top();
        // the top edge is the baseline less the ascent, which is where the line begins (§9.1)
        const float line_top = content_origin + line.origin.y - line.ascent;
        // the bottom edge adds the descent, which is where the line ends (§9.1)
        const float line_bottom = content_origin + line.origin.y + line.descent;
        // the viewport is the plate the line must stay inside (§8.2)
        const float viewport_top = bounds().y;
        // the bottom edge is the plate top plus its height, which is the other bound (§8.2)
        const float viewport_bottom = bounds().y + bounds().height;
        // the offset the byte asks for starts where the scroll already is (§8.3)
        float target = m_scroll_offset;
        // a line above the window scrolls the content down, so the line reaches the top edge (§8.3)
        if (line_top - m_scroll_offset < viewport_top)
            target = line_top - viewport_top;
        // a line below the window scrolls the content up, so the line reaches the bottom edge (§8.3)
        else if (line_bottom - m_scroll_offset > viewport_bottom)
            target = line_bottom - viewport_bottom;
        // the offset is written through the one clamp, so it never leaves the range (§8.2)
        const float previous = m_scroll_offset;
        // the destination is clamped into the range, which is what keeps the plate honest (§8.2)
        m_scroll_offset = clamped_scroll_offset(target);
        // content that moved under the line changes the frame, so the reveal invalidates for itself (§6.1)
        if (m_scroll_offset != previous)
            invalidate();
    }

    void TextField::ensure_caret_visible() {
        // the caret's line is the one a caret move must keep on screen (§8.3)
        reveal_byte(m_caret);
    }

    void TextField::autoscroll_for_drag(Point logical_position) {
        // a single line field never scrolls under a drag, because its run has one row (§8.2)
        if (!m_multiline)
            return;
        // the offset the overshoot asks for starts where the scroll already is (§8.3)
        float target = m_scroll_offset;
        // the viewport the pointer must stay inside is the plate (§8.2)
        const float viewport_top = bounds().y;
        const float viewport_bottom = bounds().y + bounds().height;
        // a pointer past the bottom edge scrolls by its overshoot, so the drag tracks how far the pointer went (§8.3)
        if (logical_position.y > viewport_bottom)
            target = m_scroll_offset + (logical_position.y - viewport_bottom);
        // a pointer past the top edge scrolls by its overshoot the same way (§8.3)
        else if (logical_position.y < viewport_top)
            target = m_scroll_offset - (viewport_top - logical_position.y);
        // the offset is written through the one clamp, so a drag cannot scroll past the content (§8.2)
        const float clamped = clamped_scroll_offset(target);
        // an unchanged offset moved nothing, which is what a drag inside the plate reports (§8.3)
        if (clamped == m_scroll_offset)
            return;
        // the content moved under the drag, so the frame changes (§6.1)
        m_scroll_offset = clamped;
        invalidate();
    }

    std::pair<std::size_t, float> TextField::page_target(bool forward) const {
        // the caret's own byte is where the page starts, which is the place the move leaves (§8.3)
        const std::size_t from_byte = std::min(m_caret, m_value.size());
        // an unshaped run or an unarranged plate has no line to page over, so the caret stays (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty() || bounds().empty())
            return {from_byte, 0.0f};
        // the line boxes are what a page is measured in, because a wrapped run has no uniform pitch (§9.1)
        const std::vector<ShapedRun::Line>& lines = m_layout.run->lines();
        // the line the caret stands on is where the page begins (§8.3)
        const std::size_t from_line = m_layout.run->line_at_byte(from_byte);
        // one line of overlap is what keeps the reader's context when the page turns (§8.3)
        const float overlap = lines[from_line].ascent + lines[from_line].descent;
        // the page is the plate less that line, and never less than a point, which is what a page key covers (§8.3)
        const float page = std::max(1.0f, bounds().height - overlap);
        // the walk stops on the line a page reaches, or on the last line the run has (§8.3)
        std::size_t to_line = from_line;
        // the covered extent is what tells the walk when a page is over (§8.3)
        float covered = 0.0f;
        // a page forward walks down the run, because that is the direction the key names (§8.3)
        while (forward && to_line + 1 < lines.size() && covered < page) {
            // the next line is what the page covers, so its box is what the walk adds (§9.1)
            covered += lines[to_line + 1].ascent + lines[to_line + 1].descent;
            // the walk stands on the line it just covered (§8.3)
            to_line++;
        }
        // a page backward walks up the run, because that is the direction the key names (§8.3)
        while (!forward && to_line > 0 && covered < page) {
            // the previous line is what the page covers, so its box is what the walk adds (§9.1)
            covered += lines[to_line - 1].ascent + lines[to_line - 1].descent;
            // the walk stands on the line it just covered (§8.3)
            to_line--;
        }
        // a page that reached no line still moves the plate, which is what an end still answers (§8.3)
        if (to_line == from_line)
            return {from_byte, forward ? page : -page};
        // the caret lands on that line at the column it held, which is what a page keeps (§8.3)
        const std::size_t target = caret_byte_on_line(to_line, m_layout.run->byte_at_x(to_line, m_goal_x));
        // the run moves by the distance between the two line boxes, so the caret keeps its place on screen (§8.3)
        const float delta = (lines[to_line].origin.y - lines[to_line].ascent) - (lines[from_line].origin.y - lines[from_line].ascent);
        // the pair is the byte and the content distance, which the caller applies together (§8.3)
        return {target, delta};
    }

    std::size_t TextField::caret() const {
        // the offset is the active end of a selection and where the next edit lands (§8.3)
        return m_caret;
    }

    void TextField::set_selection(std::size_t start, std::size_t end) {
        // the old highlight is read before the state moves, because a replacement erases it (§6.1)
        const Rect old_selection = selection_bounds(selection_start(), selection_end());
        // the old caret bar joins it, because the active end moves with the state (§6.1)
        const Rect old_caret = caret_rect().intersect(bounds());
        // the offset is remembered, because a selection follow that scrolls shifts every line (§8.2)
        const float old_scroll = m_scroll_offset;
        // the offsets are clamped into the value, because a selection ends where characters end (§8.3)
        const std::size_t first = std::min(start, m_value.size());
        // the last end is clamped the same way, because a stale span cannot address bytes that left (§8.3)
        const std::size_t last = std::min(end, m_value.size());
        // the anchor takes the lower end and the caret the upper, because the caret is the active end (§8.3)
        m_anchor = std::min(first, last);
        // an equal pair collapses, which is what selecting a degenerate span means (§8.3)
        m_caret = std::max(first, last);
        // the viewport follows the active end, so a programmatic selection is not left off screen (§8.3)
        ensure_caret_visible();
        // a scrolled viewport repaints every line, because the whole run moved under the clip (§6.1, §8.2)
        if (m_scroll_offset != old_scroll) {
            invalidate();
            return;
        }
        // both highlights and both caret bars change, because the new span replaces the old one (§6.1)
        const Rect damage = old_selection.unioned(old_caret).unioned(selection_bounds(m_anchor, m_caret)).unioned(caret_rect().intersect(bounds()));
        // a selection that lands on no visible pixel changes nothing, so it asks for no frame (§6.1)
        if (damage.empty())
            return;
        // a selection change is visual only, because the value did not change (§6.1)
        invalidate(damage);
    }

    std::size_t TextField::selection_start() const {
        // the two ends are clamped into the value, which is what a stale selection reads as (§8.3)
        const std::size_t anchor = std::min(m_anchor, m_value.size());
        const std::size_t caret = std::min(m_caret, m_value.size());
        // the start is the lower of the two ends (§8.3)
        return std::min(anchor, caret);
    }

    std::size_t TextField::selection_end() const {
        // the two ends are clamped into the value, which is what a stale selection reads as (§8.3)
        const std::size_t anchor = std::min(m_anchor, m_value.size());
        const std::size_t caret = std::min(m_caret, m_value.size());
        // the end is the upper of the two ends (§8.3)
        return std::max(anchor, caret);
    }

    bool TextField::has_selection() const {
        // a selection is active when the two ends differ, because an equal pair is a placement (§8.3)
        return std::min(m_anchor, m_value.size()) != std::min(m_caret, m_value.size());
    }

    void TextField::select_all() {
        // the span is the whole value, which an empty value leaves collapsed (§8.3)
        m_anchor = 0;
        // the caret takes the far end, because the active end extends to it (§8.3)
        m_caret = m_value.size();
        // the viewport follows the far end, so a select all over a tall value shows its caret (§8.3)
        ensure_caret_visible();
        // a selection change is visual only, because the value did not change (§6.1)
        invalidate();
    }

    void TextField::copy() {
        // an empty selection copies nothing, which is the answer a spanless field gives (§8.3)
        if (!has_selection())
            return;
        // the clipboard the field copies through is the one handed over or the process one (§3.5)
        Clipboard* surface = clipboard();
        // without a surface the copy drops, which is what a platform with no clipboard does (§3.5)
        if (surface == nullptr)
            return;
        // the span is copied as text, which is what a clipboard carries (§3.5)
        surface->set_text(std::string_view(m_value).substr(selection_start(), selection_end() - selection_start()));
    }

    void TextField::cut() {
        // a read only field still copies but does not cut, because cutting is an edit (§8.3)
        if (m_read_only)
            return;
        // an empty selection cuts nothing, which is the answer a spanless field gives (§8.3)
        if (!has_selection())
            return;
        // without a surface the cut cannot both hold and lose, so it is refused (§3.5)
        if (clipboard() == nullptr)
            return;
        // the span is copied first, because a cut is a copy that also removes (§8.3)
        copy();
        // the removal is one edit, which removes the whole span at once (§8)
        remove_range(selection_start(), selection_end());
    }

    bool TextField::has_marked_text() const {
        // a composition is active when a string is still pending, which an empty one renounced (§8.3)
        return !m_marked.empty();
    }

    const std::string& TextField::marked_text() const {
        // the marked string is what the display shows in place of the value (§8.3)
        return m_marked;
    }

    void TextField::paint_mark_underline(RenderContext& context) {
        // an empty mark has no bar to paint, which is what renouncing is (§8.3)
        if (m_marked_layout.run == nullptr || m_marked_layout.run->lines().empty() || m_marked.empty())
            return;
        // the mark covers the bytes the caret commit opened in the composed string (§8.3)
        const std::size_t from = std::min(m_caret, m_value.size());
        const std::size_t to = std::min(from + m_marked.size(), m_value.size() + m_marked.size());
        // the composed run hangs where the value hangs, so the mark and the caret share one top (§8.2)
        const float draw_y = displayed_top(m_marked_layout);
        // every line the mark crosses carries its own bar, which is what a wrapped composition looks like (§9.1)
        for (std::size_t index = 0; index < m_marked_layout.run->lines().size(); index++) {
            // the line is read for its own bytes, which is what the mark clamps against (§9.1)
            const ShapedRun::Line& line = m_marked_layout.run->lines()[index];
            // a line the mark does not touch carries no bar (§8.3)
            if (line.end_byte <= from || line.start_byte >= to)
                continue;
            // the bar covers the mark within the line, which the bytes of this line bound (§9.1)
            const std::size_t first = std::max(from, line.start_byte);
            const std::size_t last = std::min(to, line.end_byte);
            // the underline covers every character the mark intersects, which is what a mixed direction mark needs (§9.2)
            const std::pair<float, float> extent = m_marked_layout.run->span_extent(index, first, last);
            // the underline starts at the first covered character's near edge, in visual order (§9.2)
            const float start_x = text_origin().x + line.origin.x + extent.first;
            // the underline stops at the far edge of the last covered character (§9.2)
            const float end_x = text_origin().x + line.origin.x + extent.second;
            // the bar is one thin line under the baseline, which is where a mark reads (§8.3)
            context.draw_rect(Rect{.x = start_x, .y = draw_y + line.origin.y + 1.0f, .width = std::max(0.0f, end_x - start_x), .height = 1.0f}, {.fill = resolve(caret_colors(), m_caret_foreground)});
        }
    }

    void TextField::paste() {
        // a read only field refuses every edit, which a paste is (§8.3)
        if (m_read_only)
            return;
        // the clipboard the field copies through is the one handed over or the process one (§3.5)
        Clipboard* surface = clipboard();
        // a surface with no text has nothing to paste, which is what an empty clipboard is (§3.5)
        if (surface == nullptr || !surface->has_text())
            return;
        // the paste goes through the same break rule every other write path does (§8.3)
        const std::string text = strip_line_breaks(surface->text());
        // an empty paste inserts nothing, which is not an edit (§8.3)
        if (text.empty())
            return;
        // the paste replaces the selection when one is active, and inserts at the caret when none is (§8.3)
        const std::size_t start = has_selection() ? selection_start() : m_caret;
        const std::size_t end = has_selection() ? selection_end() : m_caret;
        // the replacement is one edit, which records as one step (§18)
        replace_range(start, end, text);
    }

    void TextField::undo() {
        // a field with no live stack has nothing to reverse, because history lives on the stack (§18)
        UndoStack* stack = live_undo_stack();
        // the stack reverses the entry it holds, which restores through restore (§18)
        if (stack != nullptr)
            (void)stack->undo();
    }

    void TextField::redo() {
        // a field with no live stack has nothing to reapply, because history lives on the stack (§18)
        UndoStack* stack = live_undo_stack();
        // the stack reapplies the entry it holds, which restores through restore (§18)
        if (stack != nullptr)
            (void)stack->redo();
    }

    void TextField::bind_undo_stack(UndoStack* stack) {
        // an unchanged live binding keeps the history the field already recorded (§18)
        if (m_undo_stack == stack && (stack == nullptr || (m_undo_lifetime != nullptr && *m_undo_lifetime)))
            return;
        // the old stack must still be alive before it is called (§18)
        UndoStack* previous = live_undo_stack();
        // the old stack drops the owner and tells its observers, because the field no longer restores through it (§18)
        if (previous != nullptr && m_undo_owner != nullptr)
            previous->remove_owner(m_undo_owner);
        // an old owner with no live stack is still revoked, because a folded group may hold a copied entry (§18)
        else if (m_undo_owner != nullptr)
            m_undo_owner->revoke();
        // the token starts fresh on the new stack, because a revoked one can never publish again (§18)
        m_undo_owner.reset();
        // the stack is borrowed, which an unbind clears (§18)
        m_undo_stack = stack;
        // the lifetime token proves the borrowed pointer is still callable while the field edits (§18)
        m_undo_lifetime = stack != nullptr ? stack->lifetime() : nullptr;
    }

    UndoStack* TextField::undo_stack() const {
        // the stack is handed out only while it lives, because a stale pointer is not a stack (§18)
        return live_undo_stack();
    }

    UndoStack* TextField::live_undo_stack() const {
        // a field with no binding records nothing, which is the unbound default (§18)
        if (m_undo_stack == nullptr || m_undo_lifetime == nullptr)
            return nullptr;
        // a revoked token means the borrowed object is gone, so there is no stack to call (§18)
        if (!*m_undo_lifetime)
            return nullptr;
        // the pointer is live, because its token is still set (§18)
        return m_undo_stack;
    }

    void TextField::set_clipboard(Clipboard* clipboard) {
        // the clipboard is borrowed, which an unbind clears (§3.5)
        m_clipboard = clipboard;
    }

    Clipboard* TextField::clipboard() const {
        // a surface handed to this field wins, because a test or an application may own its own (§3.5)
        if (m_clipboard != nullptr)
            return m_clipboard;
        // the process clipboard is the fallback, so a generated field can copy without being wired (§3.5)
        return process_clipboard();
    }

    float TextField::line_ascent() const {
        // the ascent is what the run was measured at, which an overlay places content above (§9.1)
        return m_layout.ascent;
    }

    float TextField::line_descent() const {
        // the descent is what the run was measured at, which is the pair member (§9.1)
        return m_layout.descent;
    }

    float TextField::x_at_byte(std::size_t byte) const {
        // an unarranged field has no place to put a caret, so the answer is the origin (§6.2)
        if (bounds().empty())
            return 0.0f;
        // a run the engine did not shape has no position to read, so the answer is the origin (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return 0.0f;
        // the offset is clamped into the value, because a caret cannot live past it (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // the line the offset resolves against is the one it belongs to, which is where the glyphs of that row are (§9.1)
        const std::size_t index = m_layout.run->line_at_byte(clamped);
        // the run measures the offset itself, because an average over the whole value misplaces every row but one (§9.1)
        return m_layout.run->x_at_byte(index, clamped);
    }

    Rect TextField::caret_rect() const {
        // an unarranged field has no place to put a caret, so nothing draws (§6.2)
        if (bounds().empty())
            return Rect{};
        // the metrics are asked for once, because the inset and the width read them (§8.2)
        const ControlMetrics& m = metrics();
        // the caret cannot live past the value, so it is clamped before any geometry is computed (§8.3)
        const std::size_t clamped = std::min(m_caret, m_value.size());
        // a run the engine did not shape gives the bar the plate height, because there is no line to hang from (§9.1)
        if (m_layout.run == nullptr || m_layout.run->lines().empty())
            return Rect{.x = text_origin().x, .y = bounds().y, .width = m.text_field_caret_width, .height = bounds().height};
        // the line the caret hangs on is the one its byte resolves to, which is what a caret crosses lines by (§9.1)
        const std::size_t index = m_layout.run->line_at_byte(clamped);
        const ShapedRun::Line& line = m_layout.run->lines()[index];
        // the x is one inset in plus the run offset, which is where the caret stands over the value (§9.1)
        const float x = text_origin().x + line.origin.x + m_layout.run->x_at_byte(index, clamped);
        // the run hangs where the paint places it, carried up by the scroll (§8.2)
        const float draw_y = content_top() - m_scroll_offset;
        // the line box is the ascent and descent of the caret's own line, which a line above the first hangs lower (§9.1)
        const float top = draw_y + line.origin.y - line.ascent;
        // the rect is the bar the caret draws at (§9.1)
        return Rect{.x = x, .y = top, .width = m.text_field_caret_width, .height = line.ascent + line.descent > 0.0f ? line.ascent + line.descent : bounds().height};
    }

    Point TextField::text_origin() const {
        // the metrics carry the inset and number gutter, which is where the text starts (§8.2)
        const ControlMetrics& m = metrics();
        // the first byte paints where the run hangs, carried up by the scroll like the value and the caret (§8.2)
        return Point{.x = bounds().x + m.text_field_padding + line_number_gutter_width(), .y = content_top() - m_scroll_offset};
    }

    void TextField::set_on_change(std::function<void(const std::string&)> handler) {
        // the handler is replaced rather than chained, because one edit answers one handler (§8)
        m_on_change = std::move(handler);
    }

    void TextField::set_on_commit(std::function<void(const std::string&)> handler) {
        // the handler is replaced rather than chained, because one commit answers one handler (§8)
        m_on_commit = std::move(handler);
    }

    const TextLayout& TextField::layout() const {
        // the run is what the paint draws and what the measure pass produced (§9.1)
        return m_layout;
    }

    float TextField::scroll_offset() const {
        // the offset is what the paint translates by and the caret keeps the line inside of (§8.2)
        return m_scroll_offset;
    }

    float TextField::maximum_scroll_offset() const {
        // a single line field never scrolls, so its range is empty whatever the plate (§8.2)
        if (!m_multiline)
            return 0.0f;
        // content that fits has no scroll range, and an unarranged field has none either (§8.2)
        if (bounds().empty())
            return 0.0f;
        return std::max(0.0f, m_layout.size.height - bounds().height);
    }

    void TextField::set_follow_end(bool follow_end) {
        // an unchanged policy leaves the viewport where it is, because the field looks the same (§8.2)
        if (m_follow_end == follow_end)
            return;
        // the policy is stored first, so the jump below reads the state it just set (§8.2)
        m_follow_end = follow_end;
        // enabling the policy moves to the end now, while disabling it keeps the current place (§8.2)
        if (follow_end)
            (void)move_offset(maximum_scroll_offset());
    }

    bool TextField::follow_end() const {
        // the policy is what the content and viewport changes read (§8.2)
        return m_follow_end;
    }

    void TextField::scroll_to(float offset) {
        // the destination is written through the one clamp, which is what every scroll writer shares (§8.2)
        (void)move_offset(offset);
    }

    bool TextField::scroll_by(float amount) {
        // the offset moves by the signed amount, which the wheel and the reader actions both ask for (§8.3)
        return move_offset(m_scroll_offset + amount);
    }

    void TextField::scroll_to_byte(std::size_t byte) {
        // the row is revealed without moving the caret, because a seek is not an edit (§8.3)
        reveal_byte(byte);
    }

    bool TextField::move_offset(float destination) {
        // the destination is clamped into the range, which is what stops a write overshooting the content (§8.2)
        const float clamped = clamped_scroll_offset(destination);
        // an unchanged destination draws nothing new, because the paint would be the same (§6.1)
        if (clamped == m_scroll_offset)
            return false;
        // the offset is stored first, so the invalidation walks a field that already shows it (§6.1)
        m_scroll_offset = clamped;
        // the content moved, so the frame changes (§6.1)
        invalidate();
        // the offset moved, which is what the wheel claim reports (§8.3)
        return true;
    }

    void TextField::set_scrollbar_visibility(ScrollbarVisibility visibility) {
        // an unchanged policy redraws nothing, because the bar looks the same (§8)
        if (m_visibility == visibility)
            return;
        // the policy is stored first, so the layout pass sees a field that already knows it (§8)
        m_visibility = visibility;
        // the gutter the policy reserves changes the wrap width, so both layout passes run again (§8.2)
        invalidate_layout();
    }

    ScrollbarVisibility TextField::scrollbar_visibility() const {
        // the policy is what the measure and the paint both read (§8)
        return m_visibility;
    }

    bool TextField::scrollbar_visible() const {
        // a single line field has no travel, so it draws no bar (§8)
        if (!m_multiline)
            return false;
        // an always on bar is drawn even while the run fits, because that is what the policy asked (§8)
        if (m_visibility == ScrollbarVisibility::AlwaysOn)
            return true;
        // an always off bar is never drawn, while the content still scrolls (§8)
        if (m_visibility == ScrollbarVisibility::AlwaysOff)
            return false;
        // the as needed policy draws the thumb only while the run overflows (§8)
        return maximum_scroll_offset() > 0.0f;
    }

    bool TextField::owns_vertical_scroll() const {
        // a multi line field keeps its own viewport, which a container must not scroll again (§8.2)
        return m_multiline;
    }

    float TextField::line_number_gutter_width() const {
        // a single-line field or an unavailable label has no reserved number column (§8.2)
        if (!m_multiline || !m_line_numbers || m_line_number_layouts.empty())
            return 0.0f;
        // a provisional line count may widen the column until its edit is committed (§8.2, §8.3)
        const float column_width = has_marked_text() ? std::max(m_line_number_column_width, m_marked_line_number_column_width) : m_line_number_column_width;
        if (column_width <= 0.0f)
            return 0.0f;
        // the existing field inset separates the right-aligned labels from the value (§8.2)
        return column_width + std::max(0.0f, metrics().text_field_padding);
    }

    float TextField::bar_extent() const {
        // the width is what the theme says, or the value the bar always drew with (§6.1)
        const float extent = theme() != nullptr ? theme()->metrics().scrollbar_extent : SCROLLBAR_EXTENT;
        // a negative metric would widen the content past the plate, so the gutter never inverts (§8.2)
        return std::max(0.0f, extent);
    }

    float TextField::drawn_bar_extent() const {
        // a bar wider than the plate is clipped to it, so the strip never paints outside the bounds (§8.2)
        return std::min(bar_extent(), bounds().width);
    }

    bool TextField::bar_reserved() const {
        // a single line field never scrolls, so it never reserves a gutter (§8.2)
        if (!m_multiline)
            return false;
        // the policy reserves the gutter unless the bar is turned off entirely (§8)
        return m_visibility != ScrollbarVisibility::AlwaysOff;
    }

    Rect TextField::scrollbar_track_rect() const {
        // an unplaced field has no gutter to paint, so there is no strip either (§6.2)
        if (bounds().empty())
            return Rect{};
        // the strip is the trailing edge of the plate, which is the gutter the wrap width excludes (§8.2)
        const float extent = drawn_bar_extent();
        return Rect::from_origin_size(Point{.x = bounds().x + bounds().width - extent, .y = bounds().y}, Size{.width = extent, .height = bounds().height});
    }

    Rect TextField::thumb_rect() const {
        // the smallest thumb is what the theme says, or the value the bar always drew with (§6.1)
        const float floor = theme() != nullptr ? theme()->metrics().scrollbar_thumb_minimum : SCROLLBAR_THUMB_MINIMUM;
        // the thumb takes the strip the gutter reserved, at the travel the offset reports (§8.2)
        return scroll_thumb_rect(m_scroll_offset, maximum_scroll_offset(), scrollbar_track_rect(), floor);
    }

    void TextField::paint_scrollbar(RenderContext& context) const {
        // a field whose policy draws no bar records nothing, which is the single line and the off policy (§8)
        if (!scrollbar_visible())
            return;
        // the strip is the reserved gutter, which the text never enters (§8.2)
        const Rect track = scrollbar_track_rect();
        // an unarranged field has no strip to draw (§6.2)
        if (track.empty())
            return;
        // the track colour resolves by state, so a hover and a press differ without a second literal (§6.1)
        context.draw_rect(track, {.fill = resolve(track_colors(), Color{0.0f, 0.0f, 0.0f, 0.0f})});
        // the thumb takes the width of the strip, so its end caps sit flush with the gutter (§6.1)
        const float extent = drawn_bar_extent();
        // the thumb colour resolves by state, so the same resolver the other controls use reads it (§6.1)
        context.draw_rounded_rect(thumb_rect(), extent * 0.5f, {.fill = resolve(thumb_colors(), Color{0.42f, 0.46f, 0.52f, 1.0f})});
    }

    void TextField::drag_thumb_to(Point logical_position) {
        // a field with no travel has nowhere for the thumb to go (§8.2)
        const float maximum = maximum_scroll_offset();
        if (maximum <= 0.0f)
            return;
        // the thumb is as tall as the policy allows, which is what a drag measures its travel against (§8.2)
        const Rect thumb = thumb_rect();
        // the distance the thumb can still travel is the track less the thumb, which is what maps onto the offset (§8.2)
        const float travel = std::max(0.0f, bounds().height - thumb.height);
        // a thumb that fills the track has no travel, so the drag moves nothing (§8.2)
        if (travel <= 0.0f)
            return;
        // the fraction the pointer covered is the fraction of the content the offset takes (§8.3)
        const float fraction = std::clamp((logical_position.y - m_drag_origin.y) / travel, -1.0f, 1.0f);
        // the offset follows that fraction, measured from where the drag began (§8.3)
        (void)move_offset(m_drag_origin_offset + fraction * maximum);
    }

    void TextField::set_decorations(std::vector<TextDecoration> decorations) {
        // the ranges are stored in paint order, because the last overlapping range is the one that wins (§9.1)
        m_decorations = std::move(decorations);
        // the shaped run did not change, so only the next frame is requested (§9.1)
        invalidate();
    }

    const std::vector<TextDecoration>& TextField::decorations() const {
        // the ranges are handed back as stored, because a caller only reads them (§9.1)
        return m_decorations;
    }

    void TextField::clear_decorations() {
        // an empty list has nothing to clear, so the unchanged path requests no frame (§9.1)
        if (m_decorations.empty())
            return;
        // the ranges leave together, which restores the single colour path (§9.1)
        m_decorations.clear();
        // the value now paints without decorations, so the next frame is requested (§9.1)
        invalidate();
    }

    TextLayout TextField::visible_layout(const TextLayout& displayed, const Rect& clip, float draw_y) const {
        // a short run costs more to split than to paint whole, so it takes the base path (§6.2)
        if (displayed.run == nullptr || displayed.run->lines().size() <= TEXT_CULL_THRESHOLD)
            return displayed;
        // the lines whose boxes meet the clip are the only ones the frame can show (§6.2)
        std::vector<ShapedRun::Line> lines;
        for (const ShapedRun::Line& line : displayed.run->lines()) {
            // the line box is where the run places it, carried by the field's scroll (§8.2)
            const float top = draw_y + line.origin.y - line.ascent;
            // the bottom of the box is the descent side, which is what decides an overlap (§9.1)
            const float bottom = draw_y + line.origin.y + line.descent;
            // a line above or below the clip contributes no ink, so it is left out (§6.2)
            if (bottom < clip.y || top > clip.y + clip.height)
                continue;
            lines.push_back(line);
        }
        // a clip that kept every line records the whole run, which is the common small-field case (§6.2)
        if (lines.size() == displayed.run->lines().size())
            return displayed;
        // no visible line records an empty run, which draws nothing (§6.2)
        if (lines.empty())
            return TextLayout{};
        // the subset shares the font and source of the run, so the renderer replays the same face (§9.1)
        TextLayout subset;
        subset.run = ShapedRun::make(std::move(lines), displayed.run->font_size(), displayed.run->font_hash(), displayed.run->shape_source());
        // the extents stay those of the whole run, because the glyph positions are absolute to the line (§9.1)
        subset.size = displayed.size;
        subset.ascent = displayed.ascent;
        subset.descent = displayed.descent;
        return subset;
    }

    TextLayout TextField::decoration_layout(const TextLayout& displayed, const TextDecoration& decoration) const {
        // a run that was never shaped has no glyphs to split, so the range is empty (§9.1)
        if (displayed.run == nullptr)
            return TextLayout{};
        // the first byte is clamped into the value, because a caller may name a stale range (§9.1)
        const std::size_t first = std::min(decoration.start, m_value.size());
        // the end is clamped after the start, which keeps the range half open and non negative (§9.1)
        const std::size_t last = std::min(std::max(decoration.end, first), m_value.size());
        // an empty range carries no glyph, so there is nothing to draw (§9.1)
        if (first == last)
            return TextLayout{};
        // each line keeps its origin and the glyphs the range covers, which keeps every glyph in place (§9.1)
        std::vector<ShapedRun::Line> lines;
        for (const ShapedRun::Line& line : displayed.run->lines()) {
            // a line outside the range contributes no glyph, which keeps the subset small (§9.1)
            if (line.end_byte <= first || line.start_byte >= last)
                continue;
            // the line is copied whole first, because its origin and font are part of the shape (§9.1)
            ShapedRun::Line range_line = line;
            // the glyph list is rebuilt from the covered clusters, which is what colours the range (§9.1)
            range_line.glyphs.clear();
            for (const ShapedGlyph& glyph : line.glyphs) {
                // a glyph whose cluster sits in the range is painted by this subset (§9.1)
                if (glyph.cluster >= first && glyph.cluster < last)
                    range_line.glyphs.push_back(glyph);
            }
            // a line with no covered glyph contributes nothing, which is what an empty fragment is (§9.1)
            if (!range_line.glyphs.empty())
                lines.push_back(std::move(range_line));
        }
        // a range that covers no shaped glyph draws nothing, which is the empty subset (§9.1)
        if (lines.empty())
            return TextLayout{};
        // the subset shares the font and source of the run, so the renderer replays the same face (§9.1)
        TextLayout subset;
        subset.run = ShapedRun::make(std::move(lines), displayed.run->font_size(), displayed.run->font_hash(), displayed.run->shape_source());
        // the extents stay those of the whole run, because the glyph positions are absolute to the line (§9.1)
        subset.size = displayed.size;
        subset.ascent = displayed.ascent;
        subset.descent = displayed.descent;
        return subset;
    }

    void TextField::paint_decoration_backgrounds(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const {
        // a range band needs a shaped run, because the band follows the run's own line boxes (§9.1)
        if (displayed.run == nullptr || m_value.empty())
            return;
        for (const TextDecoration& decoration : m_decorations) {
            // a transparent background draws no band, which is the common syntax highlighting case (§9.1)
            if (decoration.background.alpha <= 0.0f)
                continue;
            // the first byte is clamped, because a caller may name a range past the value (§9.1)
            const std::size_t first = std::min(decoration.start, m_value.size());
            // the end is clamped after the start, which keeps the band well formed (§9.1)
            const std::size_t last = std::min(std::max(decoration.end, first), m_value.size());
            // an empty range has no band to draw (§9.1)
            if (first == last)
                continue;
            for (std::size_t index = 0; index < displayed.run->lines().size(); index++) {
                // the line the band covers is read for its own box (§9.1)
                const ShapedRun::Line& line = displayed.run->lines()[index];
                // a line outside the range contributes no band (§9.1)
                if (line.end_byte <= first || line.start_byte >= last)
                    continue;
                // the band covers every character the range intersects, which is what a mixed direction range needs (§9.2)
                const std::pair<float, float> extent = displayed.run->span_extent(index, std::max(first, line.start_byte), std::min(last, line.end_byte));
                // the band starts at the first covered character's near edge, in visual order (§9.2)
                const float start_x = origin.x + line.origin.x + extent.first;
                // the band stops at the far edge of the last covered character (§9.2)
                const float end_x = origin.x + line.origin.x + extent.second;
                // the line box ties the band to the ascent and descent the line was measured at (§9.1)
                const float top = draw_y + line.origin.y - line.ascent;
                // the band sits under the value, which is why it is recorded before the base run (§9.1)
                context.draw_rect(Rect{.x = start_x, .y = top, .width = std::max(0.0f, end_x - start_x), .height = line.ascent + line.descent}, {.fill = decoration.background});
            }
        }
    }

    void TextField::paint_decoration_foregrounds(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const {
        // a transparent foreground leaves the base colour, which is what a background only range means (§9.1)
        if (displayed.run == nullptr)
            return;
        for (const TextDecoration& decoration : m_decorations) {
            // a range with no foreground keeps the value colour, so no subset is drawn (§9.1)
            if (decoration.foreground.alpha <= 0.0f)
                continue;
            // the subset carries only the glyphs the range covers, which keeps the shaped positions (§9.1)
            const TextLayout subset = decoration_layout(displayed, decoration);
            // an empty subset draws nothing, which is what a range past the value is (§9.1)
            if (subset.empty())
                continue;
            // the subset paints at the base run's origin, so every glyph lands where it was shaped (§9.1)
            context.draw_text(subset, Point{.x = origin.x, .y = draw_y}, {.fill = decoration.foreground});
        }
    }

    void TextField::paint_decoration_underlines(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const {
        // an underline needs a shaped run, because the line box decides where it sits (§9.1)
        if (displayed.run == nullptr || m_value.empty())
            return;
        for (const TextDecoration& decoration : m_decorations) {
            // only a range that asks for an underline draws one (§9.1)
            if (!decoration.underline)
                continue;
            // the first byte is clamped into the value, because a caller may name a stale range (§9.1)
            const std::size_t first = std::min(decoration.start, m_value.size());
            // the end is clamped after the start, which keeps the underline well formed (§9.1)
            const std::size_t last = std::min(std::max(decoration.end, first), m_value.size());
            // an empty range has no underline to draw (§9.1)
            if (first == last)
                continue;
            // the underline follows the foreground when it names one, otherwise it keeps the base value colour (§9.1)
            const Color colour = decoration.foreground.alpha > 0.0f ? decoration.foreground : resolve(value_colors(), m_foreground);
            for (std::size_t index = 0; index < displayed.run->lines().size(); index++) {
                // the line the range covers is read for its own origin and box (§9.1)
                const ShapedRun::Line& line = displayed.run->lines()[index];
                // a line outside the range contributes no underline (§9.1)
                if (line.end_byte <= first || line.start_byte >= last)
                    continue;
                // the underline covers every character the range intersects, which a mixed range needs (§9.2)
                const std::pair<float, float> extent = displayed.run->span_extent(index, std::max(first, line.start_byte), std::min(last, line.end_byte));
                // the underline starts at the first covered character's near edge, in visual order (§9.2)
                const float start_x = origin.x + line.origin.x + extent.first;
                // the underline stops at the far edge of the last covered character (§9.2)
                const float end_x = origin.x + line.origin.x + extent.second;
                // the underline sits just below the baseline, which is the line box's descent side (§9.1)
                context.draw_rect(Rect{.x = start_x, .y = draw_y + line.origin.y + 1.0f, .width = std::max(0.0f, end_x - start_x), .height = 1.0f}, {.fill = colour});
            }
        }
    }

    void TextField::replace_range(std::size_t start, std::size_t end, std::string_view text) {
        // the offsets are clamped into the value, because a stray byte past the end replaces nothing (§8.3)
        const std::size_t first = std::min(start, m_value.size());
        const std::size_t last = std::min(std::max(end, first), m_value.size());
        // the text a single line field takes never carries a break, whatever path handed it over (§8.3)
        const std::string insertion = strip_line_breaks(std::string(text));
        // an identity replacement is not an edit to answer, which an empty span with empty text is (§8.3)
        if (first == last && insertion.empty())
            return;
        // the state before the edit is captured, which is what the entry reverses to (§18)
        const std::string before = m_value;
        const std::size_t before_caret = m_caret;
        // the span is erased and the text inserted where it stood, which is the whole replacement (§8)
        std::string after = m_value;
        after.replace(first, last - first, insertion);
        // the value is swapped whole, because replacing in place over the same string aliases (§8)
        m_value = std::move(after);
        // the caret stands past what the edit left, which is where the next edit lands (§8.3)
        m_caret = first + insertion.size();
        // a placement collapses the selection, which is what replacement always means (§8.3)
        m_anchor = m_caret;
        // the run is remeasured, because the value changed (§9.1)
        remeasure();
        // the caret comes back into view, because typing holds it solid (§8.3)
        restart_blink();
        // the viewport follows the caret, so typing past the last visible line scrolls it on screen (§8.3)
        ensure_caret_visible();
        // the edit is recorded after the state, which is what the entry needs from both ends (§18)
        record_edit(before, before_caret);
        // the handler runs after the state, so a validation reads the value that was kept (§8)
        if (m_on_change)
            m_on_change(m_value);
    }

    void TextField::remove_range(std::size_t start, std::size_t end) {
        // the removal is a replacement with nothing, which keeps every edit on one funnel (§8)
        replace_range(start, end, {});
    }

    std::string TextField::strip_line_breaks(std::string text) const {
        // a multi line field keeps its breaks, because a break is one of the characters it edits (§8.3)
        if (m_multiline)
            return text;
        // the single line result is built without breaks, so every supported sequence can be dropped whole (§8.3)
        std::string stripped;
        stripped.reserve(text.size());
        for (std::size_t index = 0; index < text.size();) {
            // a hard break advances over all of its bytes and contributes nothing to the value (§9.1)
            const std::size_t length = hard_line_break_length(text, index);
            // a sequence that begins here is removed whole, including a paired CRLF (§9.1)
            if (length != 0) {
                index += length;
                continue;
            }
            // every other byte is one line of text and is copied unchanged (§9.1)
            stripped.push_back(text[index]);
            index++;
        }
        return stripped;
    }

    void TextField::record_edit(std::string before_value, std::size_t before_caret) {
        // the before snapshot lives through the reversal, which the entry carries (§18)
        std::string before = std::move(before_value);
        // a field with no stack records nothing, because history lives on the stack (§18)
        if (m_undo_stack == nullptr)
            return;
        // the state after the edit is the one the field now holds (§18)
        const std::string after = m_value;
        const std::size_t after_caret = m_caret;
        // an edit with no live stack records nothing, because its history has nowhere to live (§18)
        UndoStack* stack = live_undo_stack();
        // the field still edits, which is what an unbound control does (§18)
        if (stack == nullptr)
            return;
        // the owner token is created once, because every entry the field records shares one lifetime (§18)
        if (m_undo_owner == nullptr)
            m_undo_owner = std::make_shared<UndoOwner>();
        // the entry reverses to the before snapshot and reapplies the after one through the field (§18)
        stack->push(UndoEntry{.label = "edit", .undo = [this, value = std::move(before), caret = before_caret](const CommandInvocation&) { restore(value, caret); }, .redo = [this, value = after, caret = after_caret](const CommandInvocation&) { restore(value, caret); }, .owner = m_undo_owner});
    }

    void TextField::restore(std::string value, std::size_t caret) {
        // the value is written directly, because a reversal is not an edit to record (§18)
        m_value = strip_line_breaks(std::move(value));
        // the caret cannot live past the value, so it is pulled back first (§8.3)
        m_caret = std::min(caret, m_value.size());
        // a restored state collapsed, because the snapshot carries none (§8.3)
        m_anchor = m_caret;
        // the run is remeasured, because the value changed (§9.1)
        remeasure();
        // the viewport follows the restored caret, so a reversal brings its line on screen (§8.3)
        ensure_caret_visible();
        // the handler runs after the state, so a validation reads the value that was kept (§18)
        if (m_on_change)
            m_on_change(m_value);
    }

    void TextField::extend_caret(std::size_t byte) {
        // an offset past the value clamps to its end, because there is no character to stand at (§8.3)
        const std::size_t clamped = std::min(byte, m_value.size());
        // an unchanged caret draws nothing new, because the span is the same (§6.1)
        if (m_caret == clamped)
            return;
        // the old caret bar is read before the state moves, because the bar is one end of the change (§6.1)
        const Rect old_caret = caret_rect().intersect(bounds());
        // the previous caret byte is the other end, because the anchor is shared by both spans (§8.3)
        const std::size_t old_byte = std::min(m_caret, m_value.size());
        // the offset is remembered, because a drag follow that scrolls shifts every line (§8.2)
        const float old_scroll = m_scroll_offset;
        // a step that stays on its own line refreshes the column, which a horizontal move chooses (§8.3)
        std::size_t old_line = 0;
        std::size_t new_line = 0;
        if (m_layout.run != nullptr && !m_layout.run->lines().empty()) {
            old_line = m_layout.run->line_at_byte(std::min(m_caret, m_value.size()));
            new_line = m_layout.run->line_at_byte(clamped);
        }
        // the caret is the active end, which the anchor stays away from (§8.3)
        m_caret = clamped;
        // the column follows the byte only when the line did not change, which is what a vertical move keeps (§8.3)
        if (m_layout.run != nullptr && old_line == new_line)
            m_goal_x = m_layout.run->x_at_byte(new_line, clamped);
        // the caret comes back into view, which is what every move does (§8.3)
        restart_blink();
        // the viewport follows the caret, so a drag into a hidden line scrolls it on screen (§8.3)
        ensure_caret_visible();
        // a scrolled viewport repaints every line, because the whole run moved under the clip (§6.1, §8.2)
        if (m_scroll_offset != old_scroll) {
            invalidate();
            return;
        }
        // the span between the two carets is exactly the highlight the drag gained or lost (§6.1, §8.3)
        const Rect changed = selection_bounds(std::min(old_byte, clamped), std::max(old_byte, clamped));
        // the old and new bars and the changed span are the only pixels a drag changes (§6.1)
        const Rect damage = changed.unioned(old_caret).unioned(caret_rect().intersect(bounds()));
        // a drag that lands on no visible pixel changes nothing, so it asks for no frame (§6.1)
        if (damage.empty())
            return;
        // a drag extension is visual only, because the value did not change (§6.1)
        invalidate(damage);
    }

    void TextField::select_range(std::size_t first, std::size_t last, bool extend) {
        // a fresh double click replaces the selection, because that is the gesture a user asked for (§8.3)
        if (!extend) {
            set_selection(first, last);
            return;
        }
        // the anchor is kept, because a shift double click extends from where the selection started (§8.3)
        const std::size_t anchor = std::min(m_anchor, m_value.size());
        m_anchor = anchor;
        // the caret lands on the word edge nearest the anchor, which is the direction the extension runs (§8.3)
        if (anchor <= first)
            extend_caret(last);
        else if (anchor >= last)
            extend_caret(first);
        else
            extend_caret(last);
    }

    void TextField::select_word_at(std::size_t byte, bool extend) {
        // an empty value or an unshaped run has no word to select, so the caret stays at the start (§9.1)
        if (m_value.empty() || m_layout.run == nullptr || m_layout.run->lines().empty()) {
            set_caret(0);
            return;
        }
        // a click past the value lands on its last character, because there is no word beyond it (§8.3)
        const std::size_t resolved = std::min(byte, m_value.size() - 1);
        // a click on a line break selects the line, which is the fallback the issue names (§8.3)
        if (is_line_break_byte(resolved)) {
            select_line_at(resolved, extend);
            return;
        }
        // whitespace groups with whitespace, as the documented fallback for an engine with no segmenter (§8.3)
        const bool space = is_space_byte(m_value[resolved]);
        std::size_t first = resolved;
        std::size_t last = resolved;
        // the left edge walks back across the same class, which keeps a cluster whole (§9.1)
        while (first > 0) {
            const std::size_t previous = step_backward_byte(first);
            if (previous >= first || is_line_break_byte(previous) || is_space_byte(m_value[previous]) != space)
                break;
            first = previous;
        }
        // the right edge walks forward to the first byte of another class (§9.1)
        while (last < m_value.size()) {
            if (is_line_break_byte(last) || is_space_byte(m_value[last]) != space)
                break;
            const std::size_t next = step_forward_byte(last);
            if (next <= last)
                break;
            last = next;
        }
        // a degenerate range still covers the clicked character, which is what a word is (§8.3)
        if (last == first)
            last = std::min(step_forward_byte(first), m_value.size());
        select_range(first, last, extend);
    }

    void TextField::select_line_at(std::size_t byte, bool extend) {
        // the line edges are the ones the home and end keys reach, so the two gestures agree (§8.3)
        const std::size_t resolved = std::min(byte, m_value.size());
        // a break terminates the line before it, so a click on the break belongs to that line (§8.3)
        const std::size_t break_start = is_line_break_byte(resolved) ? hard_line_break_start_at(m_value, resolved) : resolved;
        // a whole encoded break folds back to the content byte before it, which is the line anchor (§8.3)
        const std::size_t anchor = break_start > 0 ? break_start - 1 : break_start;
        select_range(line_start_byte(anchor), line_end_byte(anchor), extend);
    }

    bool TextField::is_line_break_byte(std::size_t byte) const {
        // an offset past the value names no break, because there is no byte to read (§8.3)
        if (byte >= m_value.size())
            return false;
        // the first byte of a break and every continuation byte select the line the break ends (§8.3)
        return hard_line_break_length(m_value, byte) != 0 || hard_line_break_start_at(m_value, byte) != byte;
    }

    bool TextField::append_layout(const std::string& value) {
        // only a measured multi line run can reuse a prefix, because a single line has no rows to keep (§9.1)
        if (!m_multiline || m_text_engine == nullptr || m_layout.run == nullptr || m_layout.run->lines().empty() || m_measure_width <= 0.0f || has_marked_text())
            return false;
        // a value that does not extend the current one needs the full path, because a prefix is what is reused (§9.1)
        if (value.size() <= m_value.size() || value.compare(0, m_value.size(), m_value) != 0)
            return false;
        // a CRLF pair appended in two writes changes the old hard-break boundary (§9.1)
        if (m_line_numbers && !m_value.empty() && m_value.back() == '\r' && value[m_value.size()] == '\n')
            return false;
        // the follow policy reads the old run before the appended tail grows it (§8.2)
        const bool was_at_end = at_scroll_end();
        // the last line is the only one an append can change, because every earlier byte is untouched (§9.1)
        const ShapedRun::Line& last = m_layout.run->lines().back();
        // the suffix starts where that last line starts, so its shaped rows can replace it whole (§9.1)
        const std::string suffix = value.substr(last.start_byte);
        // only the tail is shaped, which is what makes appending to a long log linear rather than quadratic (§9.1)
        const TextLayout tail = m_text_engine->measure(suffix, m_measure_width, m_font_size, m_font_spec, text_direction_for(reading_direction()));
        // a tail the engine could not shape falls back to a full measure, which keeps every byte placed (§9.1)
        if (tail.run == nullptr || tail.run->lines().empty())
            return false;
        // new labels are prepared separately, so a wider number can fall back to a full remeasure (§8.2)
        std::vector<TextLayout> appended_line_number_layouts;
        // the cached maximum stays stable when every appended label fits the existing column (§8.2)
        float appended_column_width = m_line_number_column_width;
        if (m_line_numbers) {
            // the target labels are measured only for newly added logical lines, keeping log appends incremental (§9.1)
            const std::size_t target_line_count = logical_line_count(value);
            if (target_line_count > m_line_number_layouts.size()) {
                // only the missing suffix is prepared, because every existing label is still valid (§9.1)
                appended_line_number_layouts.reserve(target_line_count - m_line_number_layouts.size());
                for (std::size_t index = m_line_number_layouts.size(); index < target_line_count; index++) {
                    // the label uses the field font, which keeps the column typographically consistent (§9.1)
                    const std::string number = std::to_string(index + 1);
                    TextLayout label = m_text_engine->measure(number, 0.0f, m_font_size, m_font_spec, text_direction_for(reading_direction()));
                    // the widest new label decides whether the existing wrap width remains valid (§8.2)
                    appended_column_width = std::max(appended_column_width, label.size.width);
                    // the label is kept for the new logical line, which is what paint reads by index (§9.1)
                    appended_line_number_layouts.push_back(std::move(label));
                }
                // a wider column changes wrapping, so the caller takes the full measure path (§8.2)
                if (appended_column_width > m_line_number_column_width)
                    return false;
            }
        }
        // the prefix rows are copied whole, because their glyphs and origins did not change (§9.1)
        std::vector<ShapedRun::Line> lines;
        lines.reserve(m_layout.run->lines().size() - 1 + tail.run->lines().size());
        for (std::size_t index = 0; index + 1 < m_layout.run->lines().size(); index++)
            lines.push_back(m_layout.run->lines()[index]);
        // the tail rows keep their shape, but their byte offsets and baselines move into the old run (§9.1)
        const float baseline_shift = last.origin.y - tail.run->lines().front().origin.y;
        // a cluster is a 32 bit byte offset on every platform, so the line offset narrows once here (§9.1)
        const std::uint32_t cluster_shift = static_cast<std::uint32_t>(last.start_byte);
        // the tail lines are adjusted to continue from the last line of the existing layout (§9.1)
        for (ShapedRun::Line line : tail.run->lines()) {
            line.start_byte += last.start_byte;
            line.end_byte += last.start_byte;
            line.origin.y += baseline_shift;
            // the glyph clusters are byte offsets too, so they shift with the line they belong to (§9.1)
            for (ShapedGlyph& glyph : line.glyphs)
                glyph.cluster += cluster_shift;
            // append line
            lines.push_back(std::move(line));
        }
        // the widest row is what the composed run reports, which the full measure would have found too (§9.1)
        float width = 0.0f;
        for (const ShapedRun::Line& line : lines)
            width = std::max(width, line.width);
        // the composed run shares the font and source, because only the value appended to it (§9.1)
        m_layout.run = ShapedRun::make(std::move(lines), m_layout.run->font_size(), m_layout.run->font_hash(), m_layout.run->shape_source());
        // the height is the shifted tail height, which equals the full measure's row count (§9.1)
        m_layout.size = Size{.width = width, .height = baseline_shift + tail.size.height};
        // the run ends with a numbered empty row when its appended text ends in a hard break (§8.2)
        complete_trailing_line(m_layout, value);
        // the row metrics stay those of the shaped run, which a log keeps uniform (§9.1)
        m_layout.ascent = std::max(m_layout.ascent, tail.ascent);
        m_layout.descent = std::max(m_layout.descent, tail.descent);
        // the prepared labels join the cache only after the text append succeeds (§9.1)
        m_line_number_layouts.insert(m_line_number_layouts.end(), appended_line_number_layouts.begin(), appended_line_number_layouts.end());
        // the mark belonged to the old value, so the append drops it with the old tail (§8.3)
        m_marked_layout = TextLayout{};
        m_marked.clear();
        m_marked_composed.clear();
        m_marked_line_number_layouts.clear();
        m_marked_line_number_column_width = 0.0f;
        // the appended tail may have grown the range, so a view that followed the end stays there (§8.2)
        apply_follow(was_at_end);
        // a text change is a size change, so the layout passes must run again (§8.2)
        invalidate_layout();
        // the value paint changed either way, which is what an edit means (§6.1)
        invalidate();
        return true;
    }

    void TextField::remeasure() {
        // the runs about to be shaped follow the direction the tree declares, which measure compares against (§9.2)
        m_measure_direction = text_direction_for(reading_direction());
        // the follow policy reads the old run before the new measure replaces it (§8.2)
        const bool was_at_end = at_scroll_end();
        // the labels follow the current logical line count and font selection (§8.2, §9.1)
        refresh_line_number_layouts();
        // a field with no engine cannot measure, so the runs stay empty and the plate keeps its minimum (§9.1)
        if (m_text_engine == nullptr) {
            m_layout = TextLayout{};
            m_placeholder_layout = TextLayout{};
            // a field with no run has nothing to scroll, so the offset returns to the leading edge (§8.2)
            m_scroll_offset = 0.0f;
            invalidate_layout();
            invalidate();
            return;
        }
        // the runs are measured at the width the plate last wrapped at, so the edit path matches the paint (§8.2)
        const float width = m_multiline ? m_measure_width : 0.0f;
        m_layout = m_text_engine->measure(m_value, width, m_font_size, m_font_spec, text_direction_for(reading_direction()));
        // a trailing hard break names one final empty row, which the text engine does not emit (§8.2)
        complete_trailing_line(m_layout, m_value);
        // the hint run is measured too, because an empty field shows it (§8)
        m_placeholder_layout = m_text_engine->measure(m_placeholder, width, m_font_size, m_font_spec, text_direction_for(reading_direction()));
        // a trailing break in the hint also owns its final row (§8.2)
        complete_trailing_line(m_placeholder_layout, m_placeholder);
        // a fresh base run invalidates the composed one, because the mark is measured against a new value (§8.3)
        m_marked_layout = TextLayout{};
        m_marked.clear();
        m_marked_composed.clear();
        m_marked_line_number_layouts.clear();
        m_marked_line_number_column_width = 0.0f;
        // the new run may have changed the range, so a view that followed the end stays there (§8.2)
        apply_follow(was_at_end);
        // a text change is a size change, so the layout passes must run again (§8.2)
        invalidate_layout();
        // the value paint changed either way, which is what an edit means (§6.1)
        invalidate();
    }

    void TextField::refresh_line_number_layouts() {
        // a disabled option, single-line field, or absent engine has no labels to shape (§8.2)
        if (!m_multiline || !m_line_numbers || m_text_engine == nullptr) {
            // labels leave with the mode, so a later enable builds them from its own font and value (§9.1)
            m_line_number_layouts.clear();
            // a missing column reserves no width (§8.2)
            m_line_number_column_width = 0.0f;
            return;
        }
        // the logical count includes empty lines after every hard break (§8.2)
        const std::size_t count = logical_line_count(m_value);
        // removed labels may have owned the old maximum width, so a shrink recomputes the remaining maximum (§8.2)
        if (m_line_number_layouts.size() > count) {
            m_line_number_layouts.resize(count);
            m_line_number_column_width = 0.0f;
            for (const TextLayout& layout : m_line_number_layouts)
                m_line_number_column_width = std::max(m_line_number_column_width, layout.size.width);
        }
        // only missing labels are shaped, which keeps ordinary edits on an existing line inexpensive (§9.1)
        for (std::size_t index = m_line_number_layouts.size(); index < count; index++) {
            // the label is one-based, because the first logical row is line one (§8.2)
            const std::string number = std::to_string(index + 1);
            TextLayout layout = m_text_engine->measure(number, 0.0f, m_font_size, m_font_spec, text_direction_for(reading_direction()));
            // the widest label determines the reserved number column (§8.2)
            m_line_number_column_width = std::max(m_line_number_column_width, layout.size.width);
            // the cached layout is replayed directly by the render stage (§6.1, §9.1)
            m_line_number_layouts.push_back(std::move(layout));
        }
    }

    void TextField::refresh_marked_line_number_layouts(std::string_view text) {
        // each composition starts from the committed labels, because the mark only changes a provisional view (§8.3)
        m_marked_line_number_layouts.clear();
        // the temporary width follows only the layouts the mark paints (§8.2)
        m_marked_line_number_column_width = 0.0f;
        // a single-line field or absent engine has no logical gutter to build (§8.2)
        if (!m_multiline || !m_line_numbers || m_text_engine == nullptr)
            return;
        // the composed value can contain a different logical line count than the committed value (§8.3)
        const std::size_t count = logical_line_count(text);
        // committed labels are reused while they name the same one-based lines (§9.1)
        const std::size_t reused = std::min(count, m_line_number_layouts.size());
        // the widest reused label gives the temporary column its starting extent (§8.2)
        for (std::size_t index = 0; index < reused; index++) {
            // the committed layout already contains the same one-based label (§9.1)
            const TextLayout& layout = m_line_number_layouts[index];
            // the mark shares the immutable shaped run for an unchanged number (§9.1)
            m_marked_line_number_layouts.push_back(layout);
            // the widest reused label initializes the temporary column (§8.2)
            m_marked_line_number_column_width = std::max(m_marked_line_number_column_width, layout.size.width);
        }
        // only extra logical lines need new shaped labels (§9.1)
        for (std::size_t index = reused; index < count; index++) {
            // the label follows the field's font selection (§9.1)
            const std::string number = std::to_string(index + 1);
            TextLayout layout = m_text_engine->measure(number, 0.0f, m_font_size, m_font_spec, text_direction_for(reading_direction()));
            // the widest label reserves enough room for every provisional line number (§8.2)
            m_marked_line_number_column_width = std::max(m_marked_line_number_column_width, layout.size.width);
            // the label is cached for the row the composed run maps to (§9.1)
            m_marked_line_number_layouts.push_back(std::move(layout));
        }
    }

    void TextField::complete_trailing_line(TextLayout& layout, std::string_view text) const {
        // an unchanged field keeps its old row behavior unless the number column is active (§8.2)
        if (!m_multiline || !m_line_numbers || text.empty() || !ends_with_hard_line_break(text) || layout.run == nullptr || layout.run->lines().empty())
            return;
        // a test or alternate engine may already report the trailing empty row (§9.1)
        const ShapedRun::Line& last = layout.run->lines().back();
        if (last.glyphs.empty() && last.start_byte == text.size() && last.end_byte == text.size())
            return;
        // existing rows are copied because the immutable run is the render-stage input (§6.1, §9.1)
        std::vector<ShapedRun::Line> lines = layout.run->lines();
        // the added row inherits the last line's metrics, because it has no glyphs of its own (§9.1)
        ShapedRun::Line empty = last;
        // the final row carries no glyph or horizontal advance (§9.1)
        empty.glyphs.clear();
        empty.width = 0.0f;
        // the empty row starts and ends at the document byte after its final break (§9.1)
        empty.start_byte = text.size();
        empty.end_byte = text.size();
        // the baseline follows the last row by its ascent and descent (§9.1)
        empty.origin = Point{.x = 0.0f, .y = last.origin.y + last.ascent + last.descent};
        // the row height extends the content and its scroll range (§8.2)
        layout.size.height += empty.ascent + empty.descent;
        // the immutable run is rebuilt with the added empty row (§9.1)
        lines.push_back(std::move(empty));
        layout.run = ShapedRun::make(std::move(lines), layout.run->font_size(), layout.run->font_hash(), layout.run->shape_source());
    }

    const Color* TextField::value_colors() const {
        // without a theme the table is unused, because the resolver returns the field's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().text_field_text;
    }

    const Color* TextField::placeholder_colors() const {
        // without a theme the table is unused, because the resolver returns the field's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().text_field_placeholder;
    }

    const Color* TextField::line_number_colors() const {
        // without a theme the labels keep the field's subdued fallback colour (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers independently from the placeholder role (§6.1)
        return theme()->palette().text_field_line_number;
    }

    const Color* TextField::caret_colors() const {
        // without a theme the table is unused, because the resolver returns the field's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().text_field_caret;
    }

    const Color* TextField::selection_colors() const {
        // without a theme the table is unused, because the resolver returns the field's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().text_field_selection;
    }

    const Color* TextField::track_colors() const {
        // without a theme the table is unused, because the resolver returns the bar's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().scrollbar_track;
    }

    const Color* TextField::thumb_colors() const {
        // without a theme the table is unused, because the resolver returns the bar's own value (§6.1)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§6.1)
        return theme()->palette().scrollbar_thumb;
    }

    Color TextField::background() const {
        // a themed field reads through the plate role, which is what the theme answers (§8.4)
        return resolve(plate_colors(), Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    }

    float TextField::border_width() const {
        // an authored stroke or no theme keeps the width the node stored (§8.1)
        if (border_width_authored() || theme() == nullptr)
            return UiNode::border_width();
        // a themed field draws its hairline, which the theme sizes (§8.4)
        return 1.0f;
    }

    Color TextField::border_color() const {
        // without a theme the stroke keeps the colour the node stored (§8.1)
        if (theme() == nullptr)
            return UiNode::border_color();
        // an authored border wins, otherwise the theme resolves it by state so a focus carries the accent (§8.4)
        return resolve_authored(border_colors(), UiNode::border_color(), border_color_authored());
    }

    const Color* TextField::plate_colors() const {
        // without a theme the table is unused, because the resolver returns the field's own fill (§8.4)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§8.4)
        return theme()->palette().text_field_plate;
    }

    const Color* TextField::border_colors() const {
        // without a theme the table is unused, because the resolver returns the node's stroke (§8.4)
        if (theme() == nullptr)
            return nullptr;
        // the installed palette answers, because the theme owns the colour (§8.4)
        return theme()->palette().text_field_border;
    }

    const ControlMetrics& TextField::metrics() const {
        // the installed theme answers, because the sizing is one decision rather than a literal per widget (§8.2)
        if (theme() != nullptr)
            return theme()->metrics();
        // the fallback keeps the same numbers an unthemed field used before themes existed (§8.2)
        return default_metrics();
    }
} // namespace albor
