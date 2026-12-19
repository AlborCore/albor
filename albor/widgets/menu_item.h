#pragma once

#include <functional>
#include <memory>
#include <string>

#include "albor/commands/command_invocation.h"
#include "albor/commands/command_state.h"
#include "albor/commands/shortcut.h"
#include "albor/render/text_layout.h"
#include "albor/text/font_spec.h"
#include "albor/widgets/widget.h"

namespace albor
{
    // the decoded pixels a menu row draws in its leading column (§6.4)
    class ImageResource;

    // the text half of the framework, which a menu item measures its label through (§9.1)
    class TextEngine;

    // the menu a row belongs to, which owns the submenu the row opens (§18.2)
    class Menu;

    // the mark a menu row draws in its leading column, which is a check or a radio dot (§8.4)
    enum class MenuItemCheckStyle
    {
        // the row carries no mark, because it is a plain action (§8.4)
        None,

        // the row carries a check mark, which names an independent toggle (§8.4)
        Check,

        // the row carries a radio dot, which names one choice of a group (§8.4)
        Radio
    };

    // one row of a menu, which presents a shared command or its own mark, icon, default flag or submenu (§18.1, §18.7)
    class MenuItem final : public Widget
    {
    public:
        // build an item over the engines it reads, with an optional authored label (§8, §18.1)
        explicit MenuItem(BindingEngine* engine, TextEngine* text_engine, std::string label = {}, std::string explicit_id = {});

        // measure the label on one line and the accelerator text, which is the full row a menu puts down (§8.2, §9.1)
        void measure(const SizeConstraints& constraints, Size& out_size) override;

        // assign the bounds of the row, which the owning menu does after measuring (§8.2)
        void arrange(const Rect& bounds) override;

        // record the hover plate, the label and the accelerator text beside it (§6.1)
        void paint_content(RenderContext& context) override;

        // override: an item is a hit only while it is visible and enabled (§8.3)
        [[nodiscard]] bool hit_test(Point logical_point) const override;

        // override: a press invokes the bound command through the menu route (§8.3, §18.3)
        void dispatch_event(Event& event) override;

        // override: the owning menu manages the row ring, so a pointer press never takes row focus (§8.3)
        [[nodiscard]] PointerFocusPolicy pointer_focus_policy() const override;

        // override: a menu item is a focus stop while it is enabled, which is what arrow traversal moves (§8.3)
        [[nodiscard]] bool accepts_focus() const override;

        // override: announce the item as a menu item with the action a click runs (§10.1)
        [[nodiscard]] SemanticNode semantic_node() const override;

        // replace the authored label, which stands in until a bound command publishes one (§18.7)
        void set_label(std::string label);

        // hand out the label the row currently presents (§18.7)
        [[nodiscard]] const std::string& label() const;

        // present the accelerator the table spells, which is the same text a shortcut route uses (§18.5)
        void set_shortcut(const ShortcutTable& table, Shortcut shortcut);

        // present an accelerator spelling supplied directly, which a host that has no table uses (§18.5)
        void set_shortcut_text(std::string text);

        // hand out the accelerator spelling the row draws (§18.5)
        [[nodiscard]] const std::string& shortcut_text() const;

        // replace the work a press performs when no command is bound (§8.3)
        void set_on_invoke(std::function<void()> handler);

        // install the work a local activation runs, which is the declarative `on_activated:` slot (§8.3)
        void set_on_activate(std::function<void()> handler);

        // refuse or accept input, which a bound command overrides with its own enablement (§18.7)
        void set_disabled(bool disabled);

        // override: report whether the row refuses activation (§18.7)
        [[nodiscard]] bool disabled() const override;

        // make the row carry a check mark, which is drawn in the leading column (§8.4)
        void set_checkable(bool checkable);

        // report whether the row carries a check or radio mark (§8.4)
        [[nodiscard]] bool checkable() const;

        // replace the mark the row carries, which is what a check or a radio row means (§8.4)
        void set_check_style(MenuItemCheckStyle style);

        // hand out the mark the row carries (§8.4)
        [[nodiscard]] MenuItemCheckStyle check_style() const;

        // replace the checked state, which a check or radio mark presents (§8.4)
        void set_checked(bool checked);

        // report whether the row carries its marked state (§8.4)
        [[nodiscard]] bool checked() const;

        // join a radio group, which is the single selection a radio mark takes part in (§8.4)
        void set_radio_group(std::string group);

        // hand out the radio group the row belongs to, which is empty for a check or plain row (§8.4)
        [[nodiscard]] const std::string& radio_group() const;

        // replace the icon the leading column draws when the row carries no mark (§6.4)
        void set_icon(std::shared_ptr<const ImageResource> icon);

        // hand out the retained icon, which is empty on a row with no picture (§6.4)
        [[nodiscard]] const std::shared_ptr<const ImageResource>& icon() const;

        // mark the row as the menu's default action, which Return runs while no row is focused (§8.3)
        void set_default(bool is_default);

        // report whether the row is the menu's default action (§8.3)
        [[nodiscard]] bool is_default() const;

