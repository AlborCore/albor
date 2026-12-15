#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "albor/animation/animation_engine.h"
#include "albor/commands/shortcut.h"
#include "albor/ui/popup_key_target.h"
#include "albor/widgets/widget.h"

namespace albor
{
    // the shared action object a menu item binds, declared ahead of its definition (§18.1)
    class Command;

    // the text half of the framework, which a menu pass measures its rows through (§9.1)
    class TextEngine;

    // one row of a menu, which the menu adopts and lays out (§18.2)
    class MenuItem;

    // the thin rule that separates groups of menu items, which is not an action itself (§18.2)
    class MenuSeparator final : public Widget
    {
    public:
        // build a separator over the engine that settles its properties (§8)
        explicit MenuSeparator(BindingEngine* engine, std::string explicit_id = {});

        // override: a separator measures as one thin line, because it only separates (§8.2)
        void measure(const SizeConstraints& constraints, Size& out_size) override;

        // override: record the rule across the arranged width (§6.1)
        void paint_content(RenderContext& context) override;

        // override: a separator is not a hit, because it carries no action (§8.3)
        [[nodiscard]] bool hit_test(Point logical_point) const override;

        // override: a separator is never a focus stop, because there is nothing to activate (§8.3)
        [[nodiscard]] bool accepts_focus() const override;

        // override: a separator means nothing to a reader, so it announces no role (§10.1)
        [[nodiscard]] SemanticNode semantic_node() const override;

        // replace the horizontal inset the rule leaves at either end (§6.1)
        void set_inset(float inset);

        // hand out the inset the rule leaves, which the theme names while none is authored (§6.1)
        [[nodiscard]] float inset() const;

        // replace the thickness of the rule, which is the height the row measures (§6.1)
        void set_width(float width);

        // hand out the thickness of the rule, which the theme names while none is authored (§6.1)
        [[nodiscard]] float width() const;

    private:
        // the inset the rule leaves, which the theme replaces while none is authored (§6.1)
        float m_inset = 0.0f;

        // whether the author wrote the inset, because an explicit value wins over the theme (§6.1)
        bool m_inset_set = false;

        // the thickness the rule draws, which the theme replaces while none is authored (§6.1)
        float m_width = 1.0f;

        // whether the author wrote the thickness, because an explicit value wins over the theme (§6.1)
        bool m_width_set = false;
    };

    // the ordered set of menu items and separators, which is the in-tree menu the shell hosts (§18.2)
    class Menu final : public Widget, public PopupKeyTarget
    {
    public:
        // build an empty menu over the engines its rows and its text need (§8, §9.1)
        explicit Menu(BindingEngine* engine, TextEngine* text_engine, std::string explicit_id = {});

        // cancel the hover timer before the rows and submenus unwind (§18.2)
        ~Menu() override;

        // adopt one command as a row, which is the shared action object the menu presents (§18.1)
        MenuItem& add_item(Command& command, const ShortcutTable* shortcuts = nullptr, Shortcut shortcut = {});

        // adopt a label as a local row, which runs the handler the caller installs (§8.3, §18.2)
        MenuItem& add_item(std::string label, std::string explicit_id = {});

        // adopt a separator, which groups the rows around it (§18.2)
        MenuSeparator& add_separator();

        // adopt a row that opens a child menu, which cascades beside it (§18.2)
        Menu& add_submenu(std::string label, std::string explicit_id = {});

        // install the work that runs before a row acts, which a popup owner closes its surface in (§18.3)
        void set_on_activating(std::function<void()> handler);

        // override: measure the visible rows stacked inside the padding (§8.2)
        void measure(const SizeConstraints& constraints, Size& out_size) override;

        // override: place the visible rows inside the scroll viewport and the submenus beside them (§8.2)
        void arrange(const Rect& bounds) override;

        // override: a menu announces itself as a menu, because it presents its rows (§10.1)
        [[nodiscard]] SemanticNode semantic_node() const override;

