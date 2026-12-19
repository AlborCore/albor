#include "albor/compiler/ir_serializer.h"

#include <charconv>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "albor/compiler/import_expander.h"
#include "albor/compiler/static_expression.h"
#include "albor/core/json.h"

namespace albor::compiler
{
    namespace
    {
        // parse one hex channel pair, reporting a pair that is not two hex digits (§11.1)
        std::optional<int> hex_channel(std::string_view pair) {
            // a channel is exactly two digits, because the literal is #RRGGBB (§11.1)
            if (pair.size() != 2)
                return std::nullopt;
            // the value is read in base sixteen, which is how a colour literal spells a channel (§11.1)
            int value = 0;
            // the parse must consume the whole pair, because a partial channel is not a colour (§11.1)
            const std::from_chars_result parsed = std::from_chars(pair.data(), pair.data() + pair.size(), value, 16);
            // a pair that did not parse has no channel (§11.1)
            if (parsed.ec != std::errc{} || parsed.ptr != pair.data() + pair.size())
                return std::nullopt;
            // the channel is the byte the literal wrote (§11.1)
            return value;
        }

        // turn an opaque colour literal into the comma separated channels the dev runtime reads (§12.1)
        std::optional<std::string> color_value(std::string_view literal) {
            // the reader takes three channels and no alpha, so a translucent literal is refused (§12.1)
            if (literal.size() != 6)
                return std::nullopt;
            // each channel is read in order, because the position is the channel (§11.1)
            const std::optional<int> red = hex_channel(literal.substr(0, 2));
            // the green channel follows the red one (§11.1)
            const std::optional<int> green = hex_channel(literal.substr(2, 2));
            // the blue channel closes the triple (§11.1)
            const std::optional<int> blue = hex_channel(literal.substr(4, 2));
            // a literal with a bad channel is not a colour, which the caller drops (§11.1)
            if (!red || !green || !blue)
                return std::nullopt;
            // the channels are written in the unit range the reader expects, which is what a colour carries (§6.3)
            char buffer[64];
            // the three channels are formatted as the comma separated triple the reader parses (§12.1)
            std::snprintf(buffer, sizeof buffer, "%g, %g, %g", static_cast<float>(*red) / 255.0f, static_cast<float>(*green) / 255.0f, static_cast<float>(*blue) / 255.0f);
            // the formatted triple is the value the definition carries (§12.1)
            return std::string(buffer);
        }

        // spell a plain string for the line oriented IR, escaping one that could look like a value marker (§12.1)
        std::optional<std::string> string_value(std::string_view text) {
            // a decoded string cannot carry a newline through a line oriented format, so it is refused (§12.1)
            if (text.find('\n') != std::string::npos)
                return std::nullopt;
            // a string beginning with @ doubles its first character, so it survives the marker checks (§12.1)
            if (!text.empty() && text.front() == '@')
                return "@" + std::string(text);
            // every other string is written as decoded, which is what the reader takes (§12.1)
            return std::string(text);
        }

        // turn one literal into the spelling the dev runtime's setters read, applying a written negation (§12.1)
        std::optional<std::string> literal_value(const LiteralExpression& literal, bool negative) {
            switch (literal.kind) {
            case LiteralExpression::Kind::Integer:
            case LiteralExpression::Kind::Float:
                // a number is read as written, and a written negation prefixes it (§12.1)
                return negative ? "-" + literal.text : literal.text;
            case LiteralExpression::Kind::Boolean:
                // a truth word is read as written, and a negation is not a value the reader takes (§12.1)
                return negative ? std::nullopt : std::optional<std::string>(literal.text);
            case LiteralExpression::Kind::String:
                // a negation has no meaning for text, and the decoded string is escaped for the reader (§12.1)
                return negative ? std::nullopt : string_value(literal.text);
            case LiteralExpression::Kind::Length: {
                // the unit is dropped, because the reader takes the logical number (§12.1, AD-27)
                std::string text = literal.text;
                // a physical length keeps a marker, because the dev runtime resolves it against the surface (§12.1, AD-27)
                if (text.size() >= 3 && text.compare(text.size() - 3, 3, "phx") == 0) {
                    // the physical unit is removed, because the marker carries the unit for the reader (§12.1, AD-27)
                    text.erase(text.size() - 3);
                    // the physical value carries the written negation, because the reader parses a signed number (§12.1)
                    return std::string(devrt::PHYSICAL_VALUE_PREFIX) + (negative ? "-" + text : text);
                }
                // a unit other than the two logical characters has no build time value (§12.1, AD-27)
                if (text.size() < 2 || text.compare(text.size() - 2, 2, "px") != 0)
                    return std::nullopt;
                // the two character unit is removed, which is what the reader parses (§12.1, AD-27)
                text.erase(text.size() - 2);
                // the logical number carries the written negation, because the reader parses a signed number (§12.1)
                return negative ? "-" + text : text;
            }
            case LiteralExpression::Kind::Color:
                // a colour has no negation, so a written one is not a value the reader takes (§12.1)
                return negative ? std::nullopt : color_value(literal.text);
            }
            // a kind the serializer does not know carries no value (§12.1)
            return std::nullopt;
        }

