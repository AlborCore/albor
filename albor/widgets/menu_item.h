#pragma once

#include <functional>
#include <string>

#include "albor/commands/command_invocation.h"
#include "albor/commands/command_state.h"
#include "albor/commands/shortcut.h"
#include "albor/render/text_layout.h"
#include "albor/widgets/widget.h"

namespace albor
{
    // the text half of the framework, which a menu item measures its label through (§9.1)
    class TextEngine;

    // one row of a menu, which presents the command it binds rather than holding state of its own (§18.1, §18.7)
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
    };
} // namespace albor
