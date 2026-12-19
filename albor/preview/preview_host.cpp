#include "albor/preview/preview_host.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "albor/compiler/ast.h"
#include "albor/compiler/codegen/codegen.h"
#include "albor/compiler/import_expander.h"
#include "albor/compiler/static_expression.h"
#include "albor/compiler/type_checker.h"
#include "albor/compiler/ui_loader.h"
#include "albor/compiler/value_type.h"
#include "albor/core/file_bytes.h"
#include "albor/i18n/catalog.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/grid_layout.h"
#include "albor/layout/padding_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/layout/sized_box_layout.h"
#include "albor/layout/stack_layout.h"
#include "albor/resources/embedded_image.h"
#include "albor/resources/utf8_path.h"
#include "albor/text/text_engine.h"
#include "albor/widgets/button.h"
#include "albor/widgets/canvas.h"
#include "albor/widgets/checkbox.h"
#include "albor/widgets/combo_box.h"
#include "albor/widgets/image.h"
#include "albor/widgets/label.h"
#include "albor/widgets/list_box.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/widgets/numeric_stepper.h"
#include "albor/widgets/panel.h"
#include "albor/widgets/progress_bar.h"
#include "albor/widgets/radio_button.h"
#include "albor/widgets/radio_group.h"
#include "albor/widgets/scroll_view.h"
#include "albor/widgets/slider.h"
#include "albor/widgets/tab_page.h"
#include "albor/widgets/tab_title.h"
#include "albor/widgets/tab_view.h"
#include "albor/widgets/text_field.h"

namespace albor::preview
{
    namespace
    {
        // the number a written literal spells, which is the same reading codegen performs (§11.3, AD-27)
        double number_of(const compiler::LiteralExpression& literal, float surface_scale) {
            // a length carries a unit tail, which the checker validated and codegen strips (§11.3, AD-27)
            std::string_view text = literal.text;
            // a physical unit divides by the surface ratio, which turns device pixels into logical ones (§11.3, AD-27)
            const bool physical = text.size() >= 3 && text.substr(text.size() - 3) == "phx";
            // either unit is trimmed, because only the number reaches the runtime (§11.3, AD-27)
            if (physical || (text.size() >= 2 && text.substr(text.size() - 2) == "px"))
                text.remove_suffix(physical ? 3 : 2);
            // the remainder is the number, which is what a length resolves to (§11.3, AD-27)
            const double number = std::strtod(std::string(text).c_str(), nullptr);
            // a logical length is already logical, while a physical one divides by the ratio (§11.3, AD-27)
            return physical ? number / (surface_scale > 0.0f ? surface_scale : 1.0f) : number;
        }

        // the number an expression spells, including a written negation or grouping, which a preview can resolve (§12.2)
        bool number_of_expression(const compiler::Expression& expression, double& result, float surface_scale) {
            // a literal is the common case, because a preview shows the author's static values (§12.2)
            if (const auto* literal = dynamic_cast<const compiler::LiteralExpression*>(&expression); literal != nullptr) {
                // the literal text is the number, with any length suffix removed by the shared reader (§12.2)
                result = number_of(*literal, surface_scale);
                return true;
            }
            // a negation flips the operand, because the parser keeps the sign outside the literal (§11.1)
            if (const auto* unary = dynamic_cast<const compiler::UnaryExpression*>(&expression); unary != nullptr && unary->op == compiler::UnaryOperator::Negate)
                return number_of_expression(*unary->value, result, surface_scale) ? (result = -result, true) : false;
            // a grouping is transparent to the number, because the parentheses change no value (§11.1)
            if (const auto* grouping = dynamic_cast<const compiler::GroupingExpression*>(&expression); grouping != nullptr)
                return number_of_expression(*grouping->inner, result, surface_scale);
            // an arithmetic application resolves when both operands are static (§12.2)
            if (const auto* binary = dynamic_cast<const compiler::BinaryExpression*>(&expression); binary != nullptr) {
                // both operands must resolve, because a binding has no preview value (§12.2)
                double left = 0.0;
                double right = 0.0;
                if (!number_of_expression(*binary->left, left, surface_scale) || !number_of_expression(*binary->right, right, surface_scale))
                    return false;
                // the operator decides the result, which mirrors the compiled arithmetic (§11.1)
                switch (binary->op) {
                case compiler::BinaryOperator::Add:
                    result = left + right;
                    return true;
                case compiler::BinaryOperator::Subtract:
                    result = left - right;
                    return true;
                case compiler::BinaryOperator::Multiply:
                    result = left * right;
                    return true;
                case compiler::BinaryOperator::Divide:
                    // a zero divisor has no value, which the preview leaves for the diagnostics (§12.2)
                    if (right == 0.0)
                        return false;
                    result = left / right;
                    return true;
                case compiler::BinaryOperator::Modulo:
                    // a zero divisor has no remainder, which the preview leaves for the diagnostics (§12.2)
                    if (right == 0.0)
                        return false;
                    result = std::fmod(left, right);
                    return true;
                default:
                    // a comparison produces a bool, which is not a numeric preview value (§12.2)
                    return false;
                }
            }
            // anything else is a binding, which the preview does not evaluate (§12.2)
            return false;
        }

        // the static text an expression spells, which a preview can resolve without a binding (§12.2)
        bool static_text(const compiler::Expression& expression, std::string& result) {
            // a plain literal is the common case in a preview, because no binding drives it here (§12.2)
            if (const auto* literal = dynamic_cast<const compiler::LiteralExpression*>(&expression); literal != nullptr) {
                // the spelling is the text, because a string literal is written as it reads (§12.2)
                result = literal->text;
                return true;
            }
            // a translation resolves through the catalogue, because that is what the macro means (§9.2, §12.2)
            if (const auto* translation = dynamic_cast<const compiler::TranslationExpression*>(&expression); translation != nullptr) {
                // the catalogue decides, which is the same lookup the compiled path performs (§9.2)
                result = i18n::translate(translation->text);
                return true;
            }
            // a grouping is transparent to the text, because the parentheses change no value (§11.1)
            if (const auto* grouping = dynamic_cast<const compiler::GroupingExpression*>(&expression); grouping != nullptr)
                return static_text(*grouping->inner, result);
            // a concatenation joins two static runs, which is the form an imported value takes (§11.1)
            if (const auto* binary = dynamic_cast<const compiler::BinaryExpression*>(&expression); binary != nullptr && binary->op == compiler::BinaryOperator::Add) {
                // both halves must resolve, because an empty half is not the author's text (§12.2)
                std::string left;
                std::string right;
                if (!static_text(*binary->left, left) || !static_text(*binary->right, right))
                    return false;
                // the joined run is the text the label shows (§12.2)
                result = std::move(left) + right;
                return true;
            }
            // a binding has no static text, which a preview shows empty rather than guessing (§12.2)
            return false;
        }

