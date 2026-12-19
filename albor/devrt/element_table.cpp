#include "albor/devrt/element_table.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "albor/core/align.h"
#include "albor/core/json.h"
#include "albor/core/paint.h"
#include "albor/devrt/ir.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/grid_layout.h"
#include "albor/layout/padding_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/layout/sized_box_layout.h"
#include "albor/layout/stack_layout.h"
#include "albor/render/image_resource.h"
#include "albor/resources/embedded_image.h"
#include "albor/resources/utf8_path.h"
#include "albor/runtime/binding_engine.h"
#include "albor/text/text_engine.h"
#include "albor/ui/ui_node.h"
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

namespace albor::devrt
{
    namespace
    {
        // read a float out of a serialized assignment, reporting a value the language never wrote (§12.1)
        bool read_float(std::string_view value, float& out) {
            // the text is trimmed, because an assignment carries the spacing of the definition it was written in (§11.1)
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                value.remove_prefix(1);
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
                value.remove_suffix(1);
            // an empty assignment is a value the language never wrote, so the property keeps what it had (§11.1)
            if (value.empty())
                return false;
            // the text is copied, because the c library reads a terminated buffer rather than a view (§12.1)
            const std::string text(value);
            char* end = nullptr;
            // the parse reports a range the language never writes through the error number, which starts clean (§12.1)
            errno = 0;
            // the parse reads the c locale, which is the locale the serializer writes its decimal point in (§12.1)
            const float parsed = std::strtof(text.c_str(), &end);
            // a parse counts only when it consumed the whole text and stayed in range (§12.1)
            const bool complete = errno != ERANGE && end == text.c_str() + text.size();
            // the caller's value is replaced only when the whole text was read, so a failed parse changes nothing (§12.1)
            out = complete ? parsed : out;
            return complete;
        }

        // read a bool out of a serialized assignment, where the language writes the two words and nothing else (§11.1)
        bool read_bool(std::string_view value, bool& out) {
            // the word decides, so a value outside the set leaves the property as it was (§11.1)
            if (value == "true") {
                out = true;
                return true;
            }
            if (value == "false") {
                out = false;
                return true;
            }
            return false;
        }

        // read a whole number out of a serialized assignment, which a selected index is written as (§11.1)
        bool read_int(std::string_view value, long long& out) {
            // the text is trimmed, because an assignment carries the spacing of the definition it was written in (§11.1)
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                value.remove_prefix(1);
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
                value.remove_suffix(1);
            // an empty assignment is a value the language never wrote, so the property keeps what it had (§11.1)
            if (value.empty())
                return false;
            // the parse is over the trimmed view, because the library wants a contiguous range (§12.1)
            const std::from_chars_result parsed = std::from_chars(value.data(), value.data() + value.size(), out);
            // a trailing remainder means the text was not a number, which is reported rather than half applied (§12.1)
            return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
        }

        // resolve an embedded asset against the root a reload was given, or as written when it has none (§6.4, §12.1)
        std::filesystem::path asset_path(std::string_view path, const std::filesystem::path& asset_root) {
            // the literal path is locale independent, because it arrived as utf-8 bytes (§6.4)
            const std::filesystem::path resolved = resources::path_from_utf8(path);
            // an empty root leaves a relative path as the process sees it, which is the portable default (§12.1)
            if (asset_root.empty())
                return resolved;
            // an absolute path is already fully resolved, so the root must not be prefixed (§6.4)
            if (resolved.is_absolute())
                return resolved;
            // a relative asset joins the root, because that is the directory the source lives in (§6.4)
            return (asset_root / resolved).lexically_normal();
        }

        // read a colour out of a serialized assignment, which the language writes as three channel floats (§11.1)
        bool read_color(std::string_view value, Color& out) {
            // the channels are collected first, because a partial triple is not a colour (§11.1)
            std::vector<std::string_view> parts;
            std::size_t start = 0;
            while (true) {
                const std::size_t comma = value.find(',', start);
                if (comma == std::string_view::npos) {
                    parts.push_back(value.substr(start));
                    break;
                }
                parts.push_back(value.substr(start, comma - start));
                start = comma + 1;
            }
            // the language writes exactly three channels, so anything else is a value it never wrote (§11.1)
            if (parts.size() != 3u)
                return false;
            // the channels are read in order, because the position is the channel (§11.1)
            float red = 0.0f;
            float green = 0.0f;
            float blue = 0.0f;
            if (!read_float(parts[0], red) || !read_float(parts[1], green) || !read_float(parts[2], blue))
                return false;
            // the factory clamps into the unit range, which is what every fill in the framework carries (§6.3)
            out = Color::rgb(red, green, blue);
            return true;
        }

        // read an alignment out of a serialized assignment, which the language writes as the member name (§8.2)
        bool read_align(std::string_view value, Align& out) {
            // the closed set is scanned, because the name is the member (§8.2)
            const std::pair<std::string_view, Align> members[] = {
                {"start", Align::Start},
                {"center", Align::Center},
                {"end", Align::End},
                {"stretch", Align::Stretch},
            };
            for (const std::pair<std::string_view, Align>& member : members) {
                if (member.first == value) {
                    out = member.second;
                    return true;
                }
            }
            return false;
        }

        // read a scrollbar policy out of a serialized assignment, which is a named member of §8
        bool read_scrollbar(std::string_view value, ScrollbarVisibility& out) {
            // the closed set is scanned, because the name is the member the author wrote (§8)
            const std::pair<std::string_view, ScrollbarVisibility> members[] = {
                {"as_needed", ScrollbarVisibility::AsNeeded},
                {"off", ScrollbarVisibility::AlwaysOff},
                {"on", ScrollbarVisibility::AlwaysOn},
            };
            for (const std::pair<std::string_view, ScrollbarVisibility>& member : members) {
                if (member.first == value) {
                    out = member.second;
                    return true;
                }
            }
            return false;
        }

        // apply a property only when the node is the element that declares it, because the name is per element (§11.1)
        template <class Widget, class Setter>
        PropertySetter setter(Setter set) {
            // the type decides whether the assignment belongs, which is what keeps one table from aliasing another (§11.1)
            return [set](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                // the root is unused by a value that carries no asset, which only an image source does (§6.4)
                static_cast<void>(asset_root);
                // the dynamic type is the element the definition named, and a mismatch is a value for nothing (§11.1)
                auto* widget = dynamic_cast<Widget*>(&node);
                if (widget == nullptr)
                    return false;
                // the key is the element and the property, because the name alone is ambiguous across elements (§11.1)
                return set(*widget, value);
            };
        }