        // turn an array of string literals into the json spelling the dev runtime reads (§12.1)
        std::optional<std::string> string_array_value(const Expression& expression) {
            // only an array carries a list, because a scalar has no elements to serialize (§12.1)
            const auto* array = dynamic_cast<const ArrayExpression*>(&expression);
            // a value outside an array is not a list, which the caller drops (§12.1)
            if (array == nullptr)
                return std::nullopt;
            // the elements become json strings, because the IR carries one line per property (§12.1)
            std::vector<core::Json> values;
            // every element must be a string literal, because a computed option is not a static declaration (§12.1)
            for (const ExpressionPtr& element : array->elements) {
                // a translated option carries its source text, which is the default the runtime shows (§9.2)
                if (const auto* translation = dynamic_cast<const TranslationExpression*>(element.get())) {
                    // the source text is the option the preview and dev runtime can show without a catalog (§9.2)
                    values.emplace_back(translation->text);
                    // the element is consumed without falling through to the literal path (§12.1)
                    continue;
                }
                // the element is read as a literal, because a binding has no static value (§12.1)
                const auto* literal = dynamic_cast<const LiteralExpression*>(element.get());
                // a non string element makes the array unrepresentable rather than partially dropped (§12.1)
                if (literal == nullptr || literal->kind != LiteralExpression::Kind::String)
                    return std::nullopt;
                // the decoded string is the option text, which the runtime setter receives (§12.1)
                values.emplace_back(literal->text);
            }
            // the json array is the one line value a property carries (§12.1)
            return core::Json(std::move(values)).to_string();
        }

        // the literal resolver is declared here because the decoration spelling reuses it (§12.1)
        const LiteralExpression* find_literal(const Expression& expression, bool& negative);

        // turn a declared decoration list into the json objects the dev runtime reads (§9.1, §12.1)
        std::optional<std::string> decoration_array_value(const Expression& expression) {
            // only an array carries the ranges, because a single record is not a list (§9.1)
            const auto* array = dynamic_cast<const ArrayExpression*>(&expression);
            // a value outside an array is not a list, which the caller drops (§12.1)
            if (array == nullptr)
                return std::nullopt;
            // each range becomes a json object, because a decoration has several named fields (§9.1)
            std::vector<core::Json> values;
            for (const ExpressionPtr& element : array->elements) {
                // a decoration is a record construction, because the language has no positional form (§9.1)
                const auto* record = dynamic_cast<const RecordConstructionExpression*>(element.get());
                // a non decoration element makes the list unrepresentable rather than partially dropped (§12.1)
                if (record == nullptr || record->type_name != "TextDecoration")
                    return std::nullopt;
                // the object carries only the fields the author wrote, so the widget defaults stay in force (§9.1)
                core::Json object;
                for (const ConstructionField& field : record->fields) {
                    // the field value must be a literal, because a computed range is not a static declaration (§12.1)
                    bool negative = false;
                    const LiteralExpression* literal = find_literal(*field.value, negative);
                    // a field the reader cannot represent drops the whole list (§12.1)
                    if (literal == nullptr)
                        return std::nullopt;
                    // the literal is spelled the same way the other IR values are (§12.1)
                    std::optional<std::string> value = literal_value(*literal, negative);
                    // a value the reader cannot parse drops the whole list (§12.1)
                    if (!value)
                        return std::nullopt;
                    // the field joins the object under its declared name (§9.1)
                    object.set(field.name, core::Json(std::move(*value)));
                }
                // the object joins the list in declaration order (§9.1)
                values.emplace_back(std::move(object));
            }
            // the json array is the one line value a property carries (§12.1)
            return core::Json(std::move(values)).to_string();
        }