        // the text a written value carries, which is what a label shows (§12.2, §9.1)
        std::string text_of(const compiler::Expression& expression) {
            // the resolved run is returned, because a preview shows the author's static text (§12.2)
            std::string text;
            // a value with no static form shows empty, which the diagnostics already cover (§12.2)
            return static_text(expression, text) ? text : std::string{};
        }

        // find the assignment a checked element wrote, which is null when the property kept its default (§12.2)
        const compiler::CheckedAssignment* assignment_named(const compiler::CheckedNode& node, std::string_view name) {
            // the assignments are read in written order, which is the order the builder applies (§8.3)
            for (const compiler::CheckedAssignment& assignment : node.assignments) {
                // the name decides, because one element carries one value per property (§8.3)
                if (assignment.name == name)
                    return &assignment;
            }
            // a property the author did not write keeps the widget default (§12.2)
            return nullptr;
        }

        // the truth a written expression spells, which a preview can resolve without a binding (§12.2)
        bool bool_of_expression(const compiler::Expression& expression, bool& result) {
            // a truth literal is the common case, because a preview shows the author's static values (§12.2)
            if (const auto* literal = dynamic_cast<const compiler::LiteralExpression*>(&expression); literal != nullptr && literal->kind == compiler::LiteralExpression::Kind::Boolean) {
                // the spelling decides, because the language writes true and false (§11.1)
                result = literal->text == "true";
                return true;
            }
            // a grouping is transparent to the value, because the parentheses change nothing (§11.1)
            if (const auto* grouping = dynamic_cast<const compiler::GroupingExpression*>(&expression); grouping != nullptr)
                return bool_of_expression(*grouping->inner, result);
            // a binding has no preview value, which the caller keeps its default for (§12.2)
            return false;
        }

        // build the static menu a preview shows from a declaration, which carries structure and labels only (§8.3)
        std::function<void(Menu&)> context_menu_builder(TextField* field, std::shared_ptr<const compiler::CheckedNode> declaration, float surface_scale) {
            // the builder captures the field and the immutable declaration, because it runs after the build (§8.3)
            return [field, declaration = std::move(declaration), surface_scale](Menu& menu) {
                // a hidden declaration opens nothing, which the compiled builder also decides at open time (§8.3)
                bool visible = true;
                if (const compiler::CheckedAssignment* assignment = assignment_named(*declaration, "visible"); assignment != nullptr)
                    static_cast<void>(bool_of_expression(*assignment->value, visible));
                if (!visible)
                    return;
                // the author identity reaches the popup, which keeps the declaration addressable (§8.3)
                if (!declaration->explicit_id.empty())
                    menu.set_explicit_id(declaration->explicit_id);
                // the numeric card properties apply through the menu surface, because a preview shows them (§8.3)
                for (const compiler::CheckedAssignment& assignment : declaration->assignments) {
                    // the switch and visibility are not card setters, because they change the builder (§8.3)
                    if (assignment.name == "standard_items" || assignment.name == "visible")
                        continue;
                    // a non numeric card property has no preview value, which the default keeps (§12.2)
                    double number = 0.0;
                    if (!number_of_expression(*assignment.value, number, surface_scale))
                        continue;
                    // the padding, the gap, the radius, the hairline and the ceiling are the numbers a card carries (§8.2)
                    if (assignment.name == "padding")
                        menu.set_padding(static_cast<float>(number));
                    else if (assignment.name == "spacing")
                        menu.set_spacing(static_cast<float>(number));
                    else if (assignment.name == "corner_radius")
                        menu.set_corner_radius(static_cast<float>(number));
                    else if (assignment.name == "border_width")
                        menu.set_border_width(static_cast<float>(number));
                    else if (assignment.name == "maximum_height")
                        menu.set_maximum_height(static_cast<float>(number));
                }
                // the standard group is the default, because a plain field still edits text (§8.3)
                bool standard = true;
                if (const compiler::CheckedAssignment* assignment = assignment_named(*declaration, "standard_items"); assignment != nullptr)
                    static_cast<void>(bool_of_expression(*assignment->value, standard));
                if (standard)
                    field->append_standard_context_menu(menu);
                // the custom rows decide the generated rule, because a hidden set needs none (§8.3)
                bool custom_rows = false;
                // a leading authored separator already separates the groups, so the generated one is skipped (§8.3)
                bool leading_separator = false;
                // any visible item keeps the rule, because the custom group is present at open time (§8.3)
                bool any_visible = false;
                // the children are inspected once, because both decisions read the same list (§8.3)
                for (std::size_t index = 0; index < declaration->children.size(); index++) {
                    // the first child decides whether the author wrote the leading rule (§8.3)
                    if (index == 0)
                        leading_separator = declaration->children[index]->element_type == "MenuSeparator";
                    // only an item is custom content, because a separator carries no action (§8.3)
                    if (declaration->children[index]->element_type != "MenuItem")
                        continue;
                    // the custom group exists when at least one item was written (§8.3)
                    custom_rows = true;
                    // an item without a visibility binding is always shown (§8.3)
                    bool item_visible = true;
                    if (const compiler::CheckedAssignment* assignment = assignment_named(*declaration->children[index], "visible"); assignment != nullptr)
                        static_cast<void>(bool_of_expression(*assignment->value, item_visible));
                    // any visible item keeps the generated rule (§8.3)
                    any_visible = any_visible || item_visible;
                }
                // the rule is generated only when the standard group and a custom item are present (§8.3)
                if (standard && custom_rows && !leading_separator && any_visible)
                    menu.add_separator();
                // each row is built in written order, because a menu is an ordered list (§8.3)
                for (const std::shared_ptr<compiler::CheckedNode>& row : declaration->children) {
                    // an item carries its label, accelerator and state, because a preview shows the structure (§8.3)
                    if (row->element_type == "MenuItem") {
                        // the label falls back to the source text when the author wrote one (§9.2)
                        const compiler::CheckedAssignment* text = assignment_named(*row, "text");
                        // the row is built from the label and the authored identity (§8.3)
                        MenuItem& item = menu.add_item(text != nullptr ? text_of(*text->value) : std::string{}, row->explicit_id);
                        // each state the row can show is applied, because a preview presents the item model (§8.3)
                        for (const compiler::CheckedAssignment& assignment : row->assignments) {
                            // a state value is a number or a truth, which the preview can resolve statically (§12.2)
                            bool truth = true;
                            // a disabled row refuses activation, which the preview also shows (§8.3)
                            if (assignment.name == "disabled") {
                                if (bool_of_expression(*assignment.value, truth))
                                    item.set_disabled(truth);
                            }
                            // a hidden row leaves the preview menu, which is the common visibility (§8.3)
                            else if (assignment.name == "visible") {
                                if (bool_of_expression(*assignment.value, truth))
                                    item.set_visible(truth);
                            }
                            // a checked row presents its mark, which the item model carries (§8.3)
                            else if (assignment.name == "checked") {
                                if (bool_of_expression(*assignment.value, truth))
                                    item.set_checked(truth);
                            }
                            // a checkable row reserves the mark column (§8.3)
                            else if (assignment.name == "checkable") {
                                if (bool_of_expression(*assignment.value, truth))
                                    item.set_checkable(truth);
                            }
                            // a default row runs on Return while no row is focused (§8.3)
                            else if (assignment.name == "default") {
                                if (bool_of_expression(*assignment.value, truth))
                                    item.set_default(truth);
                            }
                            // a shortcut is the accelerator spelling the row draws (§8.3)
                            else if (assignment.name == "shortcut")
                                item.set_shortcut_text(text_of(*assignment.value));
                            // a radio group joins the row to a single selection group (§8.3)
                            else if (assignment.name == "radio_group")
                                item.set_radio_group(text_of(*assignment.value));
                        }
                    }
                    // a separator carries its common visibility, which the preview also honours (§8.3)
                    else if (row->element_type == "MenuSeparator") {
                        // the rule is built between the rows it groups (§8.3)
                        MenuSeparator& separator = menu.add_separator();
                        // a hidden rule leaves the preview menu (§8.3)
                        if (const compiler::CheckedAssignment* assignment = assignment_named(*row, "visible"); assignment != nullptr) {
                            // a truth value controls the rule, because a binding has no preview value (§12.2)
                            bool truth = true;
                            if (bool_of_expression(*assignment->value, truth))
                                separator.set_visible(truth);
                        }
                    }
                }
            };
        }