        // override: the focus belongs to a row, because a menu is a container (§8.3)
        [[nodiscard]] bool accepts_focus() const override;

        // override: arrow keys move between visible enabled rows, and escape drops the focus (§8.3)
        void dispatch_event(Event& event) override;

        // override: accept the keys an owner window forwards into the popup it keeps active (§8.3)
        bool dispatch_popup_key(Event& event) override;

        // override: report whether an escape that only closed a submenu keeps the surface open (§5.1, §18.2)
        [[nodiscard]] bool popup_escape_dismisses() const override;

        // override: report whether an activation that only opened a submenu keeps the surface open (§5.1, §18.2)
        [[nodiscard]] bool popup_activation_dismisses() const override;

        // override: close every submenu when the platform dismisses the popup (§5.1, §18.2)
        void popup_did_close() override;

        // override: hide the whole cascade when the menu leaves the screen (§18.2)
        void set_visible(bool visible) override;

        // override: paint the rows through the viewport and the submenus above the card (§6.2, §18.2)
        void paint_children(RenderContext& context) override;

        // override: reject a point that lands on a row scrolled out of the viewport (§8.3)
        [[nodiscard]] bool hit_test(Point logical_point) const override;

        // override: include the open submenu cards, because they paint outside the parent card (§6.1)
        [[nodiscard]] Rect visual_bounds() const override;

        // replace the inset between the menu edge and its rows (§8.2)
        void set_padding(float padding);

        // hand out the inset the menu applies (§8.2)
        [[nodiscard]] float padding() const;

        // replace the gap between two rows (§8.2)
        void set_spacing(float spacing);

        // hand out the gap between two rows (§8.2)
        [[nodiscard]] float spacing() const;

        // replace the menu face, which is the surface the rows sit on (§6.1)
        void set_background(Color background);

        // override: hand out the menu face (§6.1)
        [[nodiscard]] Color background() const override;

        // replace the corner radius, where a negative value draws the hard edge (§6.2)
        void set_corner_radius(float radius);

        // override: hand out the radius the menu face draws (§6.2)
        [[nodiscard]] float corner_radius() const override;

        // override: draw the cast under the card, then the panel face and its hairline (§6.1, §6.2)
        void paint_background(RenderContext& context) override;

        // override: hand out the hairline the theme gives a floating card (§8.4)
        [[nodiscard]] float border_width() const override;

        // override: hand out the hairline colour the theme gives a floating card (§8.4)
        [[nodiscard]] Color border_color() const override;

        // replace the cast the menu throws, where an empty shadow still wins over the theme (§6.2)
        void set_shadow(Shadow shadow);

        // hand out the cast the menu throws, which the popup sizes its margin from (§6.2)
        [[nodiscard]] Shadow shadow() const;

        // hand out the cast a submenu throws onto its parent, which lifts it above the card (§6.2)
        [[nodiscard]] static Shadow submenu_shadow();

        // hand out how far the cast paints past the card, which the popup reserves as its margin (§5.2)
        [[nodiscard]] float shadow_reach() const;

        // replace the ceiling the menu applies before its rows scroll (§8.2)
        void set_maximum_height(float height);

        // hand out the ceiling the menu applies, which the theme names while none is authored (§8.2)
        [[nodiscard]] float maximum_height() const;

        // present the menu inside a larger popup surface, which keeps the card at its natural extent (§18.2)
        void set_popup_surface(bool surface);

        // hand out the card the menu paints, which is the arranged box outside a popup surface (§8.2)
        [[nodiscard]] Rect card_bounds() const;

        // install the work an outside press in the popup surface runs, which dismisses the surface (§5.1)
        void set_on_dismiss(std::function<void()> handler);

        // replace the delay before hovering a submenu row opens it (§8.3, §18.2)
        void set_submenu_hover_delay(std::chrono::milliseconds delay);