        // hand out the submenu the row opens, which is null on a leaf row (§18.2)
        [[nodiscard]] Menu* submenu() const;

        // report whether the row opens a submenu (§18.2)
        [[nodiscard]] bool has_submenu() const;

        // open the row's submenu, which is what Right and a press ask for (§8.3, §18.2)
        void open_submenu();

        // close the row's submenu, which is what Left and Escape ask for (§8.3, §18.2)
        void close_submenu(bool return_focus);

        // report whether the row's submenu is open (§10.1, §18.2)
        [[nodiscard]] bool expanded() const;

        // override: hand out the row plate radius, which the theme owns (§6.2)
        [[nodiscard]] float corner_radius() const override;

        // replace the inset the row leaves beside its label and accelerator (§8.2)
        void set_padding(float padding);

        // hand out the inset the row applies, which the theme names while none is authored (§8.2)
        [[nodiscard]] float padding() const;

        // replace the smallest height the row takes, which is what keeps it grabbable (§8.2)
        void set_minimum_height(float height);

        // hand out the smallest height the row takes, which the theme names while none is authored (§8.2)
        [[nodiscard]] float minimum_height() const;

        // override: hand out the row plate, which is the hover fill over the menu surface (§6.1)
        [[nodiscard]] Color background() const override;

    protected:
        // override: a bound command publishes the label and both applicability states (§18.7)
        void apply_command_state(const CommandState& state) override;

    private:
        // invoke the bound command or the local handler, which is what both input and semantics run (§18.3)
        void activate(InvocationSource source);

        // attach the child the owning menu adopts as a sibling, which is the cascade pair (§18.2)
        void set_submenu(Menu* submenu);

        // hand out the leading column the row needs, which the menu aligns across every row (§8.2)
        [[nodiscard]] float needed_gutter() const;

        // hand out the square the leading mark occupies, which an icon may replace (§8.4)
        [[nodiscard]] float leading_mark_size() const;

        // hand out the trailing column a submenu arrow occupies (§8.2)
        [[nodiscard]] float trailing_arrow_extent() const;

        // hand out the gap between a label and its accelerator, which the theme names (§8.2)
        [[nodiscard]] float accelerator_gap() const;

        // hand out the stroke a check, radio or chevron mark draws with (§8.4)
        [[nodiscard]] float menu_check_stroke() const;

        // draw the check, radio or icon the leading column carries (§8.4)
        void paint_leading_mark(RenderContext& context) const;

        // draw the chevron at the trailing edge, which names the submenu (§18.2)
        void paint_submenu_arrow(RenderContext& context) const;

        // the text engine that measures the label and the accelerator (§9.1)
        TextEngine* m_text_engine = nullptr;

        // the run the label measures to, which decides the row height (§9.1)
        TextLayout m_label_layout;

        // the run the accelerator measures to, which sits at the trailing edge (§9.1)
        TextLayout m_shortcut_layout;

        // the label the row presents, which a bound command replaces (§18.7)
        std::string m_label;

        // the accelerator text the row presents, which is what the shortcut table spelled (§18.5)
        std::string m_shortcut;

        // the work a press performs when no command is bound (§8.3)
        std::function<void()> m_on_invoke;

        // whether the row refuses input while no command owns applicability (§8.3)
        bool m_disabled = false;

        // the mark the leading column draws, which a check or radio row carries (§8.4)
        MenuItemCheckStyle m_check_style = MenuItemCheckStyle::None;

        // the marked state, which the check or radio mark presents (§8.4)
        bool m_checked = false;

        // the radio group the row belongs to, which is empty outside a radio choice (§8.4)
        std::string m_radio_group;

        // the icon the leading column draws when the row carries no mark (§6.4)
        std::shared_ptr<const ImageResource> m_icon;

        // whether the row is the menu default, which Return runs while nothing is focused (§8.3)
        bool m_default = false;

        // the submenu the row opens, which the owning menu owns and outlives the row (§18.2)
        Menu* m_submenu = nullptr;

        // the leading column the menu aligned across every row, where negative asks the row for its own (§8.2)
        float m_gutter_width = -1.0f;

        // the inset the row leaves, which the theme replaces while none is authored (§8.2)
        float m_padding = 12.0f;

        // whether the author wrote the inset, because an explicit value wins over the theme (§8.2)
        bool m_padding_set = false;

        // the smallest height the row takes, which the theme replaces while none is authored (§8.2)
        float m_minimum_height = 22.0f;

        // whether the author wrote the height, because an explicit value wins over the theme (§8.2)
        bool m_minimum_height_set = false;

        // the size the row's two runs are measured at, which follows the theme typography (§8.4, §9.1)
        [[nodiscard]] float label_font_size() const;

        // the face the label measures with, which a default row sets bold (§8.3, §9.1)
        [[nodiscard]] FontSpec label_font_spec() const;

        // the menu aligns its rows by writing the leading column, which is a layout decision of the parent (§8.2)
        friend class Menu;
    };
} // namespace albor