        // the static strings an array carries, which is what a combo box lists (§12.2)
        std::vector<std::string> strings_of(const compiler::Expression& expression) {
            // a value that is not an array has no list, so the caller keeps the empty result (§12.2)
            const auto* array = dynamic_cast<const compiler::ArrayExpression*>(&expression);
            // the result accumulates in declaration order (§8)
            std::vector<std::string> values;
            // a value outside an array is no list at all (§12.2)
            if (array == nullptr)
                return values;
            for (const compiler::ExpressionPtr& element : array->elements) {
                // a translated option carries its source text, which is the default a preview shows (§9.2)
                if (const auto* translation = dynamic_cast<const compiler::TranslationExpression*>(element.get())) {
                    // the source text is the option the preview can show without a catalog (§9.2)
                    values.push_back(translation->text);
                    // the element is consumed without reading it as a literal (§12.2)
                    continue;
                }
                // a non string element is not an option the preview can show, so it is skipped (§12.2)
                const auto* literal = dynamic_cast<const compiler::LiteralExpression*>(element.get());
                // a literal string is the option text (§8)
                if (literal != nullptr && literal->kind == compiler::LiteralExpression::Kind::String)
                    values.push_back(literal->text);
            }
            // the static options are returned in display order (§8)
            return values;
        }

        // the alignment a written member names, which a preview applies instead of drawing text (§8.2)
        bool align_of(const compiler::Expression& expression, Align& result) {
            // a written member is a field read on the set name, which is how the language spells one (§11.1)
            const auto* access = dynamic_cast<const compiler::FieldAccessExpression*>(&expression);
            // a value outside the set carries no alignment, which the diagnostics already reported (§12.2)
            if (access == nullptr)
                return false;
            // the set name decides, so a field read on another record is not an alignment (§11.1)
            const auto* set_name = dynamic_cast<const compiler::PropertyExpression*>(access->object.get());
            // a value on another set is skipped rather than guessed, which keeps the preview usable (§12.2)
            if (set_name == nullptr || set_name->name != "Align")
                return false;
            // the member decides, because the language spells the names in lower case (§11.1)
            if (access->field == "start")
                result = Align::Start;
            else if (access->field == "center")
                result = Align::Center;
            else if (access->field == "end")
                result = Align::End;
            else if (access->field == "stretch")
                result = Align::Stretch;
            // a member outside the set is refused, which the checker already reported (§11.1)
            else
                return false;
            // the member landed on the result, which the caller applies to the field (§8.2)
            return true;
        }