        // the closed builtin set of §8, which a Dev build resolves by name and a Release never carries (AD-01)
        const std::unordered_map<std::string_view, NodeFactory>& factories() {
            // the table is built once, because the builtin set is closed (§8)
            static const std::unordered_map<std::string_view, NodeFactory> table{
                // the containers carry no engine, because they only arrange the children they are given (§8.2)
                {"Column", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<ColumnLayout>()); }},
                {"Row", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<RowLayout>()); }},
                {"Padding", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<PaddingLayout>()); }},
                {"SizedBox", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<SizedBoxLayout>()); }},
                {"Stack", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<StackLayout>()); }},
                {"Grid", [](std::string_view, BindingEngine&, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<GridLayout>()); }},
                // a panel is a themed container, so it takes the engine that settles its properties (§8)
                {"Panel", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Panel>(&engine)); }},
                {"Card", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Panel>(&engine)); }},
                // a label measures its text, so it takes both engines (§9.1)
                {"Label", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Label>(&engine, &text)); }},
                // a button measures its label and reacts, so it takes both engines (§8.3, §9.1)
                {"Button", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Button>(&engine, &text)); }},
                // a node outside the closed set has no element, which a caller treats as unnameable (§8)
                {"Slider", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Slider>(&engine)); }},
                {"ProgressBar", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<ProgressBar>(&engine)); }},
                {"CheckBox", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<CheckBox>(&engine)); }},
                {"Canvas", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Canvas>(&engine)); }},
                {"Image", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Image>(&engine)); }},
                {"ScrollView", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<ScrollView>(&engine)); }},
                // a list hosts its rows and owns one selection, so it takes the engine (§8, §18.3)
                {"ListBox", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<ListBox>(&engine)); }},
                // a field measures and edits text, so it takes both engines (§8, §9.1)
                {"TextField", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<TextField>(&engine, &text)); }},
                // a combo box measures its trigger and options, so it takes both engines (§8, §9.1)
                {"ComboBox", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<ComboBox>(&engine, &text)); }},
                // a tab view owns one selected page and draws its labels, so it takes the engine (§8)
                {"TabView", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<TabView>(&engine)); }},
                // a tab page measures its label, so it takes both engines (§8, §9.1)
                {"Tab", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<TabPage>(&engine, &text)); }},
                // a tab title is a container for the strip content, so it takes the engine (§8)
                {"TabTitle", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<TabTitle>(&engine)); }},
                // a radio group owns one selected choice and lays out its children (§8)
                {"RadioGroup", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<RadioGroup>(&engine)); }},
                // a radio button measures its label, so it takes both engines (§8, §9.1)
                {"RadioButton", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<RadioButton>(&engine, &text)); }},
                // a numeric stepper measures its value, so it takes both engines (§8, §9.1)
                {"NumericStepper", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<NumericStepper>(&engine, &text)); }},
                // a menu stacks rows and measures their labels, so it takes both engines (§8, §9.1)
                {"Menu", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<Menu>(&engine, &text)); }},
                // a menu row measures its label, so it takes both engines (§8, §9.1)
                {"MenuItem", [](std::string_view, BindingEngine& engine, TextEngine& text) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<MenuItem>(&engine, &text)); }},
                // a separator draws one rule, so it takes only the engine (§8)
                {"MenuSeparator", [](std::string_view, BindingEngine& engine, TextEngine&) -> std::unique_ptr<UiNode> { return std::unique_ptr<UiNode>(std::make_unique<MenuSeparator>(&engine)); }},
            };
            return table;
        }

        // the per element property catalogue of §8, which only a Dev build resolves by name (§12.1, AD-01)
        const std::unordered_map<std::string, PropertySetter>& setters() {
            // the key is the element and the property, because the name alone is ambiguous across elements (§11.1)
            static const std::unordered_map<std::string, PropertySetter> table{
                // the containers arrange, so their properties are the gaps and insets of §8.2
                {"Column.spacing", setter<ColumnLayout>([](ColumnLayout& node, std::string_view value) {
                     float gap = 0.0f;
                     if (!read_float(value, gap))
                         return false;
                     node.set_gap(gap);
                     return true;
                 })},
                {"Column.padding", setter<ColumnLayout>([](ColumnLayout& node, std::string_view value) {
                     float padding = 0.0f;
                     if (!read_float(value, padding))
                         return false;
                     node.set_padding(padding);
                     return true;
                 })},
                {"Row.spacing", setter<RowLayout>([](RowLayout& node, std::string_view value) {
                     float gap = 0.0f;
                     if (!read_float(value, gap))
                         return false;
                     node.set_gap(gap);
                     return true;
                 })},
                {"Grid.spacing", setter<GridLayout>([](GridLayout& node, std::string_view value) {
                     float gap = 0.0f;
                     if (!read_float(value, gap))
                         return false;
                     node.set_gap(gap);
                     return true;
                 })},
                // the column count is the shape the author wrote, where zero derives it (§8.2)
                {"Grid.columns", setter<GridLayout>([](GridLayout& node, std::string_view value) {
                     long long columns = 0;
                     if (!read_int(value, columns) || columns < 0)
                         return false;
                     node.set_columns(static_cast<int>(columns));
                     return true;
                 })},
                // the row count is the shape the author wrote, where zero derives it (§8.2)
                {"Grid.rows", setter<GridLayout>([](GridLayout& node, std::string_view value) {
                     long long rows = 0;
                     if (!read_int(value, rows) || rows < 0)
                         return false;
                     node.set_rows(static_cast<int>(rows));
                     return true;
                 })},
                {"Padding.padding", setter<PaddingLayout>([](PaddingLayout& node, std::string_view value) {
                     float padding = 0.0f;
                     if (!read_float(value, padding))
                         return false;
                     node.set_padding(padding);
                     return true;
                 })},
                {"SizedBox.width", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float width = 0.0f;
                     if (!read_float(value, width))
                         return false;
                     node.set_width(width);
                     return true;
                 })},
                {"SizedBox.height", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float height = 0.0f;
                     if (!read_float(value, height))
                         return false;
                     node.set_height(height);
                     return true;
                 })},
                {"SizedBox.min_width", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float min_width = 0.0f;
                     if (!read_float(value, min_width))
                         return false;
                     node.set_min_width(min_width);
                     return true;
                 })},
                {"SizedBox.min_height", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float min_height = 0.0f;
                     if (!read_float(value, min_height))
                         return false;
                     node.set_min_height(min_height);
                     return true;
                 })},
                {"SizedBox.max_width", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float max_width = 0.0f;
                     if (!read_float(value, max_width))
                         return false;
                     node.set_max_width(max_width);
                     return true;
                 })},
                {"SizedBox.max_height", setter<SizedBoxLayout>([](SizedBoxLayout& node, std::string_view value) {
                     float max_height = 0.0f;
                     if (!read_float(value, max_height))
                         return false;
                     node.set_max_height(max_height);
                     return true;
                 })},
                // a panel presents the inset, gap, face and border of a card (§8.2, §8.4)
                {"Panel.padding", setter<Panel>([](Panel& node, std::string_view value) {
                     float padding = 0.0f;
                     if (!read_float(value, padding))
                         return false;
                     node.set_padding(padding);
                     return true;
                 })},
                {"Panel.spacing", setter<Panel>([](Panel& node, std::string_view value) {
                     float spacing = 0.0f;
                     if (!read_float(value, spacing))
                         return false;
                     node.set_spacing(spacing);
                     return true;
                 })},
                {"Panel.background", setter<Panel>([](Panel& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_background(color);
                     return true;
                 })},
                {"Panel.corner_radius", setter<Panel>([](Panel& node, std::string_view value) {
                     float radius = 0.0f;
                     if (!read_float(value, radius))
                         return false;
                     node.set_corner_radius(radius);
                     return true;
                 })},
                {"Panel.border_width", setter<Panel>([](Panel& node, std::string_view value) {
                     float width = 0.0f;
                     if (!read_float(value, width))
                         return false;
                     node.set_border_width(width);
                     return true;
                 })},
                {"Panel.border_color", setter<Panel>([](Panel& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_border_color(color);
                     return true;
                 })},
                // a card is the same facade under the spelling a settings page uses (§8.2)
                {"Card.padding", setter<Panel>([](Panel& node, std::string_view value) {
                     float padding = 0.0f;
                     if (!read_float(value, padding))
                         return false;
                     node.set_padding(padding);
                     return true;
                 })},
                {"Card.spacing", setter<Panel>([](Panel& node, std::string_view value) {
                     float spacing = 0.0f;
                     if (!read_float(value, spacing))
                         return false;
                     node.set_spacing(spacing);
                     return true;
                 })},
                {"Card.background", setter<Panel>([](Panel& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_background(color);
                     return true;
                 })},
                {"Card.corner_radius", setter<Panel>([](Panel& node, std::string_view value) {
                     float radius = 0.0f;
                     if (!read_float(value, radius))
                         return false;
                     node.set_corner_radius(radius);
                     return true;
                 })},
                {"Card.border_width", setter<Panel>([](Panel& node, std::string_view value) {
                     float width = 0.0f;
                     if (!read_float(value, width))
                         return false;
                     node.set_border_width(width);
                     return true;
                 })},
                {"Card.border_color", setter<Panel>([](Panel& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_border_color(color);
                     return true;
                 })},
                // a label presents text, so its properties are the text and the two type attributes of §9.1
                {"Label.text", setter<Label>([](Label& node, std::string_view value) {
                     node.set_text(std::string(value));
                     return true;
                 })},
                {"Label.foreground", setter<Label>([](Label& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_foreground(color);
                     return true;
                 })},
                {"Label.font_size", setter<Label>([](Label& node, std::string_view value) {
                     float size = 0.0f;
                     if (!read_float(value, size))
                         return false;
                     node.set_font_size(size);
                     return true;
                 })},
                // a button presents a label and a fill, which is what §8.4 styles (§8)
                {"Button.text", setter<Button>([](Button& node, std::string_view value) {
                     node.set_label(std::string(value));
                     return true;
                 })},
                {"Button.text_align", setter<Button>([](Button& node, std::string_view value) {
                     // the alignment is a named member, which places the run inside the plate (§8.2)
                     Align align;
                     if (!read_align(value, align))
                         return false;
                     node.set_text_align(align);
                     return true;
                 })},
                {"Button.tooltip", setter<Button>([](Button& node, std::string_view value) {
                     node.set_tooltip(std::string(value));
                     return true;
                 })},
                {"Button.icon",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     // the dynamic type is the element the definition named, which keeps the key per element (§11.1)
                     auto* button = dynamic_cast<Button*>(&node);
                     if (button == nullptr)
                         return false;
                     // a plain string is not an asset, because the serializer marks every image value (§12.1)
                     if (value.substr(0, IMAGE_VALUE_PREFIX.size()) != IMAGE_VALUE_PREFIX)
                         return false;
                     // the marker is removed so only the path reaches the registry (§12.1)
                     value.remove_prefix(IMAGE_VALUE_PREFIX.size());
                     // an empty path names no file, so the property keeps what it had (§6.4)
                     if (value.empty())
                         return false;
                     // the registry decodes once and hands back a retained handle, which the button keeps alive (§6.4)
                     std::shared_ptr<const ImageResource> source = resources::ImageRegistry::load_file(asset_path(value, asset_root));
                     // a file that does not decode is refused, so a later reload may still fix it (§6.4)
                     if (!source)
                         return false;
                     button->set_icon(std::move(source));
                     return true;
                 }},
                {"Button.icon_size", setter<Button>([](Button& node, std::string_view value) {
                     float size = 0.0f;
                     if (!read_float(value, size))
                         return false;
                     node.set_icon_size(size);
                     return true;
                 })},
                {"Button.background", setter<Button>([](Button& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_background(color);
                     return true;
                 })},
                {"Button.disabled", setter<Button>([](Button& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                // a button marked default is the one return runs in a dialog (§8.3)
                {"Button.default", setter<Button>([](Button& node, std::string_view value) {
                     bool is_default = false;
                     if (!read_bool(value, is_default))
                         return false;
                     node.set_default(is_default);
                     return true;
                 })},
                // a button marked cancel is the one escape runs in a dialog (§8.3)
                {"Button.cancel", setter<Button>([](Button& node, std::string_view value) {
                     bool is_cancel = false;
                     if (!read_bool(value, is_cancel))
                         return false;
                     node.set_cancel(is_cancel);
                     return true;
                 })},
                // a slider presents a value and two fills, which is what its track and thumb are painted with (§8)
                {"Slider.value", setter<Slider>([](Slider& node, std::string_view value) {
                     float next = 0.0f;
                     if (!read_float(value, next))
                         return false;
                     node.set_value(next);
                     return true;
                 })},
                {"Slider.disabled", setter<Slider>([](Slider& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                {"Slider.track_color", setter<Slider>([](Slider& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_track_color(color);
                     return true;
                 })},
                {"Slider.thumb_color", setter<Slider>([](Slider& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_thumb_color(color);
                     return true;
                 })},
                // a progress bar shows a fraction against two fills (§8)
                {"ProgressBar.value", setter<ProgressBar>([](ProgressBar& node, std::string_view value) {
                     float next = 0.0f;
                     if (!read_float(value, next))
                         return false;
                     node.set_value(next);
                     return true;
                 })},
                {"ProgressBar.indeterminate", setter<ProgressBar>([](ProgressBar& node, std::string_view value) {
                     bool indeterminate = false;
                     if (!read_bool(value, indeterminate))
                         return false;
                     node.set_indeterminate(indeterminate);
                     return true;
                 })},
                {"ProgressBar.disabled", setter<ProgressBar>([](ProgressBar& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                {"ProgressBar.track_color", setter<ProgressBar>([](ProgressBar& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_track_color(color);
                     return true;
                 })},
                {"ProgressBar.fill_color", setter<ProgressBar>([](ProgressBar& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_fill_color(color);
                     return true;
                 })},
                // an image draws a retained asset and names it, which is what §6.4 and §10.1 carry (§8)
                {"Image.source",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     // the dynamic type is the element the definition named, and a mismatch is a value for nothing (§11.1)
                     auto* image = dynamic_cast<Image*>(&node);
                     if (image == nullptr)
                         return false;
                     // a plain string is not an asset, because the serializer marks every image value (§12.1)
                     if (value.substr(0, IMAGE_VALUE_PREFIX.size()) != IMAGE_VALUE_PREFIX)
                         return false;
                     // the marker is removed so only the path reaches the registry (§12.1)
                     value.remove_prefix(IMAGE_VALUE_PREFIX.size());
                     // an empty path names no file, so the property keeps what it had (§6.4)
                     if (value.empty())
                         return false;
                     // the registry decodes once and hands back a retained handle, which the widget keeps alive (§6.4)
                     std::shared_ptr<const ImageResource> source = resources::ImageRegistry::load_file(asset_path(value, asset_root));
                     // a file that does not decode is refused, so a later reload may still fix it (§6.4)
                     if (!source)
                         return false;
                     image->set_source(std::move(source));
                     return true;
                 }},
                {"Image.description", setter<Image>([](Image& node, std::string_view value) {
                     node.set_description(std::string(value));
                     return true;
                 })},
                {"Image.width", setter<Image>([](Image& node, std::string_view value) {
                     float width = 0.0f;
                     if (!read_float(value, width))
                         return false;
                     node.set_width(width);
                     return true;
                 })},
                {"Image.height", setter<Image>([](Image& node, std::string_view value) {
                     float height = 0.0f;
                     if (!read_float(value, height))
                         return false;
                     node.set_height(height);
                     return true;
                 })},
                // a tab view owns one selected page, which the author may write first (§8)
                {"TabView.selected", setter<TabView>([](TabView& node, std::string_view value) {
                     long long index = 0;
                     if (!read_int(value, index))
                         return false;
                     node.set_selected(static_cast<int>(index));
                     return true;
                 })},
                // a tab view runs its strip down the left side when the author asks for it (§8)
                {"TabView.vertical", setter<TabView>([](TabView& node, std::string_view value) {
                     bool vertical = false;
                     if (!read_bool(value, vertical))
                         return false;
                     node.set_vertical(vertical);
                     return true;
                 })},
                // a tab page carries the label its strip draws (§8)
                {"Tab.label", setter<TabPage>([](TabPage& node, std::string_view value) {
                     node.set_label(std::string(value));
                     return true;
                 })},
                // a radio group owns one selected value and lays out its choices (§8)
                {"RadioGroup.selected", setter<RadioGroup>([](RadioGroup& node, std::string_view value) {
                     long long selected = 0;
                     if (!read_int(value, selected))
                         return false;
                     node.set_selected(static_cast<int>(selected));
                     return true;
                 })},
                {"RadioGroup.vertical", setter<RadioGroup>([](RadioGroup& node, std::string_view value) {
                     bool vertical = false;
                     if (!read_bool(value, vertical))
                         return false;
                     node.set_vertical(vertical);
                     return true;
                 })},
                {"RadioGroup.spacing", setter<RadioGroup>([](RadioGroup& node, std::string_view value) {
                     float spacing = 0.0f;
                     if (!read_float(value, spacing))
                         return false;
                     node.set_spacing(spacing);
                     return true;
                 })},
                // a radio choice carries a value, a label and a disabled state (§8)
                {"RadioButton.value", setter<RadioButton>([](RadioButton& node, std::string_view value) {
                     long long choice = 0;
                     if (!read_int(value, choice))
                         return false;
                     node.set_value(static_cast<int>(choice));
                     return true;
                 })},
                {"RadioButton.label", setter<RadioButton>([](RadioButton& node, std::string_view value) {
                     node.set_label(std::string(value));
                     return true;
                 })},
                {"RadioButton.disabled", setter<RadioButton>([](RadioButton& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                // a numeric stepper carries a value, a range and a step (§8)
                {"NumericStepper.value", setter<NumericStepper>([](NumericStepper& node, std::string_view value) {
                     float next = 0.0f;
                     if (!read_float(value, next))
                         return false;
                     node.set_value(next);
                     return true;
                 })},
                {"NumericStepper.min", setter<NumericStepper>([](NumericStepper& node, std::string_view value) {
                     float minimum = 0.0f;
                     if (!read_float(value, minimum))
                         return false;
                     node.set_minimum(minimum);
                     return true;
                 })},
                {"NumericStepper.max", setter<NumericStepper>([](NumericStepper& node, std::string_view value) {
                     float maximum = 0.0f;
                     if (!read_float(value, maximum))
                         return false;
                     node.set_maximum(maximum);
                     return true;
                 })},
                {"NumericStepper.step", setter<NumericStepper>([](NumericStepper& node, std::string_view value) {
                     float step = 0.0f;
                     if (!read_float(value, step))
                         return false;
                     node.set_step(step);
                     return true;
                 })},
                {"NumericStepper.disabled", setter<NumericStepper>([](NumericStepper& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                // a checkbox presents its state and two fills, which is what §8.4 styles (§8)
                {"CheckBox.checked", setter<CheckBox>([](CheckBox& node, std::string_view value) {
                     bool checked = false;
                     if (!read_bool(value, checked))
                         return false;
                     node.set_checked(checked);
                     return true;
                 })},
                {"CheckBox.disabled", setter<CheckBox>([](CheckBox& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                {"CheckBox.outline", setter<CheckBox>([](CheckBox& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_outline(color);
                     return true;
                 })},
                {"CheckBox.check_fill", setter<CheckBox>([](CheckBox& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_check_fill(color);
                     return true;
                 })},
                // a viewport presents its scrollbar and the rows it measures, which is what §8.2 arranges (§8)
                {"ScrollView.viewport_width", setter<ScrollView>([](ScrollView& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     const Size extent = node.viewport_extent();
                     node.set_viewport_extent(Size{.width = pixels, .height = extent.height});
                     return true;
                 })},
                {"ScrollView.viewport_height", setter<ScrollView>([](ScrollView& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     const Size extent = node.viewport_extent();
                     node.set_viewport_extent(Size{.width = extent.width, .height = pixels});
                     return true;
                 })},
                {"ScrollView.overscan", setter<ScrollView>([](ScrollView& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     node.set_overscan(pixels);
                     return true;
                 })},
                {"ScrollView.scrollbar", setter<ScrollView>([](ScrollView& node, std::string_view value) {
                     ScrollbarVisibility visibility;
                     if (!read_scrollbar(value, visibility))
                         return false;
                     node.set_scrollbar_visibility(visibility);
                     return true;
                 })},
                {"ScrollView.row_height", setter<ScrollView>([](ScrollView& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     node.set_row_height(pixels);
                     return true;
                 })},
                // a list owns one selection and shapes its rows, which is what §8.3 navigates (§8, §18.3)
                {"ListBox.viewport_width", setter<ListBox>([](ListBox& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     const Size extent = node.scroll_view().viewport_extent();
                     node.set_viewport_extent(Size{.width = pixels, .height = extent.height});
                     return true;
                 })},
                {"ListBox.viewport_height", setter<ListBox>([](ListBox& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     const Size extent = node.scroll_view().viewport_extent();
                     node.set_viewport_extent(Size{.width = extent.width, .height = pixels});
                     return true;
                 })},
                {"ListBox.selected", setter<ListBox>([](ListBox& node, std::string_view value) {
                     long long index = 0;
                     if (!read_int(value, index))
                         return false;
                     // a negative index is no selection at all, so it clears rather than clamps (§18.3)
                     if (index < 0) {
                         node.clear_selection();
                         return true;
                     }
                     node.set_selected_index(static_cast<std::size_t>(index));
                     return true;
                 })},
                {"ListBox.row_height", setter<ListBox>([](ListBox& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     node.set_row_height(pixels);
                     return true;
                 })},
                {"ListBox.overscan", setter<ListBox>([](ListBox& node, std::string_view value) {
                     float pixels = 0.0f;
                     if (!read_float(value, pixels))
                         return false;
                     node.set_overscan(pixels);
                     return true;
                 })},
                {"ListBox.scrollbar", setter<ListBox>([](ListBox& node, std::string_view value) {
                     ScrollbarVisibility visibility;
                     if (!read_scrollbar(value, visibility))
                         return false;
                     node.set_scrollbar_visibility(visibility);
                     return true;
                 })},
                {"ListBox.disabled", setter<ListBox>([](ListBox& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                // a field edits text, so its properties are the value and the editing attributes of §8
                {"TextField.value", setter<TextField>([](TextField& node, std::string_view value) {
                     node.set_value(std::string(value));
                     return true;
                 })},
                {"TextField.placeholder", setter<TextField>([](TextField& node, std::string_view value) {
                     node.set_placeholder(std::string(value));
                     return true;
                 })},
                {"TextField.read_only", setter<TextField>([](TextField& node, std::string_view value) {
                     bool read_only = false;
                     if (!read_bool(value, read_only))
                         return false;
                     node.set_read_only(read_only);
                     return true;
                 })},
                {"TextField.multiline", setter<TextField>([](TextField& node, std::string_view value) {
                     bool multiline = false;
                     if (!read_bool(value, multiline))
                         return false;
                     node.set_multiline(multiline);
                     return true;
                 })},
                {"TextField.line_numbers", setter<TextField>([](TextField& node, std::string_view value) {
                     bool line_numbers = false;
                     if (!read_bool(value, line_numbers))
                         return false;
                     node.set_line_numbers(line_numbers);
                     return true;
                 })},
                {"TextField.follow_end", setter<TextField>([](TextField& node, std::string_view value) {
                     bool follow_end = false;
                     if (!read_bool(value, follow_end))
                         return false;
                     node.set_follow_end(follow_end);
                     return true;
                 })},
                {"TextField.content_align", setter<TextField>([](TextField& node, std::string_view value) {
                     // the alignment is a named member, which places the run inside the plate (§8.2)
                     Align align;
                     if (!read_align(value, align))
                         return false;
                     node.set_content_align(align);
                     return true;
                 })},
                {"TextField.scrollbar", setter<TextField>([](TextField& node, std::string_view value) {
                     // the policy is a named member, which decides whether the bar is drawn (§8)
                     ScrollbarVisibility visibility;
                     if (!read_scrollbar(value, visibility))
                         return false;
                     node.set_scrollbar_visibility(visibility);
                     return true;
                 })},
                {"TextField.disabled", setter<TextField>([](TextField& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                {"TextField.font_size", setter<TextField>([](TextField& node, std::string_view value) {
                     float size = 0.0f;
                     if (!read_float(value, size))
                         return false;
                     node.set_font_size(size);
                     return true;
                 })},
                // a text field paints declared byte ranges, which the serializer writes as json objects (§9.1)
                {"TextField.decorations", setter<TextField>([](TextField& node, std::string_view value) {
                     // the serialized array is parsed as json, because a decoration list is more than one value (§12.1)
                     const std::optional<core::Json> parsed = core::Json::parse(value);
                     // a malformed list is refused rather than partially applied (§12.1)
                     if (!parsed || parsed->kind() != core::Json::Kind::Array)
                         return false;
                     // the ranges are built in declaration order, which is the paint order (§9.1)
                     std::vector<TextDecoration> decorations;
                     for (const core::Json& option : parsed->as_array()) {
                         // each range is an object, because a decoration has named fields (§9.1)
                         if (option.kind() != core::Json::Kind::Object)
                             return false;
                         // the range starts at zero until the object names a field (§9.1)
                         TextDecoration decoration;
                         // the start is an integer string the serializer wrote (§12.1)
                         if (const core::Json* start = option.member("start"); start != nullptr) {
                             long long index = 0;
                             if (start->kind() != core::Json::Kind::String || !read_int(start->as_string(), index))
                                 return false;
                             decoration.start = static_cast<std::size_t>(std::max<long long>(0, index));
                         }
                         // the end is an integer string and must not precede the start (§12.1)
                         if (const core::Json* end = option.member("end"); end != nullptr) {
                             long long index = 0;
                             if (end->kind() != core::Json::Kind::String || !read_int(end->as_string(), index))
                                 return false;
                             decoration.end = static_cast<std::size_t>(std::max<long long>(0, index));
                         }
                         // the foreground is the three channel spelling the colour reader takes (§6.1)
                         if (const core::Json* foreground = option.member("foreground"); foreground != nullptr) {
                             if (foreground->kind() != core::Json::Kind::String || !read_color(foreground->as_string(), decoration.foreground))
                                 return false;
                         }
                         // the background is the same three channel spelling (§6.1)
                         if (const core::Json* background = option.member("background"); background != nullptr) {
                             if (background->kind() != core::Json::Kind::String || !read_color(background->as_string(), decoration.background))
                                 return false;
                         }
                         // the underline is a boolean string, which is what the language wrote (§9.1)
                         if (const core::Json* underline = option.member("underline"); underline != nullptr) {
                             if (underline->kind() != core::Json::Kind::String || !read_bool(underline->as_string(), decoration.underline))
                                 return false;
                         }
                         // the range joins the list only after every field parsed (§9.1)
                         decorations.push_back(decoration);
                     }
                     // the runtime list is replaced only after the whole array parsed (§12.1)
                     node.set_decorations(std::move(decorations));
                     return true;
                 })},
                // a combo box chooses one option and carries its hint and disabled state (§8)
                {"ComboBox.items", setter<ComboBox>([](ComboBox& node, std::string_view value) {
                     // the serialized array is parsed as json, because an option list is more than one value (§12.1)
                     const std::optional<core::Json> parsed = core::Json::parse(value);
                     // a malformed list is refused rather than partially applied (§12.1)
                     if (!parsed || parsed->kind() != core::Json::Kind::Array)
                         return false;
                     // the option strings are copied in display order, which is the order the array carried (§8)
                     std::vector<std::string> items;
                     for (const core::Json& option : parsed->as_array()) {
                         // an option that is not a string is not a value the control can show (§12.1)
                         if (option.kind() != core::Json::Kind::String)
                             return false;
                         // the string is the text the trigger and the popup draw (§8)
                         items.push_back(option.as_string());
                     }
                     // the runtime list is replaced only after the whole array parsed (§12.1)
                     node.set_items(std::move(items));
                     return true;
                 })},
                {"ComboBox.selected", setter<ComboBox>([](ComboBox& node, std::string_view value) {
                     long long index = 0;
                     if (!read_int(value, index))
                         return false;
                     node.set_selected(static_cast<int>(index));
                     return true;
                 })},
                {"ComboBox.label", setter<ComboBox>([](ComboBox& node, std::string_view value) {
                     node.set_label(std::string(value));
                     return true;
                 })},
                {"ComboBox.placeholder", setter<ComboBox>([](ComboBox& node, std::string_view value) {
                     node.set_placeholder(std::string(value));
                     return true;
                 })},
                {"ComboBox.disabled", setter<ComboBox>([](ComboBox& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                // a menu card resolves the same inset, gap, face and ceiling the compiled path sets (§8.2, §8.4)
                {"Menu.padding", setter<Menu>([](Menu& node, std::string_view value) {
                     float padding = 0.0f;
                     if (!read_float(value, padding))
                         return false;
                     node.set_padding(padding);
                     return true;
                 })},
                {"Menu.spacing", setter<Menu>([](Menu& node, std::string_view value) {
                     float spacing = 0.0f;
                     if (!read_float(value, spacing))
                         return false;
                     node.set_spacing(spacing);
                     return true;
                 })},
                {"Menu.background", setter<Menu>([](Menu& node, std::string_view value) {
                     Color background;
                     if (!read_color(value, background))
                         return false;
                     node.set_background(background);
                     return true;
                 })},
                {"Menu.corner_radius", setter<Menu>([](Menu& node, std::string_view value) {
                     float radius = 0.0f;
                     if (!read_float(value, radius))
                         return false;
                     node.set_corner_radius(radius);
                     return true;
                 })},
                {"Menu.maximum_height", setter<Menu>([](Menu& node, std::string_view value) {
                     float height = 0.0f;
                     if (!read_float(value, height))
                         return false;
                     node.set_maximum_height(height);
                     return true;
                 })},
                {"Menu.border_width", setter<Menu>([](Menu& node, std::string_view value) {
                     float width = 0.0f;
                     if (!read_float(value, width))
                         return false;
                     node.set_border_width(width);
                     return true;
                 })},
                {"Menu.border_color", setter<Menu>([](Menu& node, std::string_view value) {
                     Color color;
                     if (!read_color(value, color))
                         return false;
                     node.set_border_color(color);
                     return true;
                 })},
                // a menu row carries its label, accelerator and item state (§8.3)
                {"MenuItem.text", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     node.set_label(std::string(value));
                     return true;
                 })},
                {"MenuItem.shortcut", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     node.set_shortcut_text(std::string(value));
                     return true;
                 })},
                {"MenuItem.disabled", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     bool disabled = false;
                     if (!read_bool(value, disabled))
                         return false;
                     node.set_disabled(disabled);
                     return true;
                 })},
                {"MenuItem.checked", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     bool checked = false;
                     if (!read_bool(value, checked))
                         return false;
                     node.set_checked(checked);
                     return true;
                 })},
                {"MenuItem.checkable", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     bool checkable = false;
                     if (!read_bool(value, checkable))
                         return false;
                     node.set_checkable(checkable);
                     return true;
                 })},
                {"MenuItem.radio_group", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     node.set_radio_group(std::string(value));
                     return true;
                 })},
                {"MenuItem.default", setter<MenuItem>([](MenuItem& node, std::string_view value) {
                     bool is_default = false;
                     if (!read_bool(value, is_default))
                         return false;
                     node.set_default(is_default);
                     return true;
                 })},
                {"MenuItem.icon",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     // the dynamic type is the element the definition named, which keeps the key per element (§11.1)
                     auto* item = dynamic_cast<MenuItem*>(&node);
                     if (item == nullptr)
                         return false;
                     // a plain string is not an asset, because the serializer marks every image value (§12.1)
                     if (value.substr(0, IMAGE_VALUE_PREFIX.size()) != IMAGE_VALUE_PREFIX)
                         return false;
                     // the marker is removed so only the path reaches the registry (§12.1)
                     value.remove_prefix(IMAGE_VALUE_PREFIX.size());
                     // an empty path names no file, so the property keeps what it had (§6.4)
                     if (value.empty())
                         return false;
                     // the registry decodes once and hands back a retained handle, which the row keeps alive (§6.4)
                     std::shared_ptr<const ImageResource> source = resources::ImageRegistry::load_file(asset_path(value, asset_root));
                     // a file that does not decode is refused, so a later reload may still fix it (§6.4)
                     if (!source)
                         return false;
                     item->set_icon(std::move(source));
                     return true;
                 }},
                // a common visible flag hides any element, including a menu row or a separator (§8.3)
                {"*.visible",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     static_cast<void>(asset_root);
                     bool visible = true;
                     if (!read_bool(value, visible))
                         return false;
                     node.set_visible(visible);
                     return true;
                 }},
                // the two alignments every element declares, so they resolve for any element rather than per one (§8.2)
                {"*.horizontal_align",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     static_cast<void>(asset_root);
                     Align align;
                     if (!read_align(value, align))
                         return false;
                     node.set_horizontal_align(align);
                     return true;
                 }},
                {"*.vertical_align",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     static_cast<void>(asset_root);
                     Align align;
                     if (!read_align(value, align))
                         return false;
                     node.set_vertical_align(align);
                     return true;
                 }},
                // the hover text every element declares, which reaches any element through the wildcard (§8.3)
                {"*.tooltip",
                 [](UiNode& node, std::string_view value, const std::filesystem::path& asset_root) {
                     static_cast<void>(asset_root);
                     node.set_tooltip(std::string(value));
                     return true;
                 }},
            };
            return table;
        }
    } // namespace

    std::unique_ptr<UiNode> create_node(std::string_view element, BindingEngine& engine, TextEngine& text) {
        // the closed set decides, because a name outside it is a definition the runtime never wrote (§8)
        const auto found = factories().find(element);
        // an unknown element is refused rather than guessed, because a guess would replace a subtree silently (§12.1)
        if (found == factories().end())
            return nullptr;
        // the factory builds over the engines the window owns, because a widget borrows them for the whole run (§8.1)
        return found->second(element, engine, text);
    }

    bool known_element(std::string_view element) {
        // the closed set decides, because the builtin elements are the ones a definition may name (§8)
        return factories().find(element) != factories().end();
    }

    bool apply_property(UiNode& node, std::string_view element, std::string_view property, std::string_view value, const std::filesystem::path& asset_root, float surface_scale) {
        // a marker check happens after a plain string escape, because a leading @ may be literal text (§12.1)
        std::string resolved;
        if (value.rfind(STRING_ESCAPE_PREFIX, 0) == 0) {
            // the doubled prefix is unescaped to one @, which restores the string the author wrote (§12.1)
            resolved.assign(value.substr(1));
            value = resolved;
        }
        // a physical marker resolves against the surface ratio before any setter reads the number (§12.1, AD-27)
        else if (value.rfind(PHYSICAL_VALUE_PREFIX, 0) == 0) {
            // the physical number is parsed after the marker, because the marker carries the unit (§12.1, AD-27)
            float physical = 0.0f;
            if (!read_float(value.substr(PHYSICAL_VALUE_PREFIX.size()), physical))
                return false;
            // the value divides by the surface ratio, which turns physical pixels into logical ones (§12.1, AD-27)
            const float scale = surface_scale > 0.0f ? surface_scale : 1.0f;
            // the number is formatted in the c locale, which every setter reads back (§12.1)
            char buffer[64];
            std::snprintf(buffer, sizeof buffer, "%.9g", physical / scale);
            // the resolved text replaces the marker, so the typed setters stay unaware of the marker (§12.1, AD-27)
            resolved = buffer;
            value = resolved;
        }
        // the per element entry is tried first, because a property belongs to the element that declares it (§11.1)
        const std::string key = std::string(element) + "." + std::string(property);
        const auto found = setters().find(key);
        if (found != setters().end()) {
            // the setter rejects a node whose dynamic type is not the element, so nothing is applied by name alone (§11.1)
            return found->second(node, value, asset_root);
        }
        // the common entry is a wildcard, because the two alignments resolve for every element of §8.2
        const auto common = setters().find(std::string("*.") + std::string(property));
        // a name outside both sets is a property no element declares, which is reported rather than ignored (§11.1)
        if (common == setters().end())
            return false;
        // the wildcard setter answers whether the value was one the alignment holds (§11.1)
        return common->second(node, value, asset_root);
    }

    bool install_context_menu(UiNode& parent, const IrNode& definition, const std::filesystem::path& asset_root, float surface_scale) {
        // only a field owns a declarative menu, because it is the first control with that capability (§8.3)
        auto* field = dynamic_cast<TextField*>(&parent);
        if (field == nullptr)
            return false;
        // the definition is copied, because the IR frame the manifest was read from does not outlive the call (§12.1)
        auto declaration = std::make_shared<const IrNode>(definition);
        // the builder runs at open time, so it reads the current field and the static declaration (§8.3)
        field->set_context_menu_builder([field, declaration, asset_root, surface_scale](Menu& menu) {
            // a hidden declaration opens nothing, which the preview and the compiled path agree on (§8.3)
            bool visible = true;
            for (const IrProperty& property : declaration->properties) {
                // only the visibility is read here, because the other properties style the card (§8.3)
                if (property.name != "visible")
                    continue;
                // a value the reader cannot parse leaves the visible default in place (§8.3)
                static_cast<void>(read_bool(property.value, visible));
            }
            // a hidden menu returns before it adds any row (§8.3)
            if (!visible)
                return;
            // the author identity reaches the popup, which keeps the declaration addressable (§8.3)
            if (!declaration->id.empty())
                menu.set_explicit_id(declaration->id);
            // the card properties land first, so the standard group and the rows sit inside them (§8.3)
            for (const IrProperty& property : declaration->properties) {
                // the switch and visibility are not menu setters, because they change the builder (§8.3)
                if (property.name == "standard_items" || property.name == "visible")
                    continue;
                // the property lands on the menu surface, or is dropped when the IR never carried it (§8.3)
                static_cast<void>(apply_property(menu, "Menu", property.name, property.value, asset_root, surface_scale));
            }
            // the standard group is the default, because a plain declaration still edits text (§8.3)
            bool standard = true;
            for (const IrProperty& property : declaration->properties) {
                // only the switch changes the standard group (§8.3)
                if (property.name != "standard_items")
                    continue;
                // a value the reader cannot parse leaves the default group in place (§8.3)
                static_cast<void>(read_bool(property.value, standard));
            }
            // the framework group is appended before the custom rows, which is the fixed order (§8.3)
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
                    leading_separator = declaration->children[index].element == "MenuSeparator";
                // only an item is custom content, because a separator carries no action (§8.3)
                if (declaration->children[index].element != "MenuItem")
                    continue;
                // the custom group exists when at least one item was written (§8.3)
                custom_rows = true;
                // an item without a visibility binding is always shown (§8.3)
                bool item_visible = true;
                for (const IrProperty& property : declaration->children[index].properties) {
                    // only the visibility decides this item's contribution (§8.3)
                    if (property.name != "visible")
                        continue;
                    // a value the reader cannot parse leaves the item visible (§8.3)
                    static_cast<void>(read_bool(property.value, item_visible));
                }
                // any visible item keeps the generated rule (§8.3)
                any_visible = any_visible || item_visible;
            }
            // the rule is generated only when the standard group and a custom item are present (§8.3)
            if (standard && custom_rows && !leading_separator && any_visible)
                menu.add_separator();
            // each row is built in written order, because a menu is an ordered list (§8.3)
            for (const IrNode& child : declaration->children) {
                // an item carries its label, accelerator and state (§8.3)
                if (child.element == "MenuItem") {
                    // the row takes its identity and an empty label, which the properties then fill (§8.3)
                    MenuItem& item = menu.add_item(std::string{}, child.id);
                    // each static row property lands through the same table the layout path uses (§8.3)
                    for (const IrProperty& property : child.properties)
                        static_cast<void>(apply_property(item, "MenuItem", property.name, property.value, asset_root, surface_scale));
                }
                // a separator carries only its common visibility (§8.3)
                else if (child.element == "MenuSeparator") {
                    // the rule is built between the rows it groups (§8.3)
                    MenuSeparator& separator = menu.add_separator();
                    // each written property is applied through the wildcard surface (§8.3)
                    for (const IrProperty& property : child.properties)
                        static_cast<void>(apply_property(separator, "MenuSeparator", property.name, property.value, asset_root, surface_scale));
                }
            }
        });
        // the declaration was installed on the one parent that can present it (§8.3)
        return true;
    }

    std::string_view element_of(const UiNode& node) {
        // the dynamic type decides, because a node is one element of the closed set and nothing else (§8)
        const std::pair<const UiNode*, std::string_view> elements[] = {
            {dynamic_cast<const ColumnLayout*>(&node), "Column"}, {dynamic_cast<const RowLayout*>(&node), "Row"}, {dynamic_cast<const PaddingLayout*>(&node), "Padding"}, {dynamic_cast<const SizedBoxLayout*>(&node), "SizedBox"}, {dynamic_cast<const StackLayout*>(&node), "Stack"}, {dynamic_cast<const GridLayout*>(&node), "Grid"}, {dynamic_cast<const Panel*>(&node), "Panel"}, {dynamic_cast<const Label*>(&node), "Label"}, {dynamic_cast<const Button*>(&node), "Button"}, {dynamic_cast<const Slider*>(&node), "Slider"}, {dynamic_cast<const CheckBox*>(&node), "CheckBox"}, {dynamic_cast<const Canvas*>(&node), "Canvas"}, {dynamic_cast<const Image*>(&node), "Image"}, {dynamic_cast<const ScrollView*>(&node), "ScrollView"}, {dynamic_cast<const ListBox*>(&node), "ListBox"}, {dynamic_cast<const ComboBox*>(&node), "ComboBox"}, {dynamic_cast<const TabView*>(&node), "TabView"}, {dynamic_cast<const TabPage*>(&node), "Tab"}, {dynamic_cast<const TabTitle*>(&node), "TabTitle"}, {dynamic_cast<const RadioGroup*>(&node), "RadioGroup"}, {dynamic_cast<const RadioButton*>(&node), "RadioButton"}, {dynamic_cast<const NumericStepper*>(&node), "NumericStepper"}, {dynamic_cast<const TextField*>(&node), "TextField"}, {dynamic_cast<const Menu*>(&node), "Menu"}, {dynamic_cast<const MenuItem*>(&node), "MenuItem"}, {dynamic_cast<const MenuSeparator*>(&node), "MenuSeparator"},
        };
        // the first match wins, because the widget types above are disjoint classes (§8)
        for (const std::pair<const UiNode*, std::string_view>& element : elements) {
            if (element.first != nullptr)
                return element.second;
        }
        // a node outside the closed set has no element, which a caller treats as unnameable (§8)
        return std::string_view{};
    }
} // namespace albor::devrt