        // hand out the hover delay the menu applies (§18.2)
        [[nodiscard]] std::chrono::milliseconds submenu_hover_delay() const;

        // hand out the offset the rows present, which a wheel or a key moves (§8.2)
        [[nodiscard]] float scroll_offset() const;

        // hand out how far the rows can still move, which is zero while they fit (§8.2)
        [[nodiscard]] float maximum_scroll_offset() const;

        // report whether the rows are taller than the viewport, which the affordances follow (§8.2)
        [[nodiscard]] bool scrollable() const;

        // move the offset by a signed amount and report whether it moved (§8.3)
        bool scroll_by(float amount);

        // move the offset to an absolute place and report whether it moved (§8.2)
        bool scroll_to(float offset);

        // hand out the default row, which Return runs while no row is focused (§8.3)
        [[nodiscard]] MenuItem* default_item() const;

    private:
        // move the focus one visible enabled row forward or backward, wrapping at the ends (§8.3)
        void focus_relative(int direction, Event& event);

        // move the focus to the first or last visible enabled row, which Home and End name (§8.3)
        void focus_edge(bool first, Event& event);

        // move the focus to the next row whose label starts with the typed prefix (§8.3)
        void focus_typed(char typed, Event& event);

        // notify the owner before a row acts, which closes the surface without freeing the row (§18.3)
        void notify_activating();

        // settle the check or radio state a marked row carries before its action runs (§8.4)
        void prepare_activation(MenuItem& item);

        // open the child menu of a row, placing it beside the row and taking the focus when asked (§18.2)
        void open_submenu(MenuItem& row, bool focus_first);

        // close a row's child menu, restoring the row focus when asked (§18.2)
        void close_submenu(MenuItem& row, bool return_focus);

        // schedule or perform the submenu open a hovered row asks for (§8.3, §18.2)
        void hover_item(MenuItem& item);

        // cancel a pending submenu open when the pointer leaves its row (§18.2)
        void unhover_item(MenuItem& item);

        // hand out the deepest visible submenu, which owns the forwarded key (§18.2)
        [[nodiscard]] Menu* active_menu();

        // hand out the top of the cascade, which owns the popup surface policy (§18.2)
        [[nodiscard]] Menu* root_menu();

        // report whether any direct submenu is open, which the dismissal policy reads (§18.2)
        [[nodiscard]] bool has_open_submenu() const;

        // close every direct and nested submenu, which a popup dismissal or a hide asks for (§18.2)
        void close_all_submenus();

        // clear the focus of every row in the cascade, which closing and hiding share (§8.3)
        void clear_cascade_focus();

        // hand out the arranged bounds, or the measured box before the first arrange (§8.2)
        [[nodiscard]] Rect layout_bounds() const;

        // hand out the viewport the rows are clipped to, which the padding and scroll bands leave (§8.2)
        [[nodiscard]] Rect content_viewport() const;

        // report whether a point lands on a row the viewport actually shows (§8.3)
        [[nodiscard]] bool content_contains(Point logical_point) const;

        // report whether an open child card covers a point, which keeps the parent row from claiming it (§18.2)
        [[nodiscard]] bool submenu_covers(Point logical_point) const;

        // hand out the clip the rows paint under, which leaves room for the focus ring outside a row (§8.3)
        [[nodiscard]] Rect row_clip() const;

        // hand out the height the visible rows stack to, which the scroll range reads (§8.2)
        [[nodiscard]] float content_height() const;

        // hand out the edge band a scroll chevron occupies, which the rows avoid (§6.1)
        [[nodiscard]] float scroll_band() const;

        // hand out the top or bottom scroll chevron band, which a press scrolls (§6.1)
        [[nodiscard]] Rect scroll_band_rect(bool top) const;

        // place one open submenu beside its row and clamp it into the popup root (§18.2)
        void place_submenu(Menu& submenu);

