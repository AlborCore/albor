#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "albor/animation/animation_engine.h"
#include "albor/commands/undo_stack.h"
#include "albor/core/align.h"
#include "albor/core/clipboard.h"
#include "albor/core/scrollbar_visibility.h"
#include "albor/core/self_scrolling_content.h"
#include "albor/text/text_engine.h"
#include "albor/ui/caret_target.h"
#include "albor/widgets/menu_popup.h"
#include "albor/widgets/widget.h"

namespace albor
{
    // the menu a context request presents, which the generated builder fills at open time (§8.3)
    class Menu;

    // one styled byte range over a field's shaped run, which is what syntax highlighting and diagnostics paint (§9.1)
    struct TextDecoration
    {
        // the first byte the decoration covers, which is inclusive (§9.1)
        std::size_t start = 0;

        // the byte the decoration stops before, which is the half open end (§9.1)
        std::size_t end = 0;

        // the colour the covered glyphs take, where a transparent colour keeps the field colour (§9.1)
        Color foreground = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);

        // the band under the covered glyphs, where a transparent colour draws no band (§9.1)
        Color background = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);

        // whether the range carries a one pixel underline, which is what a diagnostic uses (§9.1)
        bool underline = false;
    };

    // the widget that edits one or more lines of text, which is what a form field or a search box is (§8)
    class TextField final : public Widget, public CaretTarget, public TextInputTarget, public SelfScrollingContent
    {
    public:
        // build a field over the engines it reads, with an empty value (§8) the text engine is borrowed, not owned (§9.1)
        TextField(BindingEngine* engine, TextEngine* text_engine, std::string value = {}, std::string explicit_id = {});

        // end the blink before the field dies, because the animation the engine holds would keep calling into it (§7.3)
        ~TextField() override;

        // measure against the text engine, because a field takes the extent of the run it edits (§8.2, §9.1)
        void measure(const SizeConstraints& constraints, Size& out_size) override;

        // assign the bounds of the field, which the parent does after measuring (§8.2)
        void arrange(const Rect& bounds) override;

        // record the value or the placeholder and the caret between them, which is the whole paint of a field (§6.1)
        void paint_content(RenderContext& context) override;

        // override: a hidden or a disabled field is not a hit, because it refuses everything it would answer (§8.3)
        [[nodiscard]] bool hit_test(Point logical_point) const override;

        // override: answer every event a field edits through, claiming the ones it acts on (§8.3)
        void dispatch_event(Event& event) override;

        // override: offer the built-in menu after an authored handler declines the request (§8.3)
        [[nodiscard]] bool request_context_menu(Point logical_point) override;

        // override: close the menu before a hidden field leaves the frame (§5.1)
        void set_visible(bool visible) override;

        // install the work that fills the menu, which the generated builder supplies at open time (§8.3)
        void set_context_menu_builder(std::function<void(Menu&)> builder);

        // append the standard editing group, which the generated builder positions (§8.3)
        void append_standard_context_menu(Menu& menu);

        // override: announce the field as a text field whose value is the text it edits (§10.1)
        [[nodiscard]] SemanticNode semantic_node() const override;

        // override: hand out the plate fill the value draws over, which the theme owns when one is installed (§8.4)
        [[nodiscard]] Color background() const override;

        // override: hand out how wide the field strokes its border, which the theme owns (§8.4)
        [[nodiscard]] float border_width() const override;

        // override: hand out the border colour the field strokes, which resolves by state (§8.4)
        [[nodiscard]] Color border_color() const override;

        // replace the edited text, which remeasures and moves the caret inside the new extent (§9.1)
        void set_value(std::string value);

        // hand out the edited text, which is the published value (§10.1)
        [[nodiscard]] const std::string& value() const;

        // replace the hint an empty field draws, which remeasures because a hint has a run of its own (§9.1)
        void set_placeholder(std::string placeholder);

        // hand out the hint an empty field draws (§8)
        [[nodiscard]] const std::string& placeholder() const;

        // set or clear the read only state, which refuses edits but still takes focus and still permits selection (§8.3)
        void set_read_only(bool read_only);

        // report whether the field refuses edits but still takes focus (§8.3)
        [[nodiscard]] bool read_only() const;

        // set or clear the disabled state, which refuses everything a field would answer (§18.7)
        void set_disabled(bool disabled);

        // override: report whether the field refuses everything, which the hit test and the dispatch both refuse on (§8.3)
        [[nodiscard]] bool disabled() const override;

        // set or clear the multi line mode, which remeasures because the runs wrap and the plate grows (§8.2)
        void set_multiline(bool multiline);

        // report whether the field edits more than one line (§8.3)
        [[nodiscard]] bool multiline() const;

        // set or clear whether the multi line field shows logical line numbers (§8.2)
        void set_line_numbers(bool line_numbers);

        // report whether this field is configured to show line numbers (§8.2)
        [[nodiscard]] bool line_numbers() const;

        // set the vertical alignment the run takes inside the plate, which an editor surface pins to the top (§8.2)
        void set_content_align(Align align);

        // hand out the authored content alignment, where inherit leaves the placement to the mode (§8.2)
        [[nodiscard]] Align content_align() const;

        // replace the font size the value is measured at, which remeasures because the metrics changed (§9.1)
        void set_font_size(float font_size);

        // hand out the font size the value is measured at (§9.1)
        [[nodiscard]] float font_size() const;

        // replace the family the value is measured with, which remeasures because the face may change (§9.1, AD-34)
        void set_font_family(std::string family);

        // replace the weight the value is measured with, which remeasures because the face may change (§9.1, AD-34)
        void set_font_weight(FontWeight weight);

        // replace the fallback families the value resolves when the named one is absent (§9.1, AD-34)
        void set_font_fallback(std::vector<std::string> fallback);

        // place the caret at a byte offset, clamped into the value, which is where it draws (§8.3)
        void set_caret(std::size_t byte);

        // hand out the byte offset the caret stands at, which is the active end of a selection (§8.3)
        [[nodiscard]] std::size_t caret() const;

        // set the selection over a byte span, which collapses when the offsets meet (§8.3)
        void set_selection(std::size_t start, std::size_t end);

        // hand out the first byte of the selection, which is where an edit replaces (§8.3)
        [[nodiscard]] std::size_t selection_start() const;

        // hand out the last byte of the selection, which is where an edit stops (§8.3)
        [[nodiscard]] std::size_t selection_end() const;

        // report whether a non empty selection is active, which is what copy and cut read (§8.3)
        [[nodiscard]] bool has_selection() const;

        // select the whole value, which is what select all means on a field (§8.3)
        void select_all();

        // place the selection onto the clipboard, which a read only field still answers (§8.3)
        void copy();

        // cut the selection to the clipboard, which an edit a read only field refuses (§8.3)
        void cut();

        // insert the clipboard at the caret over the selection, which is what a paste is (§8.3)
        void paste();

        // reverse the last edit, which the bound stack answers when one is bound (§18)
        void undo();

        // reapply the last reversed edit, which the bound stack answers when one is bound (§18)
        void redo();

        // bind the stack the edits record into, which is borrowed and must outlive the field until it is unbound (§18)
        void bind_undo_stack(UndoStack* stack);

        // hand out the bound stack, which is null while edits record nothing (§18)
        [[nodiscard]] UndoStack* undo_stack() const;

        // install the clipboard the copy and paste reach through, which is borrowed and may be null (§3.5)
        void set_clipboard(Clipboard* clipboard);

        // hand out the clipboard the field copies through, which is the one handed over or the process one (§3.5)
        [[nodiscard]] Clipboard* clipboard() const;

        // hand out the ascent of the line the field draws, which is what an overlay places content by (§9.1)
        [[nodiscard]] float line_ascent() const;

        // hand out the descent of the line the field draws, which is the pair member (§9.1)
        [[nodiscard]] float line_descent() const;

        // hand out the x the given byte offset sits at within its own line, which is what an overlay aligns to (§9.1)
        [[nodiscard]] float x_at_byte(std::size_t byte) const;

        // hand out the rect the caret draws at, in bounds coordinates, which an anchor resolves relatives against (§9.1)
        [[nodiscard]] Rect caret_rect() const override;

        // override: take or drop the focus, which starts or ends the blink a caret is (§8.3)
        void set_focused(bool focused) override;

        // override: suspend the caret while the window does not hold key status, which keeps the focus (§8.3)
        void set_window_active(bool active) override;

        // override: hand out the selection in utf16 units, which is what an input method replaces by range (§8.3)
        [[nodiscard]] TextInputRange selection_range() const override;

        // report whether the field shows a caret at this instant, which the blink decides (§8.3)
        [[nodiscard]] bool shows_caret() const;

        // report whether a composition is active, which is what an input method paints (§8.3)
        [[nodiscard]] bool has_marked_text() const;

        // hand out the marked string a composition holds, which is empty when none is (§8.3)
        [[nodiscard]] const std::string& marked_text() const;

        // hand out where the field places the first byte of its text, which is what an overlay aligns to (§9.1)
        [[nodiscard]] Point text_origin() const;

        // install the handler every edit reaches, which a live validation reads (§8)
        void set_on_change(std::function<void(const std::string&)> handler);

        // install the handler an explicit commit reaches, which a field finalisation reads (§8)
        void set_on_commit(std::function<void(const std::string&)> handler);

        // hand out the run the value was measured at, which the paint draws and the tests read (§9.1)
        [[nodiscard]] const TextLayout& layout() const;

        // hand out how far the content is scrolled from its leading edge, which the paint translates by (§8.2)
        [[nodiscard]] float scroll_offset() const;

        // hand out how far the content can still scroll, which is zero while it fits (§8.2)
        [[nodiscard]] float maximum_scroll_offset() const;

        // move the offset to an absolute place, clamped into the range, which a programmatic scroll is (§8.2)
        void scroll_to(float offset);

        // move the offset by a signed amount, where positive moves toward the end, and report whether it moved (§8.3)
        bool scroll_by(float amount);

        // set the policy that keeps the end visible as content grows, where scrolling away pauses it (§8.2)
        void set_follow_end(bool follow_end);

        // report whether the field follows its end as content grows (§8.2)
        [[nodiscard]] bool follow_end() const;

        // reveal the row a byte sits on without moving the caret, which is what a text location seek is (§8.3)
        void scroll_to_byte(std::size_t byte);

        // set when the field draws its bar, which is a per instance decision the author owns (§8)
        void set_scrollbar_visibility(ScrollbarVisibility visibility);

        // hand out when the field draws its bar, which is the policy this instance carries (§8)
        [[nodiscard]] ScrollbarVisibility scrollbar_visibility() const;

        // report whether the bar is drawn right now, which is what the policy resolves to (§8)
        [[nodiscard]] bool scrollbar_visible() const;

        // override: report whether the field keeps its own viewport, which a scroll container must respect (§8.2)
        [[nodiscard]] bool owns_vertical_scroll() const override;

        // replace the styled ranges over the shaped value, which syntax highlighting and diagnostics paint (§9.1)
        void set_decorations(std::vector<TextDecoration> decorations);

        // hand out the styled ranges the field paints (§9.1)
        [[nodiscard]] const std::vector<TextDecoration>& decorations() const;

        // remove every styled range, which restores the single colour path (§9.1)
        void clear_decorations();

    private:
        // replace the bytes of a span with the text given, which is what every mutation goes through to signal once (§8)
        void replace_range(std::size_t start, std::size_t end, std::string_view text);

        // remove the bytes between two offsets, which is what a removal edit is (§8)
        void remove_range(std::size_t start, std::size_t end);

        // open the menu at a field-local point, which is the built-in request path (§8.3)
        void open_context_menu(Point local_point);

        // hide the live menu, which an activation, a hide or a disable asks for (§5.1)
        void close_context_menu();

        // fill the menu with the generated declaration or the standard group, which is the open-time body (§8.3)
        void build_context_menu(Menu& menu);

        // strip the line breaks a single line field cannot hold, which every write path goes through (§8.3)
        [[nodiscard]] std::string strip_line_breaks(std::string text) const;

        // hand out the bound stack only while its token is alive, because a destroyed stack cannot be called (§18)
        [[nodiscard]] UndoStack* live_undo_stack() const;

        // record the edit that just ran, which the bound stack reverses by (§18)
        void record_edit(std::string before_value, std::size_t before_caret);

        // restore a snapshot, which is what an undo and a redo both arrive through (§18)
        void restore(std::string value, std::size_t caret);

        // move the caret without collapsing the selection, which is what a drag or a shift key does (§8.3)
        void extend_caret(std::size_t byte);

        // select the word under a byte, which is what a double click does (§8.3)
        void select_word_at(std::size_t byte, bool extend);

        // select the line under a byte, which is what a triple click does (§8.3)
        void select_line_at(std::size_t byte, bool extend);

        // publish a range while keeping the anchor, which is what a shift double click extends (§8.3)
        void select_range(std::size_t first, std::size_t last, bool extend);

        // report whether a byte belongs to a hard line break, which selects the line rather than the word (§8.3)
        [[nodiscard]] bool is_line_break_byte(std::size_t byte) const;

        // hand out the byte one caret step lands before the given one, which crosses a line break (§9.1)
        [[nodiscard]] std::size_t step_backward_byte(std::size_t byte) const;

        // hand out the byte one caret step lands after the given one, which crosses a line break (§9.1)
        [[nodiscard]] std::size_t step_forward_byte(std::size_t byte) const;

        // hand out the byte span an event asks to replace, which an input method names in its own units (§8.3)
        [[nodiscard]] std::pair<std::size_t, std::size_t> replacement_span(const std::optional<TextInputRange>& range) const;

        // hand out the row a y coordinate falls in, which a press on a multi line field resolves against (§8.3)
        [[nodiscard]] std::size_t line_at_y(float pointer_y) const;

        // hand out the byte a point resolves to, which is the row it landed on and the x within it (§8.3)
        [[nodiscard]] std::size_t byte_at_point(Point logical_point) const;

        // hand out the byte one line above the caret, which keeps the column goal (§8.3)
        [[nodiscard]] std::size_t step_up_byte(std::size_t byte) const;

        // hand out the byte one line below the caret, which keeps the column goal (§8.3)
        [[nodiscard]] std::size_t step_down_byte(std::size_t byte) const;

        // hand out the byte the line of the caret begins at, which is what a home key hits (§8.3)
        [[nodiscard]] std::size_t line_start_byte(std::size_t byte) const;

        // hand out the byte the line of the caret ends at, which is what an end key hits (§8.3)
        [[nodiscard]] std::size_t line_end_byte(std::size_t byte) const;

        // hand out the byte a caret stops at within a line, folding the break back onto the row it ends (§9.1)
        [[nodiscard]] std::size_t caret_byte_on_line(std::size_t line, std::size_t byte) const;

        // the x coordinate of the caret within the line it stands on, which a vertical move keeps (§8.3)
        [[nodiscard]] float caret_goal_x() const;

        // hand out where the run's top edge sits before the scroll, which the paint and the caret hang from (§8.2)
        [[nodiscard]] float content_top() const;

        // hand out the alignment the run takes, which the mode decides while none is authored (§8.2)
        [[nodiscard]] Align resolved_content_align() const;

        // hand out the run a paint records, which culls lines outside the clip (§6.2, §9.1)
        [[nodiscard]] TextLayout visible_layout(const TextLayout& displayed, const Rect& clip, float draw_y) const;

        // hand out the top edge a run takes inside the plate, which an overflowing run pins to the top (§8.2)
        [[nodiscard]] float aligned_top(const TextLayout& run) const;

        // hand out where a displayed run paints from, the value top when it has a value, else its own alignment (§8.2)
        [[nodiscard]] float displayed_top(const TextLayout& displayed) const;

        // hand out the scroll offset clamped into the range, which is the single clamp every writer uses (§8.2)
        [[nodiscard]] float clamped_scroll_offset(float offset) const;

        // report whether the view sits at the end of its scroll range, which the follow policy reads (§8.2)
        [[nodiscard]] bool at_scroll_end() const;

        // keep the end visible after a content or viewport change when the policy is on and the view was at the end (§8.2)
        void apply_follow(bool was_at_end);

        // scroll so the row a byte sits on is inside the viewport, which the caret follow and the byte seek share (§8.3)
        void reveal_byte(std::size_t byte);

        // scroll so the caret's line is inside the viewport, which is what keeps the caret on screen (§8.3)
        void ensure_caret_visible();

        // scroll the content by the overshoot of a drag past an edge, then the caret follow bounds where it lands (§8.3)
        void autoscroll_for_drag(Point logical_position);

        // hand out the byte a page lands on and how far the run moves with it, which is what a page key asks (§8.3)
        [[nodiscard]] std::pair<std::size_t, float> page_target(bool forward) const;

        // write the offset through the one clamp and report whether it moved, which every scroll writer shares (§8.2)
        bool move_offset(float destination);

        // hand out the width the theme declares, which the measure reserves as the bar gutter (§8.2)
        [[nodiscard]] float bar_extent() const;

        // hand out the bar width the plate can hold, which is what the paint and the thumb use (§8.2)
        [[nodiscard]] float drawn_bar_extent() const;

        // report whether the policy reserves a gutter, which is what the wrap width and the paint read (§8)
        [[nodiscard]] bool bar_reserved() const;

        // hand out the strip the bar is drawn in, which is the area the bar damages (§6.1)
        [[nodiscard]] Rect scrollbar_track_rect() const;

        // draw the bar in its reserved gutter, which is what reports where the offset sits (§6.1)
        void paint_scrollbar(RenderContext& context) const;

        // hand out the bar the current offset puts at this place, which is what the travel is read from (§8.2)
        [[nodiscard]] Rect thumb_rect() const;

        // follow a pointer that is dragging the thumb, which maps the travel onto the offset (§8.3)
        void drag_thumb_to(Point logical_position);

        // hand out the groove colour for the current state, which is null without a theme (§6.1)
        [[nodiscard]] const Color* track_colors() const;

        // hand out the thumb colour for the current state, which is null without a theme (§6.1)
        [[nodiscard]] const Color* thumb_colors() const;

        // report whether the caret can paint at all, which the blink tick reads without its phase (§8.3)
        [[nodiscard]] bool caret_paints() const;

        // schedule the blink on the engine the tree was handed, because time is the engine's to advance (§7.3)
        void start_blink();

        // cancel the blink that is running, which losing the focus or a new phase does (§7.3)
        void stop_blink();

        // show the caret and start its phase again, which a move or an edit does (§8.3)
        void restart_blink();

        // paint the selection over the value, which the value paints over (§6.1)
        void paint_selection(RenderContext& context);

        // paint one label for each visible logical line start (§8.2, §9.1)
        void paint_line_numbers(RenderContext& context, const TextLayout& displayed, float draw_y) const;

        // hand out the highlight rect one line covers within a span, which the paint and the damage share (§8.3)
        [[nodiscard]] Rect selection_rect(std::size_t line, std::size_t span_start, std::size_t span_end) const;

        // hand out the union of a span's highlight rects, which bounds the damage a selection change makes (§6.1)
        [[nodiscard]] Rect selection_bounds(std::size_t span_start, std::size_t span_end) const;

        // paint the background bands of the styled ranges, which sit under the value (§9.1)
        void paint_decoration_backgrounds(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const;

        // paint the foreground glyphs of the styled ranges over the base run (§9.1)
        void paint_decoration_foregrounds(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const;

        // paint the underlines of the styled ranges, which mark a diagnostic or a spelling error (§9.1)
        void paint_decoration_underlines(RenderContext& context, const TextLayout& displayed, Point origin, float draw_y) const;

        // build the glyph subset one range covers, which keeps the range on the field's existing shaped run (§9.1)
        [[nodiscard]] TextLayout decoration_layout(const TextLayout& displayed, const TextDecoration& decoration) const;

        // paint the underline a composition marks its provisional string with (§8.3)
        void paint_mark_underline(RenderContext& context);

        // paint the caret of the field, which the value and the hint both sit beside (§6.1)
        void paint_caret(RenderContext& context);

        // shape only the tail of an appended value, which is what keeps a growing log linear (§9.1)
        [[nodiscard]] bool append_layout(const std::string& value);

        // lay out the run of a fresh state, which is what every text member change needs (§9.1)
        void remeasure();

        // refresh the labels and their widest extent after the value or font changes (§8.2, §9.1)
        void refresh_line_number_layouts();

        // refresh the temporary labels a composition may add before its commit (§8.2, §9.1)
        void refresh_marked_line_number_layouts(std::string_view text);

        // add the empty row a trailing hard break names, which the text engine omits (§8.2, §9.1)
        void complete_trailing_line(TextLayout& layout, std::string_view text) const;

        // hand out the leading gutter width the line-number column reserves (§8.2)
        [[nodiscard]] float line_number_gutter_width() const;

        // the colours the value text resolves through, which are the palette when a theme is installed (§6.1)
        [[nodiscard]] const Color* value_colors() const;

        // the colours the placeholder resolves through, which are the palette when a theme is installed (§6.1)
        [[nodiscard]] const Color* placeholder_colors() const;

        // the colours logical line labels resolve through, which are distinct from the placeholder role (§6.1)
        [[nodiscard]] const Color* line_number_colors() const;

        // the colours the caret resolves through, which are the palette when a theme is installed (§6.1)
        [[nodiscard]] const Color* caret_colors() const;

        // the colours the selection resolves through, which are the palette when a theme is installed (§6.1)
        [[nodiscard]] const Color* selection_colors() const;

        // the plate colours the field resolves through, which are the installed palette when a theme is present (§8.4)
        [[nodiscard]] const Color* plate_colors() const;

        // the border colours the field resolves through, which are the installed palette when a theme is present (§8.4)
        [[nodiscard]] const Color* border_colors() const;

        // hand out the metrics the field measures from, which the theme sets and the default answers (§8.2)
        [[nodiscard]] const ControlMetrics& metrics() const;

        // the text engine that measures the runs, which the application owns (§9.1)
        TextEngine* m_text_engine = nullptr;

        // the run the value was measured at (§9.1)
        TextLayout m_layout;

        // the styled ranges over the value, which paint over the shaped run without reshaping it (§9.1)
        std::vector<TextDecoration> m_decorations;

        // the run the placeholder was measured at, which an empty field draws instead (§9.1)
        TextLayout m_placeholder_layout;

        // the cached labels the line-number column paints, where the index is the one-based line minus one (§9.1)
        std::vector<TextLayout> m_line_number_layouts;

        // the cached labels a composition displays, which may have a different logical line count (§8.3, §9.1)
        std::vector<TextLayout> m_marked_line_number_layouts;

        // the run the composed text was measured at, which a mark paints instead of the value (§9.1)
        TextLayout m_marked_layout;

        // the marked string a composition holds, which a commit resolves (§8.3)
        std::string m_marked;

        // the composed value the marked run was shaped from, which maps its visual rows to logical lines (§8.3, §9.1)
        std::string m_marked_composed;

        // the edited text, which is the value a handler reads as well (§8)
        std::string m_value;

        // the hint an empty field draws (§8)
        std::string m_placeholder;

        // the byte offset the caret stands at, which is the active end of a selection (§8.3)
        std::size_t m_caret = 0;

        // the byte offset a selection is anchored at, which the caret moves away from (§8.3)
        std::size_t m_anchor = 0;

        // the x the caret aims for within its line, which a vertical move carries between lines (§8.3)
        float m_goal_x = 0.0f;

        // whether a press drag is extending the selection, which a release or a caret placement ends (§8.3)
        bool m_dragging = false;

        // whether the field edits more than one line, which wraps the runs and grows the plate (§8.2)
        bool m_multiline = false;

        // whether logical line numbers are requested, which only paints in multi line mode (§8.2)
        bool m_line_numbers = false;

        // the widest cached label, which sizes the number column without scanning it during layout (§8.2)
        float m_line_number_column_width = 0.0f;

        // the widest temporary label, which can widen the gutter until composition commits (§8.2, §8.3)
        float m_marked_line_number_column_width = 0.0f;

        // the vertical alignment the run takes inside the plate, which follows the mode while it is inherited (§8.2)
        Align m_content_align = Align::Inherit;

        // how far the content is scrolled from its leading edge, which the caret and the follow policy drive (§8.2)
        float m_scroll_offset = 0.0f;

        // whether the field keeps its end visible as content grows, which a live log turns on (§8.2)
        bool m_follow_end = false;

        // when the bar is drawn, which is a per instance policy (§8)
        ScrollbarVisibility m_visibility = ScrollbarVisibility::AsNeeded;

        // whether a drag is holding the thumb, which is what a pointer move steers (§8.3)
        bool m_dragging_thumb = false;

        // the offset the drag began at, so the pointer measures against where the thumb started (§8.3)
        float m_drag_origin_offset = 0.0f;

        // the pointer position the drag began at, which is the other half of that measurement (§8.3)
        Point m_drag_origin{0.0f, 0.0f};

        // the width the wrapped runs were last measured at, which the edit path reuses so it wraps like the paint (§8.2)
        float m_measure_width = 0.0f;

        // the size the runs are measured at (§9.1)
        float m_font_size = TextEngine::DEFAULT_FONT_SIZE;

        // the font selection the runs are measured with, which the declarative properties fill (§9.1, AD-34)
        FontSpec m_font_spec;

        // the direction the current runs were shaped in, which a changed tree direction invalidates (§9.2)
        TextDirection m_measure_direction = TextDirection::Ltr;

        // whether the field refuses edits but still takes focus (§8.3)
        bool m_read_only = false;

        // whether the window holds key status, which suspends the caret without dropping the focus (§8.3)
        bool m_window_active = true;

        // whether the caret is in its visible blink phase, which a focused field alternates (§8.3)
        bool m_caret_visible = false;

        // the running blink, which the engine hands out and a focus change ends (§7.3)
        AnimationHandle m_blink = 0;

        // the engine that issued the blink, which is what cancels it after the tree drops it (§7.3)
        AnimationEngine* m_blink_engine = nullptr;

        // override: retire the blink on the old engine and restart it on the new one (§7.3)
        void on_animation_engine_changed(AnimationEngine* engine) override;

        // whether the field refuses everything, which a bound command wins over (§18.7)
        bool m_disabled = false;

        // the fill of the value text, which the resolver replaces when a theme is installed (§6.1)
        Color m_foreground{0.92f, 0.94f, 0.96f, 1.0f};

        // the fill of the placeholder, which sits de-emphasised behind the value (§6.1)
        Color m_placeholder_foreground{0.58f, 0.60f, 0.64f, 1.0f};

        // the fill of the caret, which is the bar the value hangs beside (§6.1)
        Color m_caret_foreground{0.94f, 0.96f, 0.98f, 1.0f};

        // the fill of the selection, which the value sits over (§6.1)
        Color m_selection_foreground{0.20f, 0.55f, 0.90f, 0.35f};

        // the handler every edit reaches, which carries the value (§8)
        std::function<void(const std::string&)> m_on_change;

        // the handler an explicit commit reaches, which carries the value (§8)
        std::function<void(const std::string&)> m_on_commit;

        // the clipboard the copy and paste reach through, which is null while none is installed (§3.5)
        Clipboard* m_clipboard = nullptr;

        // the stack the edits record into, which is null while edits record nothing (§18)
        UndoStack* m_undo_stack = nullptr;

        // whether the stack is still alive, which a borrowed pointer alone cannot prove (§18)
        std::shared_ptr<const bool> m_undo_lifetime;

        // the token the field revokes before it dies, which makes every stored edit unreachable (§18)
        std::shared_ptr<UndoOwner> m_undo_owner;

        // the live menu surface, which the field owns and releases with itself (§5.1)
        MenuPopup m_menu_popup;

        // the generated body that fills the menu, which is empty while the standard group is the only menu (§8.3)
        std::function<void(Menu&)> m_context_menu_builder;
    };
} // namespace albor
