#pragma once

#include <functional>
#include <string>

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

        // adopt one command as a row, which is the shared action object the menu presents (§18.1)
        MenuItem& add_item(Command& command, const ShortcutTable* shortcuts = nullptr, Shortcut shortcut = {});

        // adopt a label as a local row, which runs the handler the caller installs (§8.3, §18.2)
        MenuItem& add_item(std::string label, std::string explicit_id = {});

        // adopt a separator, which groups the rows around it (§18.2)
        MenuSeparator& add_separator();

        // install the work that runs before a row acts, which a popup owner closes its surface in (§18.3)
        void set_on_activating(std::function<void()> handler);

        // override: measure the visible rows stacked inside the padding (§8.2)
        void measure(const SizeConstraints& constraints, Size& out_size) override;

        // override: place the visible rows top to bottom at their measured heights (§8.2)
        void arrange(const Rect& bounds) override;

        // override: a menu announces itself as a menu, because it presents its rows (§10.1)
        [[nodiscard]] SemanticNode semantic_node() const override;

        // override: the focus belongs to a row, because a menu is a container (§8.3)
        [[nodiscard]] bool accepts_focus() const override;

        // override: arrow keys move between visible enabled rows, and escape drops the focus (§8.3)
        void dispatch_event(Event& event) override;

        // override: accept the keys an owner window forwards into the popup it keeps active (§8.3)
        bool dispatch_popup_key(Event& event) override;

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

        // override: include the cast, because it paints outside the card (§6.1)
        [[nodiscard]] Rect visual_bounds() const override;

        // override: hand out the hairline the theme gives a floating card (§8.4)
        [[nodiscard]] float border_width() const override;

        // override: hand out the hairline colour the theme gives a floating card (§8.4)
        [[nodiscard]] Color border_color() const override;

        // replace the cast the menu throws, where an empty shadow still wins over the theme (§6.2)
        void set_shadow(Shadow shadow);

        // hand out the cast the menu throws, which the popup sizes its margin from (§6.2)
        [[nodiscard]] Shadow shadow() const;

        // hand out how far the cast paints past the card, which the popup reserves as its margin (§5.2)
        [[nodiscard]] float shadow_reach() const;

        // replace the ceiling a popup owner sizes a scrolling surface by (§8.2)
        void set_maximum_height(float height);

        // hand out the ceiling a popup owner applies, which the theme names while none is authored (§8.2)
        [[nodiscard]] float maximum_height() const;

    private:
        // move the focus one visible enabled row forward or backward, wrapping at the ends (§8.3)
        void focus_relative(int direction, Event& event);

        // move the focus to the first or last visible enabled row, which Home and End name (§8.3)
        void focus_edge(bool first, Event& event);

        // move the focus to the next row whose label starts with the typed prefix (§8.3)
        void focus_typed(char typed, Event& event);

        // notify the owner before a row acts, which closes the surface without freeing the row (§18.3)
        void notify_activating();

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

        // the ceiling a popup owner applies, which the theme replaces while none is authored (§8.2)
        float m_maximum_height = 0.0f;

        // whether the author wrote the ceiling, because an explicit value wins over the theme (§8.2)
        bool m_maximum_height_set = false;

        // the work that runs before a row acts, which a popup owner closes its surface in (§18.3)
        std::function<void()> m_on_activating;

        // the prefix a run of character keys has accumulated, which the next character extends (§8.3)
        std::string m_type_ahead;

        // the row calls the hook, because a menu is the surface that closes before its action (§18.3)
        friend class MenuItem;
    };
} // namespace albor