        // find the literal a value is written as, unwrapping a grouping and a numeric negation (§11.1)
        const LiteralExpression* find_literal(const Expression& expression, bool& negative) {
            // a literal is the value itself (§11.1)
            if (const auto* literal = dynamic_cast<const LiteralExpression*>(&expression))
                return literal;
            // a grouping is transparent, because the parentheses do not change the value (§11.1)
            if (const auto* grouping = dynamic_cast<const GroupingExpression*>(&expression))
                return find_literal(*grouping->inner, negative);
            // a numeric negation is a written sign, which the reader parses as part of the number (§11.1)
            if (const auto* unary = dynamic_cast<const UnaryExpression*>(&expression); unary != nullptr && unary->op == UnaryOperator::Negate && unary->value != nullptr) {
                // the operand carries the value, and the sign is applied to it (§11.1)
                negative = true;
                return find_literal(*unary->value, negative);
            }
            // any other expression is a binding or a computation the IR cannot carry (§12.1)
            return nullptr;
        }

        // report whether a set name is one the runtime resolves, which is what a named value crosses the IR as (§12.1)
        bool builtin_value_set(std::string_view name) { return name == "Align" || name == "Scrollbar"; }

        // find the named value member an assignment carries, which is a static value the runtime applies (§11.1)
        std::optional<std::string> named_value_member(const Expression& expression, const ValueType* type) {
            // a member is a field access, because the language reaches a set member through the dot (§11.1)
            const auto* access = dynamic_cast<const FieldAccessExpression*>(&expression);
            // a value that is not a member names nothing the runtime resolves (§11.1)
            if (access == nullptr)
                return std::nullopt;
            // the object has to name a set the language declares, because a record field is a binding (§11.1)
            const auto* object = dynamic_cast<const PropertyExpression*>(access->object.get());
            // a record read and a set the runtime cannot resolve are both refused (§11.1, §12.1)
            if (object == nullptr || !builtin_value_set(object->name))
                return std::nullopt;
            // a checked assignment has to agree with the set its object names, which is what AD-25 asks (§11.1)
            if (type != nullptr && type->kind() != TypeKind::Align && type->kind() != TypeKind::Scrollbar)
                return std::nullopt;
            // the member is the field the author wrote, which is the spelling the runtime reads (§11.1)
            return access->field;
        }

        // hand out the type a checked assignment carries, which is what names its set (§11.1)
        const ValueType* assignment_type(const CheckedAssignment& assignment) { return &assignment.type; }

        // hand out no type for an unchecked assignment, because no type pass resolved it (§12.1)
        const ValueType* assignment_type(const PropertyAssignment&) { return nullptr; }

        // report whether every node of a tree is an element the IR can represent (§12.1)
        bool representable(const TreeNode& node) {
            // a repeat, a condition or a slot has no IR form, so a tree carrying one cannot be serialized (§12.1)
            if (node.kind != TreeNodeKind::Element || node.element_type.empty())
                return false;
            // every child must be representable too, because a partial tree must not be applied (§12.1)
            for (const std::unique_ptr<TreeNode>& child : node.children) {
                // a single unrepresentable child refuses the whole component (§12.1)
                if (!representable(*child))
                    return false;
            }
            // the node and its subtree are representable (§12.1)
            return true;
        }