        // turn a written decoration list into the ranges the field paints (§9.1, §12.2)
        std::vector<TextDecoration> decorations_of(const compiler::Expression& expression) {
            // a value outside an array carries no ranges, so the caller keeps the empty result (§9.1)
            const auto* array = dynamic_cast<const compiler::ArrayExpression*>(&expression);
            // the result accumulates in declaration order, which is the paint order (§9.1)
            std::vector<TextDecoration> values;
            // a value outside an array is no list at all (§9.1)
            if (array == nullptr)
                return values;
            // every element is a record construction, because a decoration has named fields (§9.1)
            for (const compiler::ExpressionPtr& element : array->elements) {
                // a non decoration element is skipped, which leaves the preview usable (§12.2)
                const auto* record = dynamic_cast<const compiler::RecordConstructionExpression*>(element.get());
                // a record of another type is not a decoration (§9.1)
                if (record == nullptr || record->type_name != "TextDecoration")
                    continue;
                // the range starts at zero until the author names a field (§9.1)
                TextDecoration decoration;
                // the fields are read by name, because omission keeps the widget default (§9.1)
                for (const compiler::ConstructionField& field : record->fields) {
                    // the field value is static, because a preview evaluates no binding (§12.2)
                    const auto* literal = dynamic_cast<const compiler::LiteralExpression*>(field.value.get());
                    // a computed field is left at its default rather than guessed (§12.2)
                    if (literal == nullptr)
                        continue;
                    // the two offsets are written as integers (§9.1)
                    if (field.name == "start" || field.name == "end") {
                        // a written integer is parsed without a locale, because it is a byte index (§9.1)
                        const int index = std::max(0, std::atoi(literal->text.c_str()));
                        // the offset fills its field (§9.1)
                        if (field.name == "start")
                            decoration.start = static_cast<std::size_t>(index);
                        else
                            decoration.end = static_cast<std::size_t>(index);
                    }
                    // a foreground is a colour literal, which the preview resolves to the same channels (§9.1)
                    else if (field.name == "foreground" || field.name == "background") {
                        // a colour literal is six hexadecimal digits (§11.1)
                        if (literal->kind != compiler::LiteralExpression::Kind::Color || literal->text.size() != 6)
                            continue;
                        // the channels are read in order, because the position is the channel (§11.1)
                        const auto channel = [](std::string_view pair) { return static_cast<float>(std::strtol(std::string(pair).c_str(), nullptr, 16)) / 255.0f; };
                        // the colour is opaque, which is what the literal carries (§11.1)
                        const Color colour = Color::rgb(channel(literal->text.substr(0, 2)), channel(literal->text.substr(2, 2)), channel(literal->text.substr(4, 2)));
                        // the named field receives the colour (§9.1)
                        if (field.name == "foreground")
                            decoration.foreground = colour;
                        else
                            decoration.background = colour;
                    }
                    // an underline is a truth word, which the language writes as one (§9.1)
                    else if (field.name == "underline" && literal->kind == compiler::LiteralExpression::Kind::Boolean) {
                        // the word is the written state (§9.1)
                        decoration.underline = literal->text == "true";
                    }
                }
                // the range joins the list in declaration order (§9.1)
                values.push_back(decoration);
            }
            // the ranges are returned in paint order (§9.1)
            return values;
        }

        // resolve an embedded asset beside the source, which is where a saved ui file keeps its images (§12.2, §6.4)
        std::filesystem::path asset_path(const compiler::ImageExpression& image, const std::filesystem::path& source_path) {
            // the literal path is locale independent, because it arrived as utf-8 bytes (§6.4)
            const std::filesystem::path path = resources::path_from_utf8(image.path);
            // an unsaved source has no directory, so the path is resolved as written (§12.2)
            if (source_path.empty())
                return path;
            // a saved source resolves the asset relative to itself, which is what the build does (§6.4)
            return (source_path.parent_path() / path).lexically_normal();
        }