        // move the offset so the row is fully visible inside the viewport (§8.3)
        void ensure_visible(const MenuItem& item);

        // cancel the pending hover timer, because the pointer moved or the menu left (§18.2)
        void cancel_hover_timer();

        // draw the top and bottom scroll chevrons, which the scrollable content shows (§6.1)
        void paint_scroll_arrows(RenderContext& context) const;

        // the text engine a newly adopted row measures through (§9.1)
        TextEngine* m_text_engine = nullptr;

        // the inset between the menu edge and its rows, which the theme replaces while none is authored (§8.2)
        float m_padding = 4.0f;

        // whether the author wrote the inset, because an explicit value wins over the theme (§8.2)
        bool m_padding_set = false;

        // the gap between two rows, which the theme replaces while none is authored (§8.2)
        float m_spacing = 2.0f;

        // whether the author wrote the gap, because an explicit value wins over the theme (§8.2)
        bool m_spacing_set = false;

        // the menu surface, which the theme replaces by state when one is installed (§6.1)
        Color m_background{0.13f, 0.15f, 0.19f, 1.0f};

        // whether the author wrote the face, because an explicit value wins over the theme role (§8.4)
        bool m_background_set = false;

        // the radius the menu face draws, where a negative value draws the hard edge (§6.2)
        float m_radius = -1.0f;

        // whether the author wrote the radius, because an explicit value wins over the theme role (§6.2)
        bool m_radius_set = false;

        // the cast the menu throws, which the theme replaces while no author wrote one (§6.2)
        Shadow m_shadow{};

        // whether the author wrote the cast, because an explicit value wins over the theme role (§6.2)
        bool m_shadow_set = false;

        // the ceiling the menu applies, which the theme replaces while none is authored (§8.2)
        float m_maximum_height = 0.0f;

        // whether the author wrote the ceiling, because an explicit value wins over the theme (§8.2)
        bool m_maximum_height_set = false;

        // the work that runs before a row acts, which a popup owner closes its surface in (§18.3)
        std::function<void()> m_on_activating;

        // whether the menu fills a larger popup surface while its card keeps its natural extent (§18.2)
        bool m_popup_surface = false;

        // the card the menu paints inside a popup surface, which the rows and the cast resolve (§6.2, §8.2)
        Rect m_card_bounds{};

        // the work an outside press in the popup surface runs, which dismisses the surface (§5.1)
        std::function<void()> m_on_dismiss;

        // hand out the cast the card paints, which a submenu keeps even when the window server shadows the popup (§6.2)
        [[nodiscard]] Shadow painted_shadow() const;

        // the prefix a run of character keys has accumulated, which the next character extends (§8.3)
        std::string m_type_ahead;

        // the offset the rows present, which a wheel, a key or a focus move writes (§8.2)
        float m_offset = 0.0f;

        // the delay a hovered submenu row waits before it opens (§18.2)
        std::chrono::milliseconds m_hover_delay{180};

        // the row whose submenu the pointer is waiting on, which the timer opens (§18.2)
        MenuItem* m_hover_candidate = nullptr;

        // the engine the pending hover timer was scheduled on, which a cancel must reach (§7.3)
        AnimationEngine* m_hover_engine = nullptr;

        // the pending hover timer, where zero names no timer (§7.3, §18.2)
        AnimationHandle m_hover_timer = 0;

        // the parent row a submenu hangs from, which Left and Escape return to (§18.2)
        MenuItem* m_parent_row = nullptr;

        // whether a forwarded escape only closed a submenu, which keeps the popup open (§5.1, §18.2)
        bool m_escape_consumed = false;

        // whether a forwarded activation only opened a submenu, which keeps the popup open (§5.1, §18.2)
        bool m_key_kept_open = false;

        // the row calls the hook and submenu routines, because the menu owns the cascade (§18.2)
        friend class MenuItem;
    };
} // namespace albor