        // serialize one element into the IR (§12.1)
        devrt::IrNode to_ir(const TreeNode& node) {
            // the node carries the element name, which is what the factory builds (§12.1)
            devrt::IrNode ir;
            // the element name is what the runtime builds (§12.1)
            ir.element = node.element_type;
            // the author assigned id is the identity a reload matches on (§12.1, AD-11)
            ir.id = node.explicit_id;
            // every static assignment becomes a property, and a binding is dropped, which the IR cannot carry (§12.1)
            for (const PropertyAssignment& assignment : node.assignments) {
                // an embedded image is a static value, which the marked spelling preserves (§12.1)
                if (const ImageExpression* image = static_image(*assignment.value)) {
                    // a path with a line break cannot survive the line oriented format, so it is dropped (§12.1)
                    if (image->path.find_first_of("\r\n") != std::string::npos)
                        continue;
                    // the marker keeps the image apart from a plain string, which a reader applies differently (§12.1)
                    ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::string(devrt::IMAGE_VALUE_PREFIX) + image->path});
                    continue;
                }
                // a combo box option list is the string array the runtime reads from the json spelling (§12.1)
                if (node.element_type == "ComboBox" && assignment.name == "items") {
                    // the array is parsed into the one line property the IR carries (§12.1)
                    if (std::optional<std::string> array = string_array_value(*assignment.value)) {
                        // the option list joins the node as one line (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*array)});
                        continue;
                    }
                }
                // a text field decoration list is the record array the runtime reads from json (§9.1, §12.1)
                if (node.element_type == "TextField" && assignment.name == "decorations") {
                    // the ranges are parsed into the one line property the IR carries (§12.1)
                    if (std::optional<std::string> array = decoration_array_value(*assignment.value)) {
                        // the decoration list joins the node as one line (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*array)});
                        continue;
                    }
                }
                // the sign and the literal are read together, because a written negation is part of the value (§11.1)
                bool negative = false;
                // the literal is the value, when the assignment is a static one (§12.1)
                const LiteralExpression* literal = find_literal(*assignment.value, negative);
                // a translated run is a static label, which the preview shows as its source text (§9.2)
                if (literal == nullptr) {
                    // a translation is looked up before the named value sets, because it is a string (§9.2)
                    if (const auto* translation = dynamic_cast<const TranslationExpression*>(assignment.value.get())) {
                        // the source text is escaped like any other string, so a leading marker survives (§12.1)
                        const std::optional<std::string> source = string_value(translation->text);
                        if (!source)
                            continue;
                        // the source text is the default a reader sees without a catalogue (§9.2)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = *source});
                        continue;
                    }
                }
                // a named value member is static too, so it joins the node as the member the author wrote (§12.1)
                if (literal == nullptr) {
                    // the resolved type names the set, and the set name does when no type pass ran (§11.1)
                    if (std::optional<std::string> member = named_value_member(*assignment.value, assignment_type(assignment))) {
                        // the member joins the node in written order (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*member)});
                    }
                    continue;
                }
                // the literal is converted to the spelling the reader parses (§12.1)
                std::optional<std::string> value = literal_value(*literal, negative);
                // a value the reader cannot parse is dropped rather than written wrong (§12.1)
                if (!value)
                    continue;
                // the property joins the node in written order (§12.1)
                ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*value)});
            }
            // every child joins the node in written order, and each is an element because the tree was checked (§12.1)
            for (const std::unique_ptr<TreeNode>& child : node.children)
                ir.children.push_back(to_ir(*child));
            // the node is the serialized element (§12.1)
            return ir;
        }

        // report whether every node of a checked tree is an element the IR can represent (§12.1)
        bool representable(const CheckedNode& node) {
            // a repeat, a condition or a slot has no IR form, so a tree carrying one cannot be serialized (§12.1)
            if (node.kind != TreeNodeKind::Element || node.element_type.empty())
                return false;
            // every child must be representable too, because a partial tree must not be applied (§12.1)
            for (const std::shared_ptr<CheckedNode>& child : node.children) {
                // a missing or unrepresentable child refuses the whole component (§12.1)
                if (child == nullptr || !representable(*child))
                    return false;
            }
            // a declaration is part of the tree the runtime installs, so it must be representable too (§8.3, §12.1)
            if (node.context_menu != nullptr && !representable(*node.context_menu))
                return false;
            // the node and its subtree are representable (§12.1)
            return true;
        }

        // serialize one checked element into the IR (§12.1)
        devrt::IrNode to_ir(const CheckedNode& node) {
            // the node carries the element name, which is what the factory builds (§12.1)
            devrt::IrNode ir;
            // the expanded element is what the runtime builds, because an imported instance was replaced (§12.1)
            ir.element = node.element_type;
            // the author assigned id is the identity a reload matches on (§12.1, AD-11)
            ir.id = node.explicit_id;
            // every static assignment becomes a property, and a binding is dropped, which the IR cannot carry (§12.1)
            for (const CheckedAssignment& assignment : node.assignments) {
                // an embedded image is a static value, which the marked spelling preserves (§12.1)
                if (const ImageExpression* image = static_image(*assignment.value)) {
                    // a path with a line break cannot survive the line oriented format, so it is dropped (§12.1)
                    if (image->path.find_first_of("\r\n") != std::string::npos)
                        continue;
                    // the marker keeps the image apart from a plain string, which a reader applies differently (§12.1)
                    ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::string(devrt::IMAGE_VALUE_PREFIX) + image->path});
                    continue;
                }
                // a combo box option list is the string array the runtime reads from the json spelling (§12.1)
                if (node.element_type == "ComboBox" && assignment.name == "items") {
                    // the array is parsed into the one line property the IR carries (§12.1)
                    if (std::optional<std::string> array = string_array_value(*assignment.value)) {
                        // the option list joins the node as one line (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*array)});
                        continue;
                    }
                }
                // a text field decoration list is the record array the runtime reads from json (§9.1, §12.1)
                if (node.element_type == "TextField" && assignment.name == "decorations") {
                    // the ranges are parsed into the one line property the IR carries (§12.1)
                    if (std::optional<std::string> array = decoration_array_value(*assignment.value)) {
                        // the decoration list joins the node as one line (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*array)});
                        continue;
                    }
                }
                // the sign and the literal are read together, because a written negation is part of the value (§11.1)
                bool negative = false;
                // the literal is the value, when the assignment is a static one (§12.1)
                const LiteralExpression* literal = find_literal(*assignment.value, negative);
                // a translated run is a static label, which the preview shows as its source text (§9.2)
                if (literal == nullptr) {
                    // a translation is looked up before the named value sets, because it is a string (§9.2)
                    if (const auto* translation = dynamic_cast<const TranslationExpression*>(assignment.value.get())) {
                        // the source text is escaped like any other string, so a leading marker survives (§12.1)
                        const std::optional<std::string> source = string_value(translation->text);
                        if (!source)
                            continue;
                        // the source text is the default a reader sees without a catalogue (§9.2)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = *source});
                        continue;
                    }
                }
                // a named value member is static too, so it joins the node as the member the author wrote (§12.1)
                if (literal == nullptr) {
                    // the resolved type names the set, and the set name does when no type pass ran (§11.1)
                    if (std::optional<std::string> member = named_value_member(*assignment.value, assignment_type(assignment))) {
                        // the member joins the node in written order (§12.1)
                        ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*member)});
                    }
                    continue;
                }
                // the literal is converted to the spelling the reader parses (§12.1)
                std::optional<std::string> value = literal_value(*literal, negative);
                // a value the reader cannot parse is dropped rather than written wrong (§12.1)
                if (!value)
                    continue;
                // the property joins the node in written order (§12.1)
                ir.properties.push_back(devrt::IrProperty{.name = assignment.name, .value = std::move(*value)});
            }
            // every child joins the node in written order, and each is an element because the tree was checked (§12.1)
            for (const std::shared_ptr<CheckedNode>& child : node.children)
                // the child is serialized by the same walk, which is the whole recursion (§12.1)
                ir.children.push_back(to_ir(*child));
            // a declaration joins as a child the runtime installs rather than lays out (§8.3, §12.1)
            if (node.context_menu != nullptr)
                ir.children.push_back(to_ir(*node.context_menu));
            // the node is the serialized element (§12.1)
            return ir;
        }
    } // namespace

    std::optional<devrt::IrNode> serialize_component(const ComponentDeclaration& component) {
        // a component with no root element carries no tree, so it serializes to nothing (§11.1)
        if (component.root == nullptr)
            return std::nullopt;
        // a tree with a repeat, a condition or a slot cannot be half represented, so the component is refused (§12.1)
        if (!representable(*component.root))
            return std::nullopt;
        // the root is serialized through the same element walk as every child (§12.1)
        return to_ir(*component.root);
    }

    std::optional<devrt::IrNode> serialize_component(const CheckedComponent& component, const std::vector<ImportedComponent>& imported_components, const std::filesystem::path& source_path) {
        // an imported instance is expanded first, because the dev runtime has no facade to construct (§12.1)
        const std::shared_ptr<CheckedNode> expanded = expand_imported_components(component.root, imported_components, source_path);
        // a component with no root carries no tree, so it serializes to nothing (§11.1)
        if (expanded == nullptr)
            return std::nullopt;
        // a tree with a repeat, a condition or a slot cannot be half represented, so the component is refused (§12.1)
        if (!representable(*expanded))
            return std::nullopt;
        // the expanded tree is serialized through the same checked element walk (§12.1)
        return to_ir(*expanded);
    }
} // namespace albor::compiler