        // build one node from a checked element, which instantiates the real widget (§12.2)
        std::unique_ptr<UiNode> instantiate(const compiler::CheckedNode& node, BindingEngine& engine, TextEngine* text_engine, const std::filesystem::path& source_path) {
            // the engine carries the surface ratio the preview resolves a physical length against (§6, AD-27)
            const float surface_scale = engine.surface_scale();
            // the widget is built by element name, which is the whole of the factory (§12.2)
            std::unique_ptr<UiNode> built;
            // the containers are layouts, which take no engine (§8)
            if (node.element_type == "Column")
                built = std::make_unique<ColumnLayout>();
            else if (node.element_type == "Row")
                built = std::make_unique<RowLayout>();
            else if (node.element_type == "Padding")
                built = std::make_unique<PaddingLayout>();
            else if (node.element_type == "SizedBox")
                built = std::make_unique<SizedBoxLayout>();
            else if (node.element_type == "Stack")
                built = std::make_unique<StackLayout>();
            else if (node.element_type == "Grid")
                built = std::make_unique<GridLayout>();
            else if (node.element_type == "Panel" || node.element_type == "Card")
                built = std::make_unique<Panel>(&engine);
            // a widget takes the engine, and text taking widgets take the text engine too (§9.1, AD-14)
            else if (node.element_type == "Label")
                built = std::make_unique<Label>(&engine, text_engine);
            else if (node.element_type == "Button")
                built = std::make_unique<Button>(&engine, text_engine);
            else if (node.element_type == "Slider")
                built = std::make_unique<Slider>(&engine);
            else if (node.element_type == "ProgressBar")
                built = std::make_unique<ProgressBar>(&engine);
            else if (node.element_type == "CheckBox")
                built = std::make_unique<CheckBox>(&engine);
            else if (node.element_type == "Canvas")
                built = std::make_unique<Canvas>(&engine);
            else if (node.element_type == "Image")
                built = std::make_unique<Image>(&engine);
            else if (node.element_type == "ScrollView")
                built = std::make_unique<ScrollView>(&engine);
            else if (node.element_type == "ListBox")
                built = std::make_unique<ListBox>(&engine);
            else if (node.element_type == "TextField")
                built = std::make_unique<TextField>(&engine, text_engine);
            else if (node.element_type == "ComboBox")
                built = std::make_unique<ComboBox>(&engine, text_engine);
            else if (node.element_type == "TabView")
                built = std::make_unique<TabView>(&engine);
            else if (node.element_type == "Tab")
                built = std::make_unique<TabPage>(&engine, text_engine);
            else if (node.element_type == "TabTitle")
                built = std::make_unique<TabTitle>(&engine);
            else if (node.element_type == "RadioGroup")
                built = std::make_unique<RadioGroup>(&engine);
            else if (node.element_type == "RadioButton")
                built = std::make_unique<RadioButton>(&engine, text_engine);
            else if (node.element_type == "NumericStepper")
                built = std::make_unique<NumericStepper>(&engine, text_engine);
            else if (node.element_type == "Menu")
                built = std::make_unique<Menu>(&engine, text_engine);
            else if (node.element_type == "MenuItem")
                built = std::make_unique<MenuItem>(&engine, text_engine);
            else if (node.element_type == "MenuSeparator")
                built = std::make_unique<MenuSeparator>(&engine);
            else {
                // an element this build does not know produces nothing, which the diagnostics already reported (§12.2)
                return nullptr;
            }
            // the author identity is applied, because a preview addresses by it the way automation does (§18.1, AD-11)
            if (!node.explicit_id.empty())
                built->set_explicit_id(node.explicit_id);
            // a stepper takes its bounds before its value, because a clamp against defaults would lose it (§8)
            if (auto* stepper = dynamic_cast<NumericStepper*>(built.get()); stepper != nullptr) {
                for (const compiler::CheckedAssignment& assignment : node.assignments) {
                    // only a static bound can be applied here, because a preview evaluates no binding (§12.2)
                    double number = 0.0;
                    if (!number_of_expression(*assignment.value, number, surface_scale) || (assignment.name != "min" && assignment.name != "max" && assignment.name != "step"))
                        continue;
                    // the authored range and step land before the value they contain (§8)
                    if (assignment.name == "min")
                        stepper->set_minimum(static_cast<float>(number));
                    else if (assignment.name == "max")
                        stepper->set_maximum(static_cast<float>(number));
                    else
                        stepper->set_step(static_cast<float>(number));
                }
            }
            // each written assignment is applied, which is what makes the preview show the author's values (§12.2)
            for (const compiler::CheckedAssignment& assignment : node.assignments) {
                // a text field takes its styled ranges before the other text properties apply (§9.1)
                if (auto* field = dynamic_cast<TextField*>(built.get()); field != nullptr && assignment.name == "decorations") {
                    // the static ranges are what the preview paints, because it evaluates no binding (§12.2)
                    field->set_decorations(decorations_of(*assignment.value));
                    // the decoration list is consumed, so the text paths below do not see it (§12.2)
                    continue;
                }
                // a combo box takes its options before the selected index is applied (§8)
                if (auto* combo = dynamic_cast<ComboBox*>(built.get()); combo != nullptr && assignment.name == "items") {
                    // the static string list is what the preview can show, because a binding is not evaluated (§12.2)
                    combo->set_items(strings_of(*assignment.value));
                    // the option list is consumed, so the numeric paths below do not see it (§12.2)
                    continue;
                }
                // a menu card takes the numeric card properties, which a preview can resolve statically (§8.3)
                if (auto* menu = dynamic_cast<Menu*>(built.get()); menu != nullptr) {
                    // a non numeric card property has no preview value, which the default keeps (§12.2)
                    double number = 0.0;
                    if (!number_of_expression(*assignment.value, number, surface_scale))
                        continue;
                    // the inset, the gap, the radius, the hairline and the ceiling are the numbers a card carries (§8.2)
                    if (assignment.name == "padding")
                        menu->set_padding(static_cast<float>(number));
                    else if (assignment.name == "spacing")
                        menu->set_spacing(static_cast<float>(number));
                    else if (assignment.name == "corner_radius")
                        menu->set_corner_radius(static_cast<float>(number));
                    else if (assignment.name == "border_width")
                        menu->set_border_width(static_cast<float>(number));
                    else if (assignment.name == "maximum_height")
                        menu->set_maximum_height(static_cast<float>(number));
                    continue;
                }
                // a menu row takes its label, accelerator and state, which a preview shows without an action (§8.3)
                if (auto* item = dynamic_cast<MenuItem*>(built.get()); item != nullptr) {
                    // a label is the source text, which the preview can show without a catalogue (§9.2)
                    if (assignment.name == "text")
                        item->set_label(text_of(*assignment.value));
                    // an accelerator is the spelling the row draws (§8.3)
                    else if (assignment.name == "shortcut")
                        item->set_shortcut_text(text_of(*assignment.value));
                    // a radio group joins the row to a single selection group (§8.3)
                    else if (assignment.name == "radio_group")
                        item->set_radio_group(text_of(*assignment.value));
                    // each truth property is read once, because the row model is static in a preview (§8.3)
                    else {
                        // a truth value controls the named state, because a binding has no preview value (§12.2)
                        bool truth = true;
                        if (!bool_of_expression(*assignment.value, truth))
                            continue;
                        // a disabled row refuses activation, which the preview also shows (§8.3)
                        if (assignment.name == "disabled")
                            item->set_disabled(truth);
                        // a hidden row leaves the preview menu, which is the common visibility (§8.3)
                        else if (assignment.name == "visible")
                            item->set_visible(truth);
                        // a checked row presents its mark, which the item model carries (§8.3)
                        else if (assignment.name == "checked")
                            item->set_checked(truth);
                        // a checkable row reserves the mark column (§8.3)
                        else if (assignment.name == "checkable")
                            item->set_checkable(truth);
                        // a default row runs on Return while no row is focused (§8.3)
                        else if (assignment.name == "default")
                            item->set_default(truth);
                    }
                    continue;
                }
                // a separator has no property of its own, but its common visibility still reaches it (§8.3)
                if (dynamic_cast<MenuSeparator*>(built.get()) != nullptr) {
                    // a truth value controls the rule, because a binding has no preview value (§12.2)
                    bool truth = true;
                    if (assignment.name == "visible" && bool_of_expression(*assignment.value, truth))
                        built->set_visible(truth);
                    continue;
                }
                // a written number is read once, because every numeric property goes through it (§12.2)
                const auto* numeric = dynamic_cast<const compiler::LiteralExpression*>(assignment.value.get());
                // the spacing a column or row was written with, which is what the layout metrics hold (§8.2)
                if (assignment.name == "spacing" || assignment.name == "gap") {
                    // a non numeric spacing is skipped, because the checker already reported it (§12.2)
                    if (numeric == nullptr)
                        continue;
                    // a column takes its gap, which is the space between children (§8.2)
                    if (auto* column = dynamic_cast<ColumnLayout*>(built.get()))
                        column->set_gap(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a row takes the same gap in the other axis (§8.2)
                    else if (auto* row = dynamic_cast<RowLayout*>(built.get()))
                        row->set_gap(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a grid takes the same gap between its cells (§8.2)
                    else if (auto* grid = dynamic_cast<GridLayout*>(built.get()))
                        grid->set_gap(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a radio group takes its gap between choices (§8.2)
                    else if (auto* group = dynamic_cast<RadioGroup*>(built.get()))
                        group->set_spacing(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a panel takes the gap between its stacked children (§8.2)
                    else if (auto* panel = dynamic_cast<Panel*>(built.get()))
                        panel->set_spacing(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // the shape a grid was written with, which decides how many cells it divides into (§8.2)
                else if (assignment.name == "columns" || assignment.name == "rows") {
                    // a non numeric count is skipped, because the checker already reported it (§12.2)
                    if (numeric == nullptr)
                        continue;
                    // only a grid carries a shape, so every other element ignores the name (§8.2)
                    if (auto* grid = dynamic_cast<GridLayout*>(built.get())) {
                        // the column count and the row count are each written on their own axis (§8.2)
                        if (assignment.name == "columns")
                            grid->set_columns(static_cast<int>(number_of(*numeric, surface_scale)));
                        else
                            grid->set_rows(static_cast<int>(number_of(*numeric, surface_scale)));
                    }
                }
                // the padding a container was written with, which wraps its children (§8.2)
                else if (assignment.name == "padding") {
                    // a non numeric padding is skipped, because the checker already reported it (§12.2)
                    if (numeric == nullptr)
                        continue;
                    // a padding layout takes the inset directly (§8.2)
                    if (auto* padding = dynamic_cast<PaddingLayout*>(built.get()))
                        padding->set_padding(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a column takes its padding as an inset around the children (§8.2)
                    else if (auto* column = dynamic_cast<ColumnLayout*>(built.get()))
                        column->set_padding(static_cast<float>(number_of(*numeric, surface_scale)));
                    // a panel takes the inset between its face and its children (§8.2)
                    else if (auto* panel = dynamic_cast<Panel*>(built.get()))
                        panel->set_padding(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // a written run, which a label shows and a button carries (§9.1, §8)
                else if (assignment.name == "text") {
                    // a label shows the written run (§9.1)
                    if (auto* label = dynamic_cast<Label*>(built.get()))
                        label->set_text(text_of(*assignment.value));
                    // a button carries the written run as its label (§8)
                    else if (auto* button = dynamic_cast<Button*>(built.get()))
                        button->set_label(text_of(*assignment.value));
                }
                // the hover text every element accepts, which the preview shows like any other common property (§8.3)
                else if (assignment.name == "tooltip") {
                    // the built node is a ui node, so the common tooltip lands on it whoever it is (§8.3)
                    built->set_tooltip(text_of(*assignment.value));
                }
                // a button icon and its square, which the preview resolves beside the source (§6.4)
                else if (assignment.name == "icon" && dynamic_cast<Button*>(built.get()) != nullptr) {
                    // only a static embedded asset can be resolved, because the preview evaluates no binding (§12.2)
                    if (const compiler::ImageExpression* embedded = compiler::static_image(*assignment.value); embedded != nullptr)
                        static_cast<Button*>(built.get())->set_icon(resources::ImageRegistry::load_file(asset_path(*embedded, source_path)));
                }
                else if (assignment.name == "icon_size" && numeric != nullptr) {
                    // the button is the widget that carries the icon square (§8.2)
                    if (auto* button = dynamic_cast<Button*>(built.get()))
                        button->set_icon_size(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // the size a run was written at, which a label and a field both carry (§9.1)
                else if (assignment.name == "font_size" && numeric != nullptr) {
                    // the label that shows text takes the size it was written at (§9.1)
                    if (auto* label = dynamic_cast<Label*>(built.get()))
                        label->set_font_size(static_cast<float>(number_of(*numeric, surface_scale)));
                    // the field that edits text takes the same size, because one number names one widget (§9.1)
                    else if (auto* field = dynamic_cast<TextField*>(built.get()))
                        field->set_font_size(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // a progress fraction, which a preview shows as the author wrote it (§8)
                else if (auto* progress = dynamic_cast<ProgressBar*>(built.get()); progress != nullptr && assignment.name == "value" && numeric != nullptr) {
                    // the progress bar is the read only widget that carries the fraction (§8)
                    progress->set_value(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // an unknown-length progress mode, which a preview shows as the author wrote it (§7.3)
                else if (auto* indeterminate = dynamic_cast<ProgressBar*>(built.get()); indeterminate != nullptr && assignment.name == "indeterminate" && numeric != nullptr) {
                    // the bar is the read only widget that carries the mode (§7.3)
                    indeterminate->set_indeterminate(numeric->text == "true");
                }
                // an image source, name or explicit size, which the preview shows as the author wrote it (§6.4, §8)
                else if (auto* image = dynamic_cast<Image*>(built.get()); image != nullptr && (assignment.name == "source" || assignment.name == "description" || assignment.name == "width" || assignment.name == "height")) {
                    // a written asset resolves beside its source file, which is where the build finds it (§6.4)
                    if (assignment.name == "source") {
                        // only an embedded asset can be resolved, because the preview evaluates no binding (§12.2)
                        if (const compiler::ImageExpression* embedded = compiler::static_image(*assignment.value); embedded != nullptr)
                            image->set_source(resources::ImageRegistry::load_file(asset_path(*embedded, source_path)));
                    }
                    // a description reaches the widget, because the preview publishes the same tree (§10.1)
                    else if (assignment.name == "description") {
                        image->set_description(text_of(*assignment.value));
                    }
                    // a written dimension resolves like any number, where zero keeps the natural extent (§8.2)
                    else {
                        double number = 0.0;
                        if (!number_of_expression(*assignment.value, number, surface_scale))
                            continue;
                        if (assignment.name == "width")
                            image->set_width(static_cast<float>(number));
                        else
                            image->set_height(static_cast<float>(number));
                    }
                }
                // a sized box constraint dimension, which sizes or bounds the box (§8.2)
                else if (auto* sized_box = dynamic_cast<SizedBoxLayout*>(built.get()); sized_box != nullptr && (assignment.name == "width" || assignment.name == "height" || assignment.name == "min_width" || assignment.name == "min_height" || assignment.name == "max_width" || assignment.name == "max_height")) {
                    double number = 0.0;
                    if (number_of_expression(*assignment.value, number, surface_scale)) {
                        const float val = static_cast<float>(number);
                        if (assignment.name == "width")
                            sized_box->set_width(val);
                        else if (assignment.name == "height")
                            sized_box->set_height(val);
                        else if (assignment.name == "min_width")
                            sized_box->set_min_width(val);
                        else if (assignment.name == "min_height")
                            sized_box->set_min_height(val);
                        else if (assignment.name == "max_width")
                            sized_box->set_max_width(val);
                        else if (assignment.name == "max_height")
                            sized_box->set_max_height(val);
                    }
                }
                // a numeric value, which a stepper or a radio choice carries (§8)
                else if (auto* value_stepper = dynamic_cast<NumericStepper*>(built.get()); value_stepper != nullptr && assignment.name == "value") {
                    // a static value, including a written negation, reaches the stepper (§8, §12.2)
                    double number = 0.0;
                    if (number_of_expression(*assignment.value, number, surface_scale))
                        value_stepper->set_value(static_cast<float>(number));
                }
                else if (auto* value_radio = dynamic_cast<RadioButton*>(built.get()); value_radio != nullptr && assignment.name == "value") {
                    // a static value, including a written negation, reaches the choice (§8, §12.2)
                    double number = 0.0;
                    if (number_of_expression(*assignment.value, number, surface_scale))
                        value_radio->set_value(static_cast<int>(number));
                }
                // a numeric range, which only a stepper carries (§8)
                else if (auto* range_stepper = dynamic_cast<NumericStepper*>(built.get()); range_stepper != nullptr && numeric != nullptr && (assignment.name == "min" || assignment.name == "max" || assignment.name == "step")) {
                    // the lower bound, the upper bound and the step are each one number (§8)
                    if (assignment.name == "min")
                        range_stepper->set_minimum(static_cast<float>(number_of(*numeric, surface_scale)));
                    else if (assignment.name == "max")
                        range_stepper->set_maximum(static_cast<float>(number_of(*numeric, surface_scale)));
                    else if (assignment.name == "step")
                        range_stepper->set_step(static_cast<float>(number_of(*numeric, surface_scale)));
                }
                // a selected tab or radio choice, which a preview shows as the author wrote it (§8)
                else if (assignment.name == "selected") {
                    // the static number is resolved through grouping and negation, as the checker accepted it (§12.2)
                    double number = 0.0;
                    if (!number_of_expression(*assignment.value, number, surface_scale))
                        continue;
                    // the tab view and the radio group are the two widgets that carry a single selection (§8)
                    if (auto* tabs = dynamic_cast<TabView*>(built.get()))
                        tabs->set_selected(static_cast<int>(number));
                    else if (auto* group = dynamic_cast<RadioGroup*>(built.get()))
                        group->set_selected(static_cast<int>(number));
                    else if (auto* combo = dynamic_cast<ComboBox*>(built.get()))
                        combo->set_selected(static_cast<int>(number));
                }
                // a vertical strip or group, which a preview shows as the author wrote it (§8)
                else if (assignment.name == "vertical" && numeric != nullptr) {
                    // the tab view and the radio group are the two widgets that carry an orientation (§8)
                    if (auto* tabs = dynamic_cast<TabView*>(built.get()))
                        tabs->set_vertical(numeric->text == "true");
                    else if (auto* group = dynamic_cast<RadioGroup*>(built.get()))
                        group->set_vertical(numeric->text == "true");
                }
                // a tab title or a radio label, which the strip or the choice draws (§8)
                else if (assignment.name == "label") {
                    // the page carries the strip title, and the choice carries its row label (§8)
                    if (auto* tab = dynamic_cast<TabPage*>(built.get()))
                        tab->set_label(text_of(*assignment.value));
                    else if (auto* label_radio = dynamic_cast<RadioButton*>(built.get()))
                        label_radio->set_label(text_of(*assignment.value));
                }
                // a disabled state, which a radio choice or a stepper carries (§8)
                else if (assignment.name == "disabled" && numeric != nullptr) {
                    // the choice and the stepper refuse input when the author disables them (§8)
                    if (auto* disabled_radio = dynamic_cast<RadioButton*>(built.get()))
                        disabled_radio->set_disabled(numeric->text == "true");
                    else if (auto* disabled_stepper = dynamic_cast<NumericStepper*>(built.get()))
                        disabled_stepper->set_disabled(numeric->text == "true");
                    else if (auto* disabled_combo = dynamic_cast<ComboBox*>(built.get()))
                        disabled_combo->set_disabled(numeric->text == "true");
                }
                // a checked state, which a preview shows as the author wrote it (§8)
                else if (assignment.name == "checked" && numeric != nullptr) {
                    // the checkbox is the only widget that carries the state (§8)
                    if (auto* box = dynamic_cast<CheckBox*>(built.get()))
                        box->set_checked(numeric->text == "true");
                }
                // a written value or hint, which a field shows as the author wrote it (§8)
                else if (assignment.name == "value" || assignment.name == "placeholder") {
                    // the field is the only widget that edits a string (§8)
                    if (auto* field = dynamic_cast<TextField*>(built.get())) {
                        // the value is what the field edits, and the hint is what an empty one shows (§8)
                        if (assignment.name == "value")
                            field->set_value(text_of(*assignment.value));
                        else
                            field->set_placeholder(text_of(*assignment.value));
                    }
                    // a combo box carries the hint and the selected value in the same declarative form (§8)
                    else if (auto* combo = dynamic_cast<ComboBox*>(built.get()); combo != nullptr && assignment.name == "placeholder") {
                        // the hint is what an empty combo box shows (§8)
                        combo->set_placeholder(text_of(*assignment.value));
                    }
                    else if (auto* labelled = dynamic_cast<ComboBox*>(built.get()); labelled != nullptr && assignment.name == "label") {
                        // the label is the stable accessible name, not the current value (§10.1)
                        labelled->set_label(text_of(*assignment.value));
                    }
                }
                // a read only state, which a preview shows as written (§8)
                else if (assignment.name == "read_only" && numeric != nullptr) {
                    // the field is the only widget that carries it, and one assignment touches one state (§8)
                    if (auto* field = dynamic_cast<TextField*>(built.get()))
                        field->set_read_only(numeric->text == "true");
                }
                // a multi line state, which a preview shows as written beside the read only one (§8)
                else if (assignment.name == "multiline" && numeric != nullptr) {
                    // the field is the only widget that carries it, and writing it leaves read only alone (§8)
                    if (auto* field = dynamic_cast<TextField*>(built.get()))
                        field->set_multiline(numeric->text == "true");
                }
                // a line-number option, which a preview applies independently of the multi line mode (§8.2)
                else if (assignment.name == "line_numbers" && numeric != nullptr) {
                    // the field is the only widget that paints the logical number column (§8.2)
                    if (auto* field = dynamic_cast<TextField*>(built.get()))
                        field->set_line_numbers(numeric->text == "true");
                }
                // a label alignment, which a preview applies as the author wrote it (§8.2)
                else if (assignment.name == "text_align") {
                    // the button is the control that places its label inside a plate (§8.2)
                    if (auto* button = dynamic_cast<Button*>(built.get())) {
                        // the member is read once, because the setter takes the enumerator (§8.2)
                        Align align = Align::Inherit;
                        // a value outside the set is skipped, which the diagnostics already reported (§12.2)
                        if (align_of(*assignment.value, align))
                            button->set_text_align(align);
                    }
                }
                // a content alignment, which a preview applies as the author wrote it (§8.2)
                else if (assignment.name == "content_align") {
                    // the field is the only widget that places its run inside a plate (§8.2)
                    if (auto* field = dynamic_cast<TextField*>(built.get())) {
                        // the member is read once, because the setter takes the enumerator (§8.2)
                        Align align = Align::Inherit;
                        // a value outside the set is skipped, which the diagnostics already reported (§12.2)
                        if (align_of(*assignment.value, align))
                            field->set_content_align(align);
                    }
                }
            }
            // a field owns the declaration, which is installed rather than added to the layout (§8.3)
            if (auto* field = dynamic_cast<TextField*>(built.get()); field != nullptr && node.context_menu != nullptr)
                field->set_context_menu_builder(context_menu_builder(field, node.context_menu, surface_scale));
            // each child is built and adopted, which is the preorder a compiled build uses (§11.3)
            for (const std::shared_ptr<compiler::CheckedNode>& child : node.children) {
                // a missing child carries nothing, which the expander may leave when a component has no root (§12.1)
                if (child == nullptr)
                    continue;
                // the child is built by the same rule, which is the whole of the recursion (§12.2)
                std::unique_ptr<UiNode> built_child = instantiate(*child, engine, text_engine, source_path);
                // a child that could not be built is skipped, which the diagnostics already reported (§12.2)
                if (built_child == nullptr)
                    continue;
                // a radio group reapplies its selection when a choice is added, because a preview does no layout (§8)
                if (auto* group = dynamic_cast<RadioGroup*>(built.get())) {
                    group->add_child(std::move(built_child));
                    continue;
                }
                // the child is adopted, which takes ownership (§8.1)
                built->add_child(std::move(built_child));
            }
            // the node is returned whole (§12.2)
            return built;
        }
    } // namespace

    PreviewResult build(const std::string& source, BindingEngine& engine, const std::filesystem::path& source_path) {
        // a caller that names no text engine builds a static tree, which is the original preview path (§12.2)
        return build(source, engine, nullptr, source_path);
    }

    PreviewResult build(const std::string& source, BindingEngine& engine, TextEngine* text_engine, const std::filesystem::path& source_path) {
        // the result is reported even when nothing could be built, because the window shows the count (§12.2)
        PreviewResult result;
        // the diagnostics accumulate, because a preview window shows them rather than swallowing them (§12.2)
        compiler::DiagnosticList diagnostics;
        // the root is named even for an unsaved buffer, because an import needs a directory (§11.1)
        const std::filesystem::path root_path = source_path.empty() ? std::filesystem::path("preview.ui") : source_path;
        // the keys are normalized once, because the loader normalizes the paths it reads (§11.1)
        const std::filesystem::path normalized_root = root_path.lexically_normal();
        // the catalog is mutable, because every imported file registers the records it declares (§11.1)
        compiler::ElementCatalog catalog = compiler::ElementCatalog::with_builtins();
        // the reader returns the editor buffer for the root and reads an import from beside it (§12.2)
        compiler::UiImportLoader loader(catalog, diagnostics, [&source, &normalized_root](const std::filesystem::path& path) -> std::optional<std::string> {
            // the root buffer is what the editor shows, which may not be saved yet (§12.2)
            if (path.lexically_normal() == normalized_root)
                return source;
            // an imported file is read from disk, because it is a saved source beside the importing file (§11.1)
            const std::optional<std::vector<std::uint8_t>> bytes = core::read_regular_file(path);
            // a missing file is reported by the loader against the import that named it (§11.1)
            if (!bytes)
                return std::nullopt;
            // the bytes are the source the parser takes (§11.1)
            return std::string(bytes->begin(), bytes->end());
        });
        // the loader checks the root and every import, and an unsaved buffer has no stem to compare (§12.2)
        const std::optional<compiler::CheckedFile> checked = loader.check(root_path, source_path.empty() ? compiler::RootNameCheck::Skipped : compiler::RootNameCheck::Required);
        // a file with errors builds nothing, because half a component would mislead a designer (§12.2)
        if (!checked.has_value()) {
            // the count is what the preview window shows when the source could not be read (§12.2)
            result.diagnostics = diagnostics.count();
            // nothing is built, because the source did not check (§12.2)
            return result;
        }
        // the generator runs too, because a diagnostic may come only from codegen (§11.3)
        compiler::CodeGenerator generator(diagnostics);
        // the catalog is what tells the generator a native record is generatable (§11.2, AD-17)
        generator.set_catalog(&catalog);
        // a saved source resolves its assets beside itself, which is what the build does (§12.2, §6.4)
        if (!source_path.empty())
            generator.set_source_path(source_path);
        // a tree with a type error is not generated, because only a clean one reaches the backend (§11.3)
        if (!diagnostics.has_errors()) {
            // the generated output is discarded, because the preview only needs the diagnostics (§11.3)
            (void)generator.generate(*checked);
        }
        // the count is kept, which is what a designer reads (§12.2)
        result.diagnostics = diagnostics.count();
        // a file with errors builds nothing, because half a component would mislead a designer (§12.2)
        if (diagnostics.count() != 0 || checked->components.empty())
            return result;
        // the exported component is built, because it is the one the build compiles (§11.3, §12.2)
        const compiler::CheckedComponent* exported = nullptr;
        // a saved file names its exported component after its stem, so the preview must show that one (§11.1)
        if (!source_path.empty()) {
            // the stem comparison is the loader's naming rule, shared here so the two cannot drift (§11.1)
            const std::string exported_header = compiler::component_header_name(source_path.stem().string());
            for (const compiler::CheckedComponent& candidate : checked->components)
                if (compiler::component_header_name(candidate.name) == exported_header) {
                    exported = &candidate;
                    break;
                }
        }
        // an unsaved buffer has no stem, so its first component is what a preview shows (§12.2)
        if (exported == nullptr)
            exported = &checked->components.front();
        // the chosen component is built, because a preview shows one component at a time (§12.2)
        const compiler::CheckedComponent& component = *exported;
        // a component with no root describes nothing (§12.2)
        if (component.root == nullptr)
            return result;
        // an imported instance is expanded first, because the preview has no generated facade to construct (§12.1)
        const std::shared_ptr<compiler::CheckedNode> expanded = compiler::expand_imported_components(component.root, checked->imported_components, source_path);
        // a root that could not be expanded describes nothing (§12.1)
        if (expanded == nullptr)
            return result;
        // the root is built with the real widgets, which is what makes the preview trustworthy (§12.2)
        result.root = instantiate(*expanded, engine, text_engine, source_path);
        // the result is returned whole (§12.2)
        return result;
    }
} // namespace albor::preview
