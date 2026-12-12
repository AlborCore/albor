#include "albor/compiler/codegen/codegen.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "albor/compiler/ast.h"
#include "albor/compiler/naming.h"
#include "albor/compiler/value_type.h"
#include "albor/core/file_bytes.h"

namespace albor::compiler
{
    namespace
    {
        // spell a path in generated text as utf-8, because a windows narrow conversion depends on the code page (§14.2)
        std::string text_of_path(const std::filesystem::path& path) {
            // the generic spelling is stable across hosts, which is what a generated comment needs (§14.2)
            const std::u8string utf8 = path.generic_u8string();
            // the bytes become a narrow string, because a generated file is utf-8 (§14.2)
            return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        }

        // a number of bytes into a source file, which is what a span end points at
        bool ends_with(std::string_view text, std::string_view suffix) {
            // a suffix longer than the text cannot match, so the comparison is skipped (§11.3)
            if (suffix.size() > text.size())
                return false;
            // the tail of the text is compared, because that is what the suffix covers (§11.3)
            return text.substr(text.size() - suffix.size()) == suffix;
        }

        // the reserved C++ names a generated accessor may not shadow, which receive an underscore (§14.1)
        const std::unordered_set<std::string>& reserved_names() {
            // the set is built once, because the reserved list is a fixed corpus (§14.1)
            static const std::unordered_set<std::string> names{"alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept", "const", "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq", "parent", "children", "child_count", "child_at", "add_child", "insert_child", "remove_child", "measure", "arrange", "render", "hit_test", "dispatch_event", "bounds", "measured_size", "invalidate", "invalidate_layout", "render_dirty", "layout_dirty", "clear_dirty", "visible", "set_visible", "set_invalidation_handler", "identity", "set_explicit_id", "set_node_id", "visit", "engine", "property_base", "property_count", "preferred_size", "background"};

            return names;
        }

        // pick a C++ name for a written identifier, which appends an underscore when it clashes (§14.1)
        std::string sanitize(std::string_view name) {
            // the name is copied, because the clash check may need to grow it (§14.1)
            std::string out(name);
            // a reserved name appends the underscore, which keeps the facade unambiguous (§14.1)
            if (reserved_names().contains(out))
                out += '_';
            return out;
        }

        // reserve a generated declaration name, appending underscores until it is unique in its component (§14.1)
        std::string unique_name(std::string_view name, std::unordered_set<std::string>& used) {
            // the sanitised spelling is the starting point, because a reserved word cannot stand alone (§14.1)
            std::string out = sanitize(name);
            // every earlier declaration keeps its name, so a colliding twin grows until it is distinct (§14.1)
            while (used.contains(out))
                out += '_';
            // the chosen name joins the set, so a later declaration grows past it (§14.1)
            used.insert(out);
            return out;
        }

        // the generated C++ names of one component's declarations, which its facade and its importers share (§14.1)
        struct DeclarationNames
        {
            // the property names, which the accessors and the members carry (§14.1)
            std::unordered_map<std::string, std::string> properties;

            // the signal names, which the slots and the handlers carry (§14.1)
            std::unordered_map<std::string, std::string> signals;

            // every spelling already taken, which a common property fallback must also avoid (§14.1)
            std::unordered_set<std::string> used;
        };

        // map the declared property and signal names onto the C++ names their facade declares (§14.1)
        DeclarationNames declaration_names(const std::vector<CheckedProperty>& properties, const std::vector<CheckedSignal>& signals) {
            // the names are collected in declaration order, which is what makes the mapping deterministic (§14.1)
            DeclarationNames names;
            // each property takes the first free spelling of its name (§14.1)
            for (const CheckedProperty& property : properties)
                names.properties[property.name] = unique_name(property.name, names.used);
            // each signal takes the first free spelling after the properties (§14.1)
            for (const CheckedSignal& signal : signals)
                names.signals[signal.name] = unique_name(signal.name, names.used);
            return names;
        }

        // the generated C++ names of one unit's file-level declarations, which its functions and values share (§11.1)
        struct FileLevelNames
        {
            // the function names, which the declarations and their calls carry (§11.1)
            std::unordered_map<std::string, std::string> functions;

            // the global names, which the static definitions and their reads carry (§11.1)
            std::unordered_map<std::string, std::string> globals;

            // the parameter names of each function, in declaration order and aligned with the function list (§11.1)
            std::vector<std::vector<std::string>> parameters;
        };

        // map the file-level declarations onto the C++ names their generated unit declares (§11.1)
        FileLevelNames file_level_names(const std::vector<CheckedFunction>* functions, const std::vector<CheckedGlobal>* globals) {
            // the names are collected in emission order, which is what makes the mapping deterministic (§11.1)
            FileLevelNames names;
            // one set covers functions and globals, because both share the unit's namespace (§11.1)
            std::unordered_set<std::string> used;
            // each function takes the first free spelling of its name (§11.1)
            if (functions != nullptr)
                for (const CheckedFunction& function : *functions) {
                    // the function joins the shared set before its parameters are named (§11.1)
                    names.functions[function.name] = unique_name(function.name, used);
                    // the parameters are uniqued within this signature, because they shadow only its body (§11.1)
                    std::unordered_set<std::string> parameter_used;
                    // the generated names are kept in declaration order, which the signature emits (§11.1)
                    std::vector<std::string> parameters;
                    parameters.reserve(function.parameters.size());
                    // each parameter takes the first free spelling of its written name (§11.1)
                    for (const std::pair<std::string, ValueType>& parameter : function.parameters)
                        parameters.push_back(unique_name(parameter.first, parameter_used));
                    // the signature's names join the function list in the same order (§11.1)
                    names.parameters.push_back(std::move(parameters));
                }
            // each global takes the first free spelling after the functions (§11.1)
            if (globals != nullptr)
                for (const CheckedGlobal& global : *globals)
                    names.globals[global.name] = unique_name(global.name, used);
            return names;
        }

        // render a colour as the constructor call, which scales the channels into the unit range (§11.3)
        std::string shortest_float(double value) {
            // the buffer is generous, because a long exponent still fits with room (§11.3)
            char buffer[64];
            // the precision grows until the text reads back to the value, which is the shortest round trip (§11.3)
            for (int precision = 1; precision <= 9; precision++) {
                // the text is rendered at the tested precision (§11.3)
                std::snprintf(buffer, sizeof(buffer), "%.*g", precision, value);
                // a precision that reads back to the value is the one kept (§11.3)
                if (std::strtod(buffer, nullptr) == value)
                    break;
            }
            // the rendered text is finished below, so a copy is taken (§11.3)
            std::string text(buffer);
            // a float literal needs a dot or an exponent, which a whole number does not carry (§11.3)
            if (text.find('.') == std::string::npos && text.find('e') == std::string::npos && text.find('E') == std::string::npos)
                text += ".0";
            // the f suffix makes it a float literal, which is what the api takes (§11.3)
            text += "f";
            return text;
        }

        // read one hex digit as its value, which a channel pair assembles from (§11.3)
        unsigned int nibble(char digit) {
            // a decimal digit carries its own value (§11.3)
            if (digit >= '0' && digit <= '9')
                return static_cast<unsigned int>(digit - '0');
            // a letter carries the value the alphabet gives it, which the caller has already lowered (§11.3)
            return static_cast<unsigned int>(digit - 'a' + 10);
        }

        // read one pair of hex digits as a byte, which is one colour channel (§11.3)
        unsigned int hex_pair(char high, char low) {
            // the value is assembled from the two nibbles (§11.3)
            return nibble(static_cast<char>(std::tolower(static_cast<unsigned char>(high)))) * 16 + nibble(static_cast<char>(std::tolower(static_cast<unsigned char>(low))));
        }

        // read a numeric literal spelling into its value, which handles the hex float form (§11.3)
        double parse_number(std::string_view text) {
            // a hexadecimal spelling is parsed in base sixteen, because the literal says so (§11.3)
            if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
                // the integer and fractional parts accumulate in base sixteen (§11.3)
                double value = 0.0;
                // the fraction denominator grows by sixteen, because each digit is a negative power (§11.3)
                double scale = 16.0;
                // whether the scan is on the fractional side, which follows the dot (§11.3)
                bool fractional = false;
                // the digits of the literal are walked, because the whole is read by hand (§11.3)
                for (std::size_t index = 2; index < text.size(); index++) {
                    // the dot moves the scan to the fractional side (§11.3)
                    if (text[index] == '.') {
                        fractional = true;
                        continue;
                    }
                    // the digit value is resolved through its code point (§11.3)
                    const double digit_value = static_cast<double>(nibble(static_cast<char>(std::tolower(static_cast<unsigned char>(text[index])))));
                    // an integer digit multiplies the accumulator, which places it (§11.3)
                    if (!fractional)
                        value = value * 16.0 + digit_value;
                    // a fractional digit divides, which places it after the dot (§11.3)
                    else {
                        value += digit_value / scale;
                        scale *= 16.0;
                    }
                }
                return value;
            }
            // a decimal spelling parses through the runtime, which reads the exponent too (§11.3)
            return std::strtod(std::string(text).c_str(), nullptr);
        }

        // render a decoded string as a std::string constructor, which the codegen emits everywhere (§11.3)
        std::string emit_string_literal(std::string_view text) {
            // the result starts with the constructor, because a binding target is a std::string (§11.3)
            std::string out = "std::string(\"";
            // the raw bytes are escaped, because control and quote characters cannot be written bare (§11.3)
            for (const char byte : text) {
                // a backslash doubles, which keeps the C++ string identical (§11.3)
                if (byte == '\\') {
                    out += "\\\\";
                    continue;
                }
                // a quote escapes, so it does not close the literal (§11.3)
                if (byte == '"') {
                    out += "\\\"";
                    continue;
                }
                // a newline is written escaped, which keeps the generated file on one line (§11.3)
                if (byte == '\n') {
                    out += "\\n";
                    continue;
                }
                // a tab is written escaped, which keeps the generated file printable (§11.3)
                if (byte == '\t') {
                    out += "\\t";
                    continue;
                }
                // a non printable byte is written as hex, because it has no visible form (§11.3)
                if (static_cast<unsigned char>(byte) < 0x20) {
                    char hex[8];
                    std::snprintf(hex, sizeof(hex), "\\x%02X", static_cast<unsigned char>(byte));
                    out += hex;
                    continue;
                }
                // every other byte is copied as written, which is what utf8 needs (§11.3)
                out += byte;
            }
            // the constructor closes, which completes the literal (§11.3)
            out += "\")";
            return out;
        }

        // render a colour literal as a constructor call, which scales the channels into the unit range (§11.3)
        std::string emit_color_literal(std::string_view digits) {
            // each two digit pair is one channel, which is read in hex (§11.3)
            const unsigned int red = hex_pair(digits[0], digits[1]);
            // the second channel follows the first, which is the written order (§11.3)
            const unsigned int green = hex_pair(digits[2], digits[3]);
            // the third channel follows the second, which is the written order (§11.3)
            const unsigned int blue = hex_pair(digits[4], digits[5]);
            // an eight digit spelling carries an alpha channel, which the short form does not (§11.3)
            if (digits.size() == 8) {
                // the alpha is the fourth pair, which sits at the end (§11.3)
                const unsigned int alpha = hex_pair(digits[6], digits[7]);
                // the long form calls rgba with all four channels (§11.3)
                return "Color::rgba(" + shortest_float(red / 255.0) + ", " + shortest_float(green / 255.0) + ", " + shortest_float(blue / 255.0) + ", " + shortest_float(alpha / 255.0) + ")";
            }
            // the short form calls rgb with the three opaque channels (§11.3)
            return "Color::rgb(" + shortest_float(red / 255.0) + ", " + shortest_float(green / 255.0) + ", " + shortest_float(blue / 255.0) + ")";
        }

        // the C++ name of a checked type, which decides what the generated code takes and returns (§11.3)
        std::string cpp_type(const ValueType& type) {
            // each scalar kind maps to one C++ type, which is what the framework uses (§11.3)
            switch (type.kind()) {
            case TypeKind::Bool:
                return "bool";
            case TypeKind::Int:
                return "int";
            case TypeKind::Float:
                return "float";
            case TypeKind::Length:
                return "float";
            case TypeKind::String:
                return "std::string";
            case TypeKind::Color:
                return "Color";
            case TypeKind::Image:
                // an image crosses as the immutable handle the render path retains (§6.4, AD-06)
                return "std::shared_ptr<const ImageResource>";
            case TypeKind::Align:
                // the language spells alignment as the framework enumeration, which the generated code names (§11.3)
                return "Align";
            case TypeKind::Scrollbar:
                // the policy set renders as the enumeration the viewport takes, which names itself (§11.3, §8)
                return "ScrollbarVisibility";
            case TypeKind::FontWeight:
                // the weight set renders as the framework enumeration the engine takes, which names itself (§11.3, §9.1)
                return "FontWeight";
            case TypeKind::Command:
                // a command reaches the generated body as a borrowed pointer, which the widget binds to (§18.1, AD-15)
                return "Command*";
            case TypeKind::Vector:
                // a collection becomes the standard vector over its element, which recurses into a nested one (§8.1)
                return "std::vector<" + cpp_type(type.element()) + ">";
            case TypeKind::Native:
                // a record and a data type are both spelled by the name the manifest declared (§11.2, AD-17)
                return type.native_name();
            case TypeKind::Snapshot:
                // a snapshot crosses as the shared pointer its element is, which never copies the record (§10.5, §13.2)
                return "std::shared_ptr<const " + cpp_type(type.element()) + ">";
            case TypeKind::Error:
                return "std::string";
            default:
                // a shape the generator refused cannot reach here, which the validation blocks first (§11.3)
                return "std::string";
            }
        }

        // report whether a type carries a collection at any depth, which decides whether the header is needed (§8.1)
        bool carries_vector(const ValueType& type) {
            // a collection carries one at its own depth, and its element is where a nested one hides (§8.1)
            if (type.is(TypeKind::Vector))
                return true;
            // a parameter form other than a collection has no element to look inside (§11.1)
            if (type.kind() != TypeKind::Snapshot)
                return false;
            // the element is walked, because a snapshot may carry a collection of any depth (§8.1)
            return carries_vector(type.element());
        }

        // build a path from the utf-8 bytes a ui literal carries, which a windows code page does not decode (§6.4)
        std::filesystem::path path_from_utf8(const std::string& text) {
            // the u8 spelling is what makes the conversion locale independent (§6.4)
            return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
        }

        // report whether a type carries an image at any depth, which decides whether the handle header is needed (§6.4)
        bool carries_image(const ValueType& type) {
            // an image is carried at its own depth, and its element is where a nested one hides (§6.4)
            if (type.is(TypeKind::Image))
                return true;
            // only a collection can carry another type, because a snapshot refuses a scalar element (§11.1)
            if (type.kind() != TypeKind::Vector)
                return false;
            // the element is walked, because a collection may carry a collection of any depth (§8.1)
            return carries_image(type.element());
        }

        // one embedded asset the generator read, which the generated accessor registers (§6.4)
        struct AssetEntry
        {
            // the resolved source path, which names the asset in the generated comment (§6.4)
            std::filesystem::path path;

            // the encoded png bytes, which the generated array carries into the binary (§6.4)
            std::vector<std::uint8_t> bytes;
        };

        // the embedded assets one source file names, which every component of the file shares (§6.4)
        class AssetTable
        {
        public:
            // build the table over the source file, whose directory resolves every relative path (§6.4)
            AssetTable(std::filesystem::path source, DiagnosticList& diagnostics) :
                m_source(std::move(source)), m_diagnostics(diagnostics) {
                // the stem names both generated units, which the build rule names as outputs (§14.2)
                m_stem = snake_case(m_source.stem().string());
                // the namespace keeps each source file's accessors apart in one target (§6.4)
                m_namespace = asset_identifier(m_stem) + "_assets";
                // the header is what every component of the source includes (§6.4)
                m_header = m_stem + "_assets.h";
            }

            // report whether the source path is known, which an embedded asset requires (§6.4)
            [[nodiscard]] bool has_source() const { return !m_source.empty(); }

            // hand out the generated header name, which a component source includes (§6.4)
            [[nodiscard]] const std::string& header_name() const { return m_header; }

            // hand out the call that registers and returns one asset, which a binding emits (§6.4)
            std::string accessor(const ImageExpression& image) {
                // a source path is what makes a relative asset resolvable, so its absence blocks (§6.4)
                if (m_source.empty()) {
                    // the problem is reported once, because every reference has the same cause (§6.4)
                    if (!m_source_reported) {
                        // the diagnostic points at the macro, which is what the author can move (§6.4)
                        m_diagnostics.add(Diagnostic::Severity::Error, image.span, "E0505", "an embedded image needs the source file path, which the driver did not provide");
                        // the flag keeps a second reference from repeating the complaint (§6.4)
                        m_source_reported = true;
                    }
                    // the null handle keeps the emitted expression well formed while the output is blocked (§11.3)
                    return "nullptr";
                }
                // an empty path or one with a line break cannot name a file the generated source can carry (§6.4)
                if (image.path.empty() || image.path.find_first_of("\r\n") != std::string::npos) {
                    // a path is reported once per spelling, because a second reference has the same cause (§6.4)
                    if (m_failed.insert("path:" + image.path).second) {
                        // the diagnostic points at the macro, which is what the author must fix (§6.4)
                        m_diagnostics.add(Diagnostic::Severity::Error, image.span, "E0508", "an embedded image needs a non-empty path with no line break");
                    }
                    // the null handle keeps the emitted expression well formed while the output is blocked (§11.3)
                    return "nullptr";
                }
                // the path is resolved against the .ui file, because a build runs from any directory (§6.4)
                const std::filesystem::path resolved = (m_source.parent_path() / path_from_utf8(image.path)).lexically_normal();
                // the normalized path is the identity, so two spellings of one file share one accessor (§6.4)
                const std::u8string encoded_key = resolved.generic_u8string();
                // the bytes are kept as they stand, because the identity is the utf-8 spelling a depfile carries (§6.4)
                const std::string key(reinterpret_cast<const char*>(encoded_key.data()), encoded_key.size());
                // an asset already read is reused, because one file must not be embedded twice (§6.4)
                if (const auto found = m_accessors.find(key); found != m_accessors.end())
                    return found->second;
                // a path that already failed is refused without re-reading the file or repeating the problem (§6.4)
                if (m_failed.contains("file:" + key))
                    return "nullptr";
                // the bytes are read whole, because the generated unit carries the encoded png (§6.4)
                std::vector<std::uint8_t> bytes = core::read_regular_file(resolved).value_or(std::vector<std::uint8_t>());
                // a missing or empty file has no image to embed, so it blocks the output (§6.4)
                if (bytes.empty()) {
                    // the path is marked failed, so a second reference does not repeat the complaint (§6.4)
                    m_failed.insert("file:" + key);
                    // the diagnostic names the authored path, which is what a reader can locate (§6.4)
                    m_diagnostics.add(Diagnostic::Severity::Error, image.span, "E0506", "cannot read embedded image '" + image.path + "'");
                    // the null handle keeps the emitted expression well formed while the output is blocked (§11.3)
                    return "nullptr";
                }
                // the compiler embeds only a png, because that is the format the registry decodes (§6.4)
                if (!has_png_signature(bytes)) {
                    // the path is marked failed, so a second reference does not repeat the complaint (§6.4)
                    m_failed.insert("file:" + key);
                    // the diagnostic names the authored path, which is what a reader can locate (§6.4)
                    m_diagnostics.add(Diagnostic::Severity::Error, image.span, "E0507", "embedded image '" + image.path + "' is not a PNG");
                    // the null handle keeps the emitted expression well formed while the output is blocked (§11.3)
                    return "nullptr";
                }
                // the accessor index is the position of the asset in the generated array table (§6.4)
                const std::size_t index = m_assets.size();
                // the bytes join the table, which the generated source emits in this order (§6.4)
                m_assets.push_back(AssetEntry{.path = resolved, .bytes = std::move(bytes)});
                // the resolved path joins the dependency list, which the driver writes into the depfile (§14.2)
                m_paths.push_back(resolved);
                // the accessor call is cached, so every reference emits the same call (§6.4)
                const std::string call = m_namespace + "::image_" + std::to_string(index) + "()";
                // the call is stored under the normalized path, which the next reference finds (§6.4)
                m_accessors.emplace(key, call);
                // the call is what the binding emits (§6.4)
                return call;
            }

            // hand out the files to read, which the build rule names as dependencies (§14.2)
            [[nodiscard]] const std::vector<std::filesystem::path>& paths() const { return m_paths; }

            // emit the per-source header and unit, which carry every accessor and its bytes (§6.4)
            [[nodiscard]] std::vector<GeneratedFile> files() const {
                // the provenance names the source file, which is what a reader can locate (§14.2)
                const std::string provenance = "// generated from " + text_of_path(m_source.filename()) + ", do not edit (§14, AD-03a)";
                // the header opens with its provenance and guard (§14.1)
                std::string header = provenance + "\n#pragma once\n";
                // the source opens with its provenance and includes its own header first (§14.1)
                std::string source = provenance + "\n\n#include \"" + m_header + "\"\n";
                // a source with no image still emits an empty pair, because the build names both outputs (§14.2)
                if (!m_assets.empty()) {
                    // the accessor signature needs the owning pointer and the handle definition (§6.4)
                    header += "\n#include <memory>\n\n#include \"albor/render/image_resource.h\"\n";
                    // the accessors live under the framework namespace and the source's own nested name (§6.4)
                    header += "\nnamespace albor\n{\n    namespace " + m_namespace + "\n    {\n";
                    // each asset declares one accessor, which the component sources call (§6.4)
                    for (std::size_t index = 0; index < m_assets.size(); index++) {
                        // the comment names the file and its index, which is what a reader can locate (§6.4)
                        header += "        // hand out the embedded image " + text_of_path(m_assets[index].path.filename()) + ", which is decoded once (§6.4)\n";
                        // the accessor returns the immutable handle the render path retains (§6.4, AD-06)
                        header += "        [[nodiscard]] std::shared_ptr<const ImageResource> image_" + std::to_string(index) + "();\n";
                    }
                    // the namespace closes after the declarations (§6.4)
                    header += "    } // namespace " + m_namespace + "\n} // namespace albor\n";
                    // the source needs the byte type and the vector that carries the bytes (§6.4)
                    source += "\n#include <cstdint>\n#include <vector>\n\n#include \"albor/resources/embedded_image.h\"\n";
                    // the accessors live under the same namespaces as their declarations (§6.4)
                    source += "\nnamespace albor\n{\n    namespace " + m_namespace + "\n    {\n";
                    // each asset emits its bytes and the accessor that registers them (§6.4)
                    for (std::size_t index = 0; index < m_assets.size(); index++) {
                        // the comment names the source file the bytes came from (§6.4)
                        source += "        // the encoded bytes of " + text_of_path(m_assets[index].path.filename()) + " (§6.4)\n";
                        // the array is constant, because the bytes never change after generation (§6.4)
                        source += "        constexpr std::uint8_t IMAGE_" + std::to_string(index) + "[] = {";
                        // each byte is emitted in hex, with a bounded line length for readability (§6.4)
                        for (std::size_t byte = 0; byte < m_assets[index].bytes.size(); byte++) {
                            // a new line starts every twelve bytes, which keeps the generated unit readable (§6.4)
                            if (byte % 12 == 0)
                                source += "\n            ";
                            // the byte is formatted as a fixed width hex literal (§6.4)
                            char formatted[8];
                            // the formatting is bounded by the buffer, and two hex digits are all a byte needs (§6.4)
                            std::snprintf(formatted, sizeof formatted, "0x%02X, ", static_cast<unsigned int>(m_assets[index].bytes[byte]));
                            // the literal joins the array (§6.4)
                            source += formatted;
                        }
                        // the array closes, which ends the byte table (§6.4)
                        source += "\n        };\n\n";
                        // the accessor registers the bytes on first use, which keeps startup free of image work (§6.4)
                        source += "        std::shared_ptr<const ImageResource> image_" + std::to_string(index) + "() {\n";
                        // the function local static is the one registration per asset and process (§6.4)
                        source += "            // the function local static registers the encoded bytes once, on first use (§6.4)\n";
                        source += "            static const std::shared_ptr<const ImageResource> image = resources::ImageRegistry::register_image(resources::EmbeddedImage{.bytes = std::vector<std::uint8_t>(IMAGE_" + std::to_string(index) + ", IMAGE_" + std::to_string(index) + " + sizeof IMAGE_" + std::to_string(index) + ")});\n";
                        // the retained handle is handed out, which the binding stores in its property (§6.4)
                        source += "            return image;\n        }\n";
                    }
                    // the namespace closes after the definitions (§6.4)
                    source += "    } // namespace " + m_namespace + "\n} // namespace albor\n";
                }
                // the pair is returned in build order, header first (§14.2)
                return {GeneratedFile{.path = m_header, .content = std::move(header)}, GeneratedFile{.path = m_stem + "_assets.cpp", .content = std::move(source)}};
            }

        private:
            // turn the source stem into a namespace identifier, because a file name may carry a dash (§6.4)
            static std::string asset_identifier(std::string_view stem) {
                // the identifier accumulates one byte at a time (§6.4)
                std::string out;
                // each word character is kept, because the stem is usually already an identifier (§6.4)
                for (const char byte : stem) {
                    // an ascii letter or digit is part of the identifier, because a c++ name is locale independent (§6.4)
                    const bool alphanumeric = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9');
                    // an alphanumeric byte is kept as written (§6.4)
                    if (alphanumeric) {
                        out += byte;
                        continue;
                    }
                    // a separator joins the words once, but never opens the identifier or doubles (§6.4)
                    if (!out.empty() && out.back() != '_')
                        out += '_';
                }
                // a trailing separator carries no word, so it is dropped before the suffix (§6.4)
                if (!out.empty() && out.back() == '_')
                    out.pop_back();
                // a stem with no usable character still needs a name, because the generated pair always exists (§14.2)
                if (out.empty())
                    out = "image";
                // a leading digit is not an identifier start, so a neutral word is prefixed (§6.4)
                if (out.front() >= '0' && out.front() <= '9')
                    out.insert(0, "assets_");
                // the identifier is ready, and the caller appends the suffix that marks an asset namespace (§6.4)
                return out;
            }

            // report whether the bytes open with the png signature, which is the format the registry decodes (§6.4)
            static bool has_png_signature(const std::vector<std::uint8_t>& bytes) {
                // the eight byte signature is the fixed lead of every png (§6.4)
                constexpr std::uint8_t SIGNATURE[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
                // a file shorter than the signature cannot be a png (§6.4)
                if (bytes.size() < sizeof SIGNATURE)
                    return false;
                // every signature byte must match, because a truncated or foreign file is refused (§6.4)
                return std::equal(std::begin(SIGNATURE), std::end(SIGNATURE), bytes.begin());
            }

            // the source file whose directory resolves the assets (§6.4)
            std::filesystem::path m_source;

            // the problems the table reports, which the caller owns (§6.4)
            DiagnosticList& m_diagnostics;

            // the asset file stem, which names the generated pair (§14.2)
            std::string m_stem;

            // the namespace the generated accessors live in (§6.4)
            std::string m_namespace;

            // the generated header name, which a component source includes (§6.4)
            std::string m_header;

            // the assets in first reference order, which fixes the accessor indices (§6.4)
            std::vector<AssetEntry> m_assets;

            // the resolved dependencies, which the driver writes into the depfile (§14.2)
            std::vector<std::filesystem::path> m_paths;

            // the accessor call for each normalized path, which deduplicates the embedded bytes (§6.4)
            std::unordered_map<std::string, std::string> m_accessors;

            // the paths or spellings that already failed, so one mistake is reported once (§6.4)
            std::unordered_set<std::string> m_failed;

            // whether the missing source path has been reported, which is one problem per table (§6.4)
            bool m_source_reported = false;
        };

        // the C++ spelling a read accessor returns, which is a reference for a large value and a copy otherwise (§14.1)
        std::string read_return_type(const ValueType& type) {
            // a string and a collection are both large enough that a copy on every read would be a cost (§14.1)
            if (type.is(TypeKind::String) || type.is(TypeKind::Vector))
                return "const " + cpp_type(type) + "&";
            // every other value is cheap enough to return by value, which keeps the signature simple (§14.1)
            return cpp_type(type);
        }

        // the kind of the target a property name maps to, which is the source of the C++ setter (§11.3)
        struct WidgetInfo
        {
            // the header that declares the class, which the generated file includes (§11.3)
            std::string header;

            // the C++ class the generated code constructs, which is unqualified in the framework (§11.3)
            std::string class_name;

            // whether constructing the class needs the binding engine (§11.3)
            bool needs_engine = false;

            // whether constructing the class needs the text engine (§11.3)
            bool needs_text_engine = false;
        };

        // the builtin element set, which is what the codegen can construct (§11.3)
        const std::map<std::string_view, WidgetInfo>& widget_info() {
            // the table is built once, because the builtin set is closed (§11.3)
            static const std::map<std::string_view, WidgetInfo> table{
                {"Column", {.header = "albor/layout/column_layout.h", .class_name = "ColumnLayout", .needs_engine = false, .needs_text_engine = false}},
                {"Row", {.header = "albor/layout/row_layout.h", .class_name = "RowLayout", .needs_engine = false, .needs_text_engine = false}},
                {"Padding", {.header = "albor/layout/padding_layout.h", .class_name = "PaddingLayout", .needs_engine = false, .needs_text_engine = false}},
                {"SizedBox", {.header = "albor/layout/sized_box_layout.h", .class_name = "SizedBoxLayout", .needs_engine = false, .needs_text_engine = false}},
                {"Stack", {.header = "albor/layout/stack_layout.h", .class_name = "StackLayout", .needs_engine = false, .needs_text_engine = false}},
                {"Grid", {.header = "albor/layout/grid_layout.h", .class_name = "GridLayout", .needs_engine = false, .needs_text_engine = false}},
                {"Panel", {.header = "albor/widgets/panel.h", .class_name = "Panel", .needs_engine = true, .needs_text_engine = false}},
                {"Card", {.header = "albor/widgets/panel.h", .class_name = "Panel", .needs_engine = true, .needs_text_engine = false}},
                {"Label", {.header = "albor/widgets/label.h", .class_name = "Label", .needs_engine = true, .needs_text_engine = true}},
                {"Button", {.header = "albor/widgets/button.h", .class_name = "Button", .needs_engine = true, .needs_text_engine = true}},
                {"Slider", {.header = "albor/widgets/slider.h", .class_name = "Slider", .needs_engine = true, .needs_text_engine = false}},
                {"ProgressBar", {.header = "albor/widgets/progress_bar.h", .class_name = "ProgressBar", .needs_engine = true, .needs_text_engine = false}},
                {"CheckBox", {.header = "albor/widgets/checkbox.h", .class_name = "CheckBox", .needs_engine = true, .needs_text_engine = false}},
                {"Canvas", {.header = "albor/widgets/canvas.h", .class_name = "Canvas", .needs_engine = true, .needs_text_engine = true}},
                {"Menu", {.header = "albor/widgets/menu.h", .class_name = "Menu", .needs_engine = true, .needs_text_engine = true}},
                {"MenuItem", {.header = "albor/widgets/menu_item.h", .class_name = "MenuItem", .needs_engine = true, .needs_text_engine = true}},
                {"MenuSeparator", {.header = "albor/widgets/menu.h", .class_name = "MenuSeparator", .needs_engine = true, .needs_text_engine = false}},
                {"MenuBar", {.header = "albor/widgets/menu_bar.h", .class_name = "MenuBar", .needs_engine = true, .needs_text_engine = false}},
                {"ToolBar", {.header = "albor/widgets/tool_bar.h", .class_name = "ToolBar", .needs_engine = true, .needs_text_engine = false}},
                {"Image", {.header = "albor/widgets/image.h", .class_name = "Image", .needs_engine = true, .needs_text_engine = false}},
                {"ScrollView", {.header = "albor/widgets/scroll_view.h", .class_name = "ScrollView", .needs_engine = true, .needs_text_engine = false}},
                {"ListBox", {.header = "albor/widgets/list_box.h", .class_name = "ListBox", .needs_engine = true, .needs_text_engine = false}},
                {"ComboBox", {.header = "albor/widgets/combo_box.h", .class_name = "ComboBox", .needs_engine = true, .needs_text_engine = true}},
                {"TabView", {.header = "albor/widgets/tab_view.h", .class_name = "TabView", .needs_engine = true, .needs_text_engine = false}},
                {"Tab", {.header = "albor/widgets/tab_page.h", .class_name = "TabPage", .needs_engine = true, .needs_text_engine = true}},
                {"TabTitle", {.header = "albor/widgets/tab_title.h", .class_name = "TabTitle", .needs_engine = true, .needs_text_engine = false}},
                {"RadioGroup", {.header = "albor/widgets/radio_group.h", .class_name = "RadioGroup", .needs_engine = true, .needs_text_engine = false}},
                {"RadioButton", {.header = "albor/widgets/radio_button.h", .class_name = "RadioButton", .needs_engine = true, .needs_text_engine = true}},
                {"NumericStepper", {.header = "albor/widgets/numeric_stepper.h", .class_name = "NumericStepper", .needs_engine = true, .needs_text_engine = true}},
                {"TextField", {.header = "albor/widgets/text_field.h", .class_name = "TextField", .needs_engine = true, .needs_text_engine = true}},
            };
            return table;
        }

        // the emitter for one component, which produces the facade header and its implementation unit (§11.3)
        class ComponentEmitter
        {
        public:
            // the node slot that has no parent, which is what the root records (§8.1)
            static constexpr std::size_t NO_PARENT = static_cast<std::size_t>(-1);

            // the marker for a node that no conditional guards, which is the ordinary case (§11.1)
            static constexpr std::size_t NO_CONDITIONAL = static_cast<std::size_t>(-1);

            // one tree node in the flat build order, which the emitter records as it walks (§8.1)
            struct NodeSlot
            {
                // the preorder index, which names the member and the locals of the node (§8.1)
                std::size_t index = 0;

                // the checked node being emitted, which carries the assignments and handlers (§8.1)
                const CheckedNode* node = nullptr;

                // the index of the node that owns this one, which is the adoption target (§8.1)
                std::size_t parent = 0;

                // the child positions from the row root, which is how an update reaches this node (§18.1, AD-13)
                std::vector<std::size_t> row_path;

                // the conditional that guards this node, which is NO_CONDITIONAL when none does (§11.1)
                std::size_t conditional = NO_CONDITIONAL;

                // whether this slot is a row body node, whose index is unique among rows rather than the open tree (§18.1)
                bool row_body = false;
            };

            // one repeat and the body it materializes per item, which is what a keyed view owns (§18.1, AD-13)
            struct RepeatSlot
            {
                // the preorder index, which names the view member and the three row functions (§18.1)
                std::size_t index = 0;

                // the repeat node being emitted, which carries the source and the bindings (§8.1)
                const CheckedNode* node = nullptr;

                // the index of the container that holds this repeat, which is where its rows hang (§8.1, §18.1)
                std::size_t parent = 0;

                // the body nodes in preorder, which are the nodes one row is made of (§8.1, §18.1)
                std::vector<NodeSlot> body;

                // the child position the first row takes, which keeps rows where the repeat was written (§18.1)
                std::size_t offset = 0;

                // whether the repeat hangs directly under a viewport, which decides a windowed view (§8.2, AD-13)
                bool virtualized = false;

                // whether the viewport is a list box, which owns the windowed rows under one selection (§8.2, §18.3)
                bool list_host = false;

                // the conditional that guards this repeat, which is NO_CONDITIONAL when it stands in the open tree (§11.1)
                std::size_t parent_conditional = NO_CONDITIONAL;

                // the runtime position the rows take, which a guarded body shifts as its siblings appear (§18.1, §11.1)
                std::string offset_expression;
            };

            // one conditional and the body it materializes while the condition holds, which is a single instance (§11.1)
            struct ConditionalSlot
            {
                // the preorder index, which names the condition member and the three functions (§11.1)
                std::size_t index = 0;

                // the conditional node being emitted, which carries the condition (§11.1)
                const CheckedNode* node = nullptr;

                // the index of the container that holds this conditional, which is where its body hangs (§11.1)
                std::size_t parent = 0;

                // the body nodes in preorder, which are the nodes the body is made of (§11.1)
                std::vector<NodeSlot> body;

                // the runtime index expression, which counts the present earlier siblings the body must follow (§11.1)
                std::string index_expression;

                // the conditional that guards this one, which is NO_CONDITIONAL when it hangs at the top (§11.1)
                std::size_t parent_conditional = NO_CONDITIONAL;
            };

            // build the emitter over the component and the shared problem list (§11.3)
            ComponentEmitter(const CheckedComponent& component, DiagnosticList& diagnostics, const ElementCatalog* catalog, std::vector<std::string> modules, const std::vector<CheckedFunction>* functions, const std::vector<CheckedGlobal>* globals, const std::vector<CheckedComponent>* file_components, const std::vector<ImportedComponent>* imported_components, AssetTable& assets) :
                m_component(component), m_diagnostics(diagnostics), m_class(component.name), m_stem(snake_case(component.name)), m_functions(functions), m_globals(globals), m_catalog(catalog), m_assets(assets), m_modules(std::move(modules)), m_file_components(file_components), m_imported_components(imported_components) {
                // the file-level names are allocated once, which every function and global emission reads (§11.1)
                m_file_names = file_level_names(m_functions, m_globals);
            }

            // generate the two files of the component, which is empty when a problem blocked it (§11.3)
            bool emit();

            // hand out the emitted header, which the caller places under the output directory (§14.2)
            [[nodiscard]] GeneratedFile take_header() { return {.path = m_stem + ".h", .content = std::move(m_header)}; }

            // hand out the emitted implementation, which the caller places under the output directory (§14.2)
            [[nodiscard]] GeneratedFile take_source() { return {.path = m_stem + ".cpp", .content = std::move(m_source)}; }

        private:
            // append one line to the output currently being built, which the emitting methods share (§14.1)
            void line(int depth, std::string_view text) {
                // the indent grows by four spaces per level, which is the tree convention (§14.1)
                m_output->append(static_cast<std::size_t>(depth) * 4, ' ');
                // the text is appended whole, because no generated line ever wraps (§14.1)
                m_output->append(text);
                // every generated line ends with a newline, which is what a source file expects (§14.1)
                m_output->push_back('\n');
            }

            // report every reason the component cannot be generated, which blocks the file (§11.3)
            void validate();

            // walk one node for the blocking conditions, which reports every problem it finds (§11.3)
            void validate_node(const CheckedNode& node);

            // report every construct inside a repeat body that a keyed row cannot reconcile (§11.1, §18.1, AD-13)
            void reject_unsupported_in_body(const CheckedNode& node);

            // reject a type codegen cannot translate, which is a native or a collection type (§11.3)
            void validate_type(const ValueType& type, const SourceSpan& span);

            // walk one expression for physical lengths, which have no runtime density yet (§11.3, AD-27)
            void scan_expression(const Expression& expression);

            // walk one expression for colour use, which decides the paint and print includes (§11.3)
            void scan_color(const Expression& expression);

            // collect the nodes in preorder, which is the order the build function creates them (§8.1)
            void collect(const CheckedNode& node, std::size_t parent, std::size_t conditional = NO_CONDITIONAL);

            // find a declared property by name, which the type walk resolves against (§11.3)
            const CheckedProperty* property_named(std::string_view name) const;

            // find a declared command by name, which an actionable child binds (§18, AD-15)
            const CheckedCommand* command_named(std::string_view name) const;

            // find a module-scoped value by name, which a read outside the properties resolves against (§11.1)
            const CheckedGlobal* global_named(std::string_view name) const;

            // find a file component by name, which an element reference resolves before the builtin table (§11.1)
            [[nodiscard]] const CheckedComponent* component_named(std::string_view element) const;

            // find an imported component by name, which resolves after the file's own components (§11.1)
            [[nodiscard]] const ImportedComponent* imported_component_named(std::string_view element) const;

            // report whether an element is either a file or an imported component (§11.1)
            [[nodiscard]] bool declared_component(std::string_view element) const;

            // the construction metadata of a catalog native, which is absent for every other element (§11.2, AD-17)
            [[nodiscard]] const NativeConstruction* native_construction(std::string_view element) const;

            // the widget info of an element, where a file component contributes beside the builtin set (§11.3)
            [[nodiscard]] WidgetInfo info_of(std::string_view element) const;

            // the setter a property assignment maps to, where a file component names it after its property (§11.3)
            [[nodiscard]] std::string setter_of(std::string_view element, std::string_view property) const;

            // the generated C++ name of a property an element declares, which its facade and its sinks share (§14.1)
            [[nodiscard]] std::string element_property_name(std::string_view element, std::string_view property) const;

            // the generated C++ name of an assignment's target, which its sink and evaluator suffix carry (§13.3)
            [[nodiscard]] std::string assignment_name(const NodeSlot& slot, const CheckedAssignment& assignment) const;

            // the generated C++ name of a signal an element declares, which its facade and its handler share (§14.1)
            [[nodiscard]] std::string element_signal_name(std::string_view element, std::string_view signal) const;

            // the generated C++ name of a property of this component, which a member read or write resolves to (§14.1)
            [[nodiscard]] std::string property_name(std::string_view name) const;

            // the generated C++ name of a signal of this component, which a raised invocation resolves to (§14.1)
            [[nodiscard]] std::string signal_name(std::string_view name) const;

            // the generated C++ name of a command of this component, which a bound child resolves to (§18, AD-15)
            [[nodiscard]] std::string command_name(std::string_view name) const;

            // the callback setter an element signal wires to, where a file component signal names itself (§11.3)
            [[nodiscard]] std::string signal_setter_of(std::string_view element, std::string_view signal) const;

            // the named parameters a signal carries, which a file component signal declares beside its type (§11.3)
            [[nodiscard]] std::vector<std::pair<std::string, std::string>> named_signal_params(std::string_view element, std::string_view signal) const;

            // the typed parameters an element signal raises, which a handler body expression resolves against (§11.3)
            [[nodiscard]] std::vector<std::pair<std::string, ValueType>> signal_parameter_types(std::string_view element, std::string_view signal) const;

            // the signature fragment a handler takes after the context, which the raised parameters decide (§11.3)
            [[nodiscard]] std::string handler_signature(std::string_view element, std::string_view signal) const;

            // the type of a checked expression, which mirrors the checker's own walk (§11.3)
            ValueType type_of(const Expression& expression) const;

            // render the facade header, which is the stable interface of the component (§14.1, AD-03)
            void emit_header();

            // render the implementation unit, which the facade hides behind its header (§14.1, AD-03)
            void emit_source();

            // render the file-level functions this component may call, which a binding then calls (§11.1)
            void emit_functions();

            // render the module-scoped values of the file, which a binding or a handler reads (§11.1)
            void emit_globals();

            // render the body struct, which owns the properties and the widgets (§14.1)
            void emit_body();

            // render the constructor and the destructor, which assemble the body once (§14.1)
            void emit_lifecycle();

            // render the property accessors and the signal slots, which is the public surface (§14.1)
            void emit_accessors();

            // render the body builder, which installs the tree and the bindings (§14.1)
            void emit_build();

            // render one node block of the builder, which creates and configures the node (§14.1)
            void emit_node_block(const NodeSlot& slot);

            // collect the rows of every context menu, which carry the handlers the .cpp emits (§8.3)
            void collect_context_menu_slots();

            // collect the rows of one declaration, which is attached to its field rather than laid out (§8.3)
            void collect_context_menu(const CheckedNode& declaration, bool row_body);

            // render the builder a field installs for its declaration, which runs at open time (§8.3)
            void emit_context_menu_builder(const NodeSlot& slot, const std::string& object, int indent);

            // render one declaration body, which turns the current component state into menu rows (§8.3)
            void emit_context_menu(const CheckedNode& declaration, const std::string& access, const std::string& object, int indent);

            // render one menu row, which carries its label, command and local action (§8.3)
            void emit_menu_item(const CheckedNode& item, const std::string& object, int indent);

            // render one menu rule, which carries no action (§8.3)
            void emit_menu_separator(const CheckedNode& separator, int indent);

            // find the assignment a menu declaration wrote, which is null when it kept the default (§8.3)
            [[nodiscard]] const CheckedAssignment* context_assignment(const CheckedNode& node, std::string_view name) const;

            // render the visibility condition of the custom rows, which gates the generated separator (§8.3)
            std::string context_rows_visible(const CheckedNode& declaration);

            // scan and validate one declaration, which never becomes a layout node (§8.3)
            void validate_context_menu(const CheckedNode& declaration);

            // render the evaluators of the bound assignments, which the sinks run (§13.3)
            void emit_evaluators();

            // render the evaluators of the bound defaults, which the properties run (§13.3)
            void emit_computes();

            // render the handlers, which are the written bodies behind the callbacks (§11.3)
            void emit_handlers();

            // the slots that carry handlers, which includes the row bodies a repeat builds (§11.3, §18.1)
            [[nodiscard]] std::vector<const NodeSlot*> handler_slots() const;

            // the generated name of a handler, which a row body distinguishes from an open tree node (§11.3, §18.1)
            [[nodiscard]] std::string handler_name(const NodeSlot& slot, std::string_view signal) const;

            // the lambda that wires one handler, which adapts the raised arguments to the written body (§11.3)
            [[nodiscard]] std::string handler_lambda(const NodeSlot& slot, const CheckedHandler& handler, std::string_view capture) const;

            // emit the drawing bodies a canvas wrote, which the builder wires to set_draw (§6.4)
            void emit_draw_bodies();

            // render the colour to text helper, which the string conversion needs (§11.3)
            void emit_color_helper();

            // emit the float printing helper, which a readout reaches (§11.3)
            void emit_float_helper();

            // collect the manifest headers the given type needs, which is where a record struct is declared (§11.2, AD-17)
            void collect_record_headers(const ValueType& type);

            // walk the body of a repeat into its own list, recording how a node is reached from the root (§18.1, AD-13)
            void collect_body(const CheckedNode& node, std::size_t parent, std::vector<NodeSlot>& out, std::vector<std::size_t> path);

            // emit the body members a repeat needs, which is the view and the three row functions (§18.1, AD-13)
            void emit_repeat_members();

            // emit the members a conditional needs: the condition, the root and the presence flag (§11.1)
            void emit_conditional_members();

            // emit the build of one conditional body, which creates the nodes while the condition holds (§11.1)
            void emit_conditional_build(const ConditionalSlot& slot);

            // emit the update of one conditional, which materializes or destroys the body against the condition (§11.1)
            void emit_conditional_update(const ConditionalSlot& slot);

            // emit the condition expression of a conditional, rendered against the given object (§11.1)
            std::string conditional_condition(const ConditionalSlot& slot, const std::string& object);

            // the dependencies a conditional body reads, which joins the condition so any change rebuilds (§11.1)
            std::vector<std::string> conditional_dependencies(const ConditionalSlot& slot);

            // emit the row functions of every repeat, which are appended once the tree is known (§18.1, AD-13)
            void emit_repeat_row_functions_all();

            // give each repeat the child position its first row takes, because rows keep the written place (§18.1)
            void assign_repeat_offsets();

            // give each conditional the child position its body takes, because a body keeps the written place (§11.1)
            void assign_conditional_offsets();

            // render the source a repeat walks, which the evaluator reads (§8.1, §18.1)
            std::string repeat_source_expression(const RepeatSlot& slot);

            // collect the properties a repeat and its rows read, because a change to any of them reconciles (§18.1, AD-13)
            std::vector<std::string> repeat_dependencies(const RepeatSlot& slot);

            // emit the three row functions of one repeat, which build, update and key a row (§18.1, AD-13)
            void emit_repeat_row_functions(const RepeatSlot& slot);

            // emit the construction of one row body node, whose locals belong to the row (§18.1, AD-13)
            void emit_row_node_block(const NodeSlot& slot);

            // emit the rewrite of one row body node, which walks from the row root to reach it (§18.1, AD-13)
            void emit_row_update_block(const NodeSlot& slot);

            // emit the view construction of one repeat, which materializes the rows its source carries (§18.1, AD-13)
            void emit_repeat_materialize(const RepeatSlot& slot);

            // emit the source registration and binding of one repeat, which keeps the rows live (§18.1, AD-13)
            void emit_repeat_binding(const RepeatSlot& slot);

            // emit the view teardown of one repeat, which a guarded body runs when its condition drops (§11.1, §18.1)
            void emit_repeat_teardown(const RepeatSlot& slot);

            // emit the reconcile statement itself, which the builder and the source binding both call (§18.1, AD-13)
            void reconcile(const RepeatSlot& slot);

            // emit the walk that reaches one body node from the row root, which is how an update finds it (§18.1, AD-13)
            void emit_row_walk(const NodeSlot& slot);

            // the C++ type of the repeated item, which is the element of the source collection (§8.1, §18.1)
            std::string item_type(const RepeatSlot& slot) const;

            // the manifest field carrying an item's identity, which is null when the element is not a record (§18.1)
            [[nodiscard]] const RecordFieldType* item_key_field(const RepeatSlot& slot) const;

            // the element type a repeat walks, which is the collection element the checker resolved (§8.1, §18.1)
            [[nodiscard]] ValueType repeat_element_type(const CheckedNode& node) const;

            // the manifest field carrying an item's identity, which is what a row is keyed by (§18.1, AD-13)
            [[nodiscard]] const RecordFieldType* item_key_field_for(const CheckedNode& node) const;

            // render one expression as C++, which the codegen re-emits the written shape (§11.3)
            std::string emit_expression(const Expression& expression);

            // render one record construction in declared field order, which designated initializers require (§11.1)
            std::string emit_record_construction(const RecordConstructionExpression& construction);

            // render one literal, which the value decides (§11.3)
            std::string emit_literal(const LiteralExpression& literal);

            // render one bracketed list as a braced initialiser, whose element type the checker decided (§8.1)
            std::string emit_array(const ArrayExpression& array);

            // render one conversion, which the operand type decides (§11.3)
            std::string emit_conversion(const ConversionExpression& conversion);

            // emit a colour operation, which is a method call on the colour it was given (§6.1)
            std::string emit_call(const CallExpression& call);

            // join the dependency ids as a comma separated list, which a deps array holds (§13.3)
            std::string dep_list(const std::vector<std::string>& dependencies) const;

            // render one binary application, which is parenthesised as written (§11.3)
            std::string emit_binary(const BinaryExpression& binary);

            // render one unary application, which is parenthesised as written (§11.3)
            std::string emit_unary(const UnaryExpression& unary);

            // the component being generated, which the whole output reflects (§11.3)
            const CheckedComponent& m_component;

            // the shared problem list, which reports what blocked the component (§11.3)
            DiagnosticList& m_diagnostics;

            // the generated class name, which is the component name (§11.3)
            std::string m_class;

            // the generated file base, which the two file names share (§11.3)
            std::string m_stem;

            // the output currently being built, which the line helper appends to (§14.1)
            std::string* m_output = nullptr;

            // the assembled header, which the take methods hand out (§14.1)
            std::string m_header;

            // the assembled implementation, which the take methods hand out (§14.1)
            std::string m_source;

            // the tree nodes in build order, which the builder walks once (§8.1)
            std::vector<NodeSlot> m_nodes;

            // the C++ names of the declared properties, keyed by the written names (§14.1)
            std::unordered_map<std::string, std::string> m_property_names;

            // the C++ names of the declared signals, keyed by the written names (§14.1)
            std::unordered_map<std::string, std::string> m_signal_names;

            // the C++ names of the declared commands, keyed by the written names (§18, AD-15)
            std::unordered_map<std::string, std::string> m_command_names;

            // the signal parameters the handler body reads, which are the written and generated name pairs (§11.3)
            std::vector<std::pair<std::string, std::string>> m_signal_parameters;

            // the types of those parameters, which a conversion in the body resolves against as it is scanned (§11.3)
            std::vector<std::pair<std::string, ValueType>> m_signal_parameter_types;

            // the file-level functions the component may call, which a call resolves against (§11.1)
            const std::vector<CheckedFunction>* m_functions = nullptr;

            // the module-scoped values the component reads, which a file-level static then holds (§11.1)
            const std::vector<CheckedGlobal>* m_globals = nullptr;

            // the file-level names, which the generated functions and globals carry (§11.1)
            FileLevelNames m_file_names;

            // the parameters of the function body being emitted, which read the arguments by name and type (§11.1)
            std::vector<std::pair<std::string, ValueType>> m_function_parameters;

            // the generated names of those parameters, keyed by the written names the body reads (§11.1)
            std::unordered_map<std::string, std::string> m_function_parameter_names;

            // whether the body being emitted is a draw block, which is what exposes the canvas extent (§6.4)
            bool m_draw_extent = false;

            // the canvas whose draw body is being emitted, which a text measure reads through (§6.4, §9.1)
            std::size_t m_draw_node_index = 0;

            // the object the generated expressions read through, which is self in the functions (§13.3)
            std::string m_object;

            // whether any node constructs through the engine, which the builder then resolves (§7.2)
            bool m_uses_engine = false;

            // whether a node outside a conditional body constructs through the engine, which the builder resolves (§11.1)
            bool m_build_needs_engine = false;

            // whether any node constructs through the text engine, which the body then stores (§9.1)
            bool m_uses_text_engine = false;

            // whether any emission uses a colour, which decides the headers to include (§11.3)
            bool m_uses_color = false;
            // whether any alignment value reaches the generated units, which the align header follows (§14.1, §8.2)
            bool m_uses_align = false;
            // whether a command reaches the generated facade, which the forward declaration follows (§18.1, AD-15)
            bool m_uses_command = false;

            // whether any property carries a collection, which decides the vector header (§8.1)
            bool m_uses_vector = false;

            // the manifest headers the component needs, which the glue generator wrote from the same source (§11.2, AD-17)
            std::vector<std::string> m_record_headers;

            // the data type names a snapshot carries, which the facade forward-declares instead (§11.2)
            std::vector<std::string> m_data_declarations;

            // the records the file declares in ui, which the header emits rather than includes (§11.1)
            std::vector<const RecordType*> m_ui_structs;

            // the enums the file declares in ui, which the header emits rather than includes (§11.1)
            std::vector<const NamedValueSet*> m_ui_enums;

            // the catalog the records resolve against, which is null when the caller registered none (§11.2, AD-17)
            const ElementCatalog* m_catalog = nullptr;

            // the assets the source file embeds, which every component of the file shares (§6.4)
            AssetTable& m_assets;

            // whether an image reaches the facade, which decides the handle header (§6.4)
            bool m_uses_image = false;

            // the manifest modules the file imported, which name the directories the record headers live in (§11.1, AD-17)
            std::vector<std::string> m_modules;

            // the components the file declares, which an element reference resolves against before the builtin set (§11.1)
            const std::vector<CheckedComponent>* m_file_components = nullptr;

            // the components imported from other ui files, which resolve after the file's own components (§11.1)
            const std::vector<ImportedComponent>* m_imported_components = nullptr;

            // the repeats in preorder, each of which is a keyed view over its source (§18.1, AD-13)
            std::vector<RepeatSlot> m_repeats;

            // the conditionals in preorder, each of which materializes its body while the condition holds (§11.1)
            std::vector<ConditionalSlot> m_conditionals;

            // the next index a body node takes, which keeps row node names unique across repeats (§8.1, §18.1)
            std::size_t m_body_count = 0;

            // the menu rows of every declaration, which carry the handlers the implementation emits (§8.3)
            std::vector<NodeSlot> m_menu_slots;

            // the slot of each menu row, which the builder uses to name its handler (§8.3)
            std::unordered_map<const CheckedNode*, std::size_t> m_menu_slot_of;

            // whether any declaration reaches the unit, which adds the menu headers and the builder code (§8.3)
            bool m_uses_context_menu = false;

            // the name the item is bound to inside a row body, which is what an expression renders as (§11.1, §18.1)
            std::string m_item;

            // the name the index is bound to inside a row body, which is what an expression renders as (§11.1, §18.1)
            std::string m_index;

            // the author name of the item binding, which decides whether a reference is the row parameter (§11.1, §18.1)
            std::string m_repeat_item_name;

            // the author name of the index binding, which decides whether a reference is the row position (§11.1, §18.1)
            std::string m_repeat_index_name;

            // whether the component translated anything, which is why the catalogue header is pulled (§9.2, §11.3)
            bool m_uses_i18n = false;

            // whether any node is a canvas, which adds the geometry header (§11.3)
            bool m_uses_canvas = false;

            // whether a colour needs the text helper, which adds the cstdio header (§11.3)
            bool m_uses_color_helper = false;

            // whether a float renders as text, which the shortest form helper answers (§11.3)
            bool m_uses_float_helper = false;

            // whether the component declares signals, which adds the slot types (§8.3)
            bool m_has_signals = false;

            // whether a blocking condition was reported, which empties the output (§11.3)
            bool m_blocked = false;
        };

        const CheckedComponent* ComponentEmitter::component_named(std::string_view element) const {
            // the file's own components are searched first, because a declared name shadows a builtin one (§11.1)
            if (m_file_components != nullptr)
                for (const CheckedComponent& component : *m_file_components)
                    if (component.name == element)
                        return &component;
            // nothing the file declares goes by that name, so the builtin set decides (§11.1)
            return nullptr;
        }

        const ImportedComponent* ComponentEmitter::imported_component_named(std::string_view element) const {
            // the imported interfaces are searched after the file's own, because a local name shadows an import (§11.1)
            if (m_imported_components != nullptr)
                for (const ImportedComponent& component : *m_imported_components)
                    if (component.name == element)
                        return &component;
            // nothing the file imported goes by that name, so the builtin set decides (§11.1)
            return nullptr;
        }

        bool ComponentEmitter::declared_component(std::string_view element) const {
            // either declaration kind makes the element a generated component, so both are checked (§11.1)
            return component_named(element) != nullptr || imported_component_named(element) != nullptr;
        }

        const NativeConstruction* ComponentEmitter::native_construction(std::string_view element) const {
            // a catalog is needed, because the manifest is the only place a native construction is declared (§11.2, AD-17)
            if (m_catalog == nullptr)
                return nullptr;
            // the catalog records the factory, which is what a manifest component constructs through (§11.2, AD-17)
            return m_catalog->native_construction(element);
        }

        WidgetInfo ComponentEmitter::info_of(std::string_view element) const {
            // a file component constructs through its facade, which takes both engines like a label does (§11.3)
            if (const CheckedComponent* component = component_named(element))
                return {.header = snake_case(component->name) + ".h", .class_name = component->name, .needs_engine = true, .needs_text_engine = true};
            // an imported component constructs through the header its own file generated (§11.3)
            if (const ImportedComponent* component = imported_component_named(element))
                return {.header = component->header, .class_name = component->name, .needs_engine = true, .needs_text_engine = true};
            // a manifest component constructs through the factory its catalog entry names (§11.2, AD-17)
            if (const NativeConstruction* native = native_construction(element))
                return {.header = native->header, .class_name = std::string(element), .needs_engine = true, .needs_text_engine = false};
            // every other element is a builtin, whose header and class the closed set names (§11.3)
            return widget_info().at(element);
        }

        std::string ComponentEmitter::element_property_name(std::string_view element, std::string_view property) const {
            // a file component declares its own spelling, which its facade and its sinks share (§14.1)
            if (const CheckedComponent* component = component_named(element)) {
                // the mapping is computed from the same lists the facade used, so the two stay in step (§14.1)
                const DeclarationNames names = declaration_names(component->properties, component->signals);
                // a declared property keeps its name, while a common one falls through to the base spelling (§8.2)
                const auto found = names.properties.find(std::string(property));
                if (found != names.properties.end())
                    return found->second;
                // a common property takes the first spelling the declarations left free, so its sink stays distinct (§8.2)
                std::unordered_set<std::string> used = names.used;
                return unique_name(property, used);
            }
            // an imported component exposes the spelling its own generated file chose (§14.1)
            if (const ImportedComponent* component = imported_component_named(element)) {
                // the declared mapping is recomputed from the copied interface, which is deterministic (§14.1)
                const DeclarationNames names = declaration_names(component->properties, component->signals);
                // a declared property keeps its name, while a common one falls through to the base spelling (§8.2)
                const auto found = names.properties.find(std::string(property));
                if (found != names.properties.end())
                    return found->second;
                // a common property takes the first spelling the declarations left free, so its sink stays distinct (§8.2)
                std::unordered_set<std::string> used = names.used;
                return unique_name(property, used);
            }
            // a builtin property keeps the sanitised spelling, which is what the internal sink names already use (§11.3)
            return sanitize(property);
        }

        std::string ComponentEmitter::assignment_name(const NodeSlot& slot, const CheckedAssignment& assignment) const {
            // the widget property decides the suffix, which a declared component names through its facade (§14.1)
            return element_property_name(slot.node->element_type, assignment.name);
        }

        std::string ComponentEmitter::element_signal_name(std::string_view element, std::string_view signal) const {
            // a file component declares its own spelling, which its facade and its handler share (§14.1)
            if (const CheckedComponent* component = component_named(element)) {
                // the mapping is computed from the same lists the facade used, so the two stay in step (§14.1)
                const DeclarationNames names = declaration_names(component->properties, component->signals);
                // a declared signal keeps its name, while a builtin one uses the catalogue spelling (§8.3)
                const auto found = names.signals.find(std::string(signal));
                if (found != names.signals.end())
                    return found->second;
                // a signal outside the declarations takes the first free spelling, so its handler stays distinct (§8.3)
                std::unordered_set<std::string> used = names.used;
                return unique_name(signal, used);
            }
            // an imported component exposes the spelling its own generated file chose (§14.1)
            if (const ImportedComponent* component = imported_component_named(element)) {
                // the declared mapping is recomputed from the copied interface, which is deterministic (§14.1)
                const DeclarationNames names = declaration_names(component->properties, component->signals);
                // a declared signal keeps its name, while a builtin one uses the catalogue spelling (§8.3)
                const auto found = names.signals.find(std::string(signal));
                if (found != names.signals.end())
                    return found->second;
                // a signal outside the declarations takes the first free spelling, so its handler stays distinct (§8.3)
                std::unordered_set<std::string> used = names.used;
                return unique_name(signal, used);
            }
            // a builtin signal keeps the sanitised spelling, which is what the catalogue names (§8.3)
            return sanitize(signal);
        }

        std::string ComponentEmitter::property_name(std::string_view name) const {
            // a declared property carries the name its accessor and member share (§14.1)
            const auto found = m_property_names.find(std::string(name));
            // an undeclared name falls back to the sanitised spelling, which only a blocked output reaches (§11.3)
            return found == m_property_names.end() ? sanitize(name) : found->second;
        }

        std::string ComponentEmitter::signal_name(std::string_view name) const {
            // a declared signal carries the name its slot and handler share (§14.1)
            const auto found = m_signal_names.find(std::string(name));
            // an undeclared name falls back to the sanitised spelling, which only a blocked output reaches (§11.3)
            return found == m_signal_names.end() ? sanitize(name) : found->second;
        }

        std::string ComponentEmitter::command_name(std::string_view name) const {
            // a declared command carries the name its accessor and member share (§18, AD-15)
            const auto found = m_command_names.find(std::string(name));
            // an undeclared name falls back to the sanitised spelling, which only a blocked output reaches (§11.3)
            return found == m_command_names.end() ? sanitize(name) : found->second;
        }

        std::string ComponentEmitter::setter_of(std::string_view element, std::string_view property) const {
            // a file component exposes one setter per declared property, named the way its facade declares it (§11.3)
            if (const CheckedComponent* component = component_named(element)) {
                for (const CheckedProperty& declared : component->properties)
                    // the declared name decides, because a property that shadows a common one keeps its accessor (§11.1)
                    if (declared.name == property)
                        return "set_" + declaration_names(component->properties, component->signals).properties.at(declared.name);
            }
            // an imported component exposes the accessor its own file generated (§11.3)
            else if (const ImportedComponent* imported = imported_component_named(element)) {
                for (const CheckedProperty& declared : imported->properties)
                    // the declared name decides, because a property that shadows a common one keeps its accessor (§11.1)
                    if (declared.name == property)
                        return "set_" + declaration_names(imported->properties, imported->signals).properties.at(declared.name);
            }
            // a manifest component names its accessor after the property, as the generated glue spells it (§11.2)
            else if (native_construction(element) != nullptr)
                return "set_" + std::string(property);
            // the common set decides, because alignment is a property every node owns (§8.2, §11.3)
            static const std::vector<std::pair<std::string, std::string>> common_setters = [] {
                // the names come from the catalogue, held apart so a returned view outlives this call (§8.2, §11.3)
                std::vector<std::pair<std::string, std::string>> built;
                for (const ElementProperty& common : common_element_properties())
                    built.emplace_back(common.name, "set_" + common.name);
                return built;
            }();
            for (const auto& entry : common_setters) {
                // the name decides, so a common property resolves to exactly one setter (§8.2)
                if (entry.first == property)
                    return entry.second;
            }
            // the composite key is assembled, because the map is keyed by the pair (§11.3)
            const std::string key = std::string(element) + "." + std::string(property);
            // the property to setter map is the closed catalogue of §8 (§11.3)
            static const std::unordered_map<std::string, std::string_view> setters{
                {"Column.spacing", "set_gap"},
                {"Column.padding", "set_padding"},
                {"Row.spacing", "set_gap"},
                {"Padding.padding", "set_padding"},
                {"SizedBox.width", "set_width"},
                {"SizedBox.height", "set_height"},
                {"SizedBox.min_width", "set_min_width"},
                {"SizedBox.min_height", "set_min_height"},
                {"SizedBox.max_width", "set_max_width"},
                {"SizedBox.max_height", "set_max_height"},
                {"Grid.spacing", "set_gap"},
                {"Grid.columns", "set_columns"},
                {"Grid.rows", "set_rows"},
                {"Panel.padding", "set_padding"},
                {"Panel.spacing", "set_spacing"},
                {"Panel.background", "set_background"},
                {"Panel.corner_radius", "set_corner_radius"},
                {"Panel.border_width", "set_border_width"},
                {"Panel.border_color", "set_border_color"},
                {"Card.padding", "set_padding"},
                {"Card.spacing", "set_spacing"},
                {"Card.background", "set_background"},
                {"Card.corner_radius", "set_corner_radius"},
                {"Card.border_width", "set_border_width"},
                {"Card.border_color", "set_border_color"},
                {"Label.text", "set_text"},
                {"Label.foreground", "set_foreground"},
                {"Label.font_size", "set_font_size"},
                {"Button.text", "set_label"},
                {"Button.text_align", "set_text_align"},
                {"Button.tooltip", "set_tooltip"},
                {"Button.icon", "set_icon"},
                {"Button.icon_size", "set_icon_size"},
                {"Button.background", "set_background"},
                {"Button.disabled", "set_disabled"},
                {"Button.default", "set_default"},
                {"Button.cancel", "set_cancel"},
                {"Button.action", "set_command"},
                {"Button.command", "set_command"},
                {"Slider.value", "set_value"},
                {"Slider.disabled", "set_disabled"},
                {"Slider.track_color", "set_track_color"},
                {"Slider.thumb_color", "set_thumb_color"},
                {"Slider.action", "set_command"},
                {"Slider.command", "set_command"},
                {"ProgressBar.value", "set_value"},
                {"ProgressBar.indeterminate", "set_indeterminate"},
                {"ProgressBar.disabled", "set_disabled"},
                {"ProgressBar.track_color", "set_track_color"},
                {"ProgressBar.fill_color", "set_fill_color"},
                {"CheckBox.checked", "set_checked"},
                {"CheckBox.disabled", "set_disabled"},
                {"CheckBox.outline", "set_outline"},
                {"CheckBox.check_fill", "set_check_fill"},
                {"CheckBox.action", "set_command"},
                {"CheckBox.command", "set_command"},
                {"Image.source", "set_source"},
                {"Image.description", "set_description"},
                {"Image.width", "set_width"},
                {"Image.height", "set_height"},
                {"ScrollView.overscan", "set_overscan"},
                {"ScrollView.scrollbar", "set_scrollbar_visibility"},
                {"ScrollView.row_height", "set_row_height"},
                {"ListBox.selected", "set_selected_index"},
                {"ListBox.row_height", "set_row_height"},
                {"ListBox.scrollbar", "set_scrollbar_visibility"},
                {"ListBox.overscan", "set_overscan"},
                {"ListBox.disabled", "set_disabled"},
                {"ComboBox.items", "set_items"},
                {"ComboBox.selected", "set_selected"},
                {"ComboBox.label", "set_label"},
                {"ComboBox.placeholder", "set_placeholder"},
                {"ComboBox.disabled", "set_disabled"},
                {"Menu.spacing", "set_spacing"},
                {"Menu.padding", "set_padding"},
                {"Menu.background", "set_background"},
                {"Menu.corner_radius", "set_corner_radius"},
                {"Menu.maximum_height", "set_maximum_height"},
                {"MenuItem.text", "set_label"},
                {"MenuItem.command", "set_command"},
                {"MenuItem.shortcut", "set_shortcut_text"},
                {"MenuItem.disabled", "set_disabled"},
                {"MenuItem.checked", "set_checked"},
                {"MenuItem.checkable", "set_checkable"},
                {"MenuItem.radio_group", "set_radio_group"},
                {"MenuItem.default", "set_default"},
                {"MenuItem.icon", "set_icon"},
                {"MenuBar.spacing", "set_spacing"},
                {"MenuBar.padding", "set_padding"},
                {"MenuBar.background", "set_background"},
                {"MenuBar.corner_radius", "set_corner_radius"},
                {"ToolBar.spacing", "set_spacing"},
                {"ToolBar.padding", "set_padding"},
                {"ToolBar.background", "set_background"},
                {"ToolBar.corner_radius", "set_corner_radius"},
                {"TabView.selected", "set_selected"},
                {"TabView.vertical", "set_vertical"},
                {"Tab.label", "set_label"},
                {"RadioGroup.selected", "set_selected"},
                {"RadioGroup.vertical", "set_vertical"},
                {"RadioGroup.spacing", "set_spacing"},
                {"RadioButton.value", "set_value"},
                {"RadioButton.label", "set_label"},
                {"RadioButton.disabled", "set_disabled"},
                {"NumericStepper.value", "set_value"},
                {"NumericStepper.min", "set_minimum"},
                {"NumericStepper.max", "set_maximum"},
                {"NumericStepper.step", "set_step"},
                {"NumericStepper.disabled", "set_disabled"},
                {"TextField.value", "set_value"},
                {"TextField.placeholder", "set_placeholder"},
                {"TextField.read_only", "set_read_only"},
                {"TextField.multiline", "set_multiline"},
                {"TextField.line_numbers", "set_line_numbers"},
                {"TextField.follow_end", "set_follow_end"},
                {"TextField.content_align", "set_content_align"},
                {"TextField.scrollbar", "set_scrollbar_visibility"},
                {"TextField.disabled", "set_disabled"},
                {"TextField.font_size", "set_font_size"},
                {"Label.font_family", "set_font_family"},
                {"Label.font_weight", "set_font_weight"},
                {"Label.font_fallback", "set_font_fallback"},
                {"TextField.font_family", "set_font_family"},
                {"TextField.font_weight", "set_font_weight"},
                {"TextField.font_fallback", "set_font_fallback"},
                {"TextField.decorations", "set_decorations"},
            };
            // the lookup is a ready made key, because the pair is the identity (§11.3)
            const auto found = setters.find(key);
            // a property the closed catalogue names resolves here, because the common set already had its chance (§11.3)
            if (found != setters.end())
                return std::string(found->second);
            // an element with no setter carries none, which only the canvas reaches (§11.3)
            return std::string{};
        }

        std::string ComponentEmitter::signal_setter_of(std::string_view element, std::string_view signal) const {
            // a file or imported component signal wires through the slot its facade declares (§11.3)
            if (declared_component(element))
                return "set_on_" + element_signal_name(element, signal);
            // a manifest component names its slot after the signal, as the generated glue spells it (§11.2)
            if (native_construction(element) != nullptr)
                return "set_on_" + std::string(signal);
            // the context-menu request is raised by every builtin, so its setter is not a per element key (§8.3)
            if (signal == "context_menu")
                return "set_on_context_menu";
            // the composite key is assembled, because the map is keyed by the pair (§11.3)
            const std::string key = std::string(element) + "." + std::string(signal);
            // the signal to setter map is the closed catalogue of §8 (§11.3)
            static const std::unordered_map<std::string, std::string_view> setters{
                {"Button.clicked", "set_on_click"}, {"Slider.changed", "set_on_change"}, {"CheckBox.toggled", "set_on_toggle"}, {"ScrollView.scrolled", "set_on_scroll"}, {"ListBox.selection_changed", "set_on_selection_changed"}, {"ListBox.activated", "set_on_activate"}, {"MenuItem.activated", "set_on_activate"}, {"ComboBox.selection_changed", "set_on_selection_changed"}, {"TabView.selection_changed", "set_on_selection_changed"}, {"RadioGroup.selection_changed", "set_on_selection_changed"}, {"NumericStepper.changed", "set_on_change"}, {"TextField.changed", "set_on_change"}, {"TextField.committed", "set_on_commit"},
            };
            // the lookup is a ready made key, because the pair is the identity (§11.3)
            const auto found = setters.find(key);
            // an element with no signal carries none, which only the three widgets reach (§11.3)
            return found == setters.end() ? std::string{} : std::string(found->second);
        }

        std::vector<std::pair<std::string, std::string>> ComponentEmitter::named_signal_params(std::string_view element, std::string_view signal) const {
            // a file component signal declares its own parameters, which the raised values read by name (§11.3)
            if (const CheckedComponent* component = component_named(element)) {
                // the declared signal is located, because only it carries the parameter list (§11.3)
                for (const CheckedSignal& declared : component->signals) {
                    // a name mismatch means another signal, which the next iteration then takes (§11.3)
                    if (declared.name != signal)
                        continue;
                    // the parameters pair type and name in declaration order, which the handler signature follows (§11.3)
                    std::vector<std::pair<std::string, std::string>> named;
                    // the context and the body locals are reserved, so a parameter may not shadow them (§11.3)
                    std::unordered_set<std::string> used = {"raw", "self"};
                    for (std::size_t index = 0; index < declared.parameter_types.size(); index++) {
                        // the C++ type is the checked spelling, which the facade setter already uses (§11.3)
                        const std::string type = cpp_type(declared.parameter_types[index]);
                        // the name is shared with the facade slot, so the lambda declares a unique one (§14.1)
                        named.emplace_back(type, unique_name(index < declared.parameter_names.size() ? declared.parameter_names[index] : std::string{}, used));
                    }
                    return named;
                }
                // a signal the file never declared carries no parameters, which only a blocked output reaches (§11.3)
                return {};
            }
            // an imported component signal declares its own parameters, which the raised values read by name (§11.3)
            if (const ImportedComponent* component = imported_component_named(element)) {
                // the declared signal is located, because only it carries the parameter list (§11.3)
                for (const CheckedSignal& declared : component->signals) {
                    // a name mismatch means another signal, which the next iteration then takes (§11.3)
                    if (declared.name != signal)
                        continue;
                    // the parameters pair type and name in declaration order, which the handler signature follows (§11.3)
                    std::vector<std::pair<std::string, std::string>> named;
                    // the context and the body locals are reserved, so a parameter may not shadow them (§11.3)
                    std::unordered_set<std::string> used = {"raw", "self"};
                    for (std::size_t index = 0; index < declared.parameter_types.size(); index++) {
                        // the C++ type is the checked spelling, which the facade setter already uses (§11.3)
                        const std::string type = cpp_type(declared.parameter_types[index]);
                        // the name is shared with the facade slot, so the lambda declares a unique one (§14.1)
                        named.emplace_back(type, unique_name(index < declared.parameter_names.size() ? declared.parameter_names[index] : std::string{}, used));
                    }
                    return named;
                }
                // a signal the import never declared carries no parameters, which only a blocked output reaches (§11.3)
                return {};
            }
            // a manifest component signal declares its own parameters, which the raised values read by name (§11.2, AD-17)
            if (native_construction(element) != nullptr) {
                // the catalog is what holds the signal list, because the manifest is its only source (§11.2)
                const ElementType* type = m_catalog == nullptr ? nullptr : m_catalog->find(element);
                // a type absent from the catalog carries no signal the emitter can read (§11.2)
                if (type == nullptr)
                    return {};
                // each declared signal is checked, because only the named one carries the parameter list (§11.2)
                for (const ElementSignal& declared : type->signals) {
                    // a name mismatch means another signal, which the next iteration then takes (§11.2)
                    if (declared.name != signal)
                        continue;
                    // the parameters pair type and name in declaration order, which the handler signature follows (§11.3)
                    std::vector<std::pair<std::string, std::string>> named;
                    // the context and the body locals are reserved, so a parameter may not shadow them (§11.3)
                    std::unordered_set<std::string> used = {"raw", "self"};
                    // each parameter is walked, because the lambda spells every one (§11.3)
                    for (std::size_t index = 0; index < declared.parameter_types.size(); index++) {
                        // the C++ type is the checked spelling, which the facade setter already uses (§11.3)
                        const std::string type_name = cpp_type(declared.parameter_types[index]);
                        // the name is shared with the facade slot, so the lambda declares a unique one (§11.2)
                        named.emplace_back(type_name, unique_name(index < declared.parameter_names.size() ? declared.parameter_names[index] : std::string{}, used));
                    }
                    return named;
                }
                // a signal the manifest never declared carries no parameters, which only a blocked output reaches (§11.2)
                return {};
            }
            // a context-menu request carries the node-local point, which the language spells as two scalars (§8.3)
            if (signal == "context_menu")
                return {{"float", "x"}, {"float", "y"}};
            // a slider change carries the new value, and the catalog names it (§11.3)
            if (element == "Slider" && signal == "changed")
                return {{"float", "value"}};
            // a checkbox toggle carries the new state, which the catalog also names (§11.3)
            if (element == "CheckBox" && signal == "toggled")
                return {{"bool", "checked"}};
            // a scroll reports the offset it moved to, which is the one value a viewport raises (§8.3)
            if (element == "ScrollView" && signal == "scrolled")
                return {{"float", "offset"}};
            // a list activation carries the identity text of the activated row, which is what the handler reads (§18.1)
            if (element == "ListBox" && signal == "activated")
                return {{"std::string", "key"}};
            // a combo box selection carries the chosen index, which is what the handler reads (§8.3)
            if (element == "ComboBox" && signal == "selection_changed")
                return {{"int", "index"}};
            // a tab selection carries the index the view moved to, which the handler reads (§8.3)
            if (element == "TabView" && signal == "selection_changed")
                return {{"int", "index"}};
            // a radio group carries the value the user chose, which the handler reads (§8.3)
            if (element == "RadioGroup" && signal == "selection_changed")
                return {{"int", "value"}};
            // a stepper carries the number it moved to, which the handler reads (§8.3)
            if (element == "NumericStepper" && signal == "changed")
                return {{"float", "value"}};
            // a field raises the string it changed to, which a validation and a commit both read (§8)
            if (element == "TextField" && (signal == "changed" || signal == "committed"))
                return {{"std::string", "value"}};
            // a button click carries nothing, so its handler takes no parameter (§11.3)
            return {};
        }

        std::vector<std::pair<std::string, ValueType>> ComponentEmitter::signal_parameter_types(std::string_view element, std::string_view signal) const {
            // the paired parameters are assembled, which both the component route and the catalog route hand back (§11.3)
            auto pair_parameters = [](const std::vector<ValueType>& types, const std::vector<std::string>& names) {
                // the index walks both lists, because the declaration kept them parallel (§11.1)
                std::vector<std::pair<std::string, ValueType>> paired;
                for (std::size_t index = 0; index < types.size() && index < names.size(); index++)
                    paired.emplace_back(names[index], types[index]);
                return paired;
            };
            // a file component signal declares its own parameters, which carry the checked types (§11.3)
            if (const CheckedComponent* component = component_named(element)) {
                for (const CheckedSignal& declared : component->signals)
                    if (declared.name == signal)
                        return pair_parameters(declared.parameter_types, declared.parameter_names);
                // a signal the file never declared carries no parameters, which only a blocked output reaches (§11.3)
                return {};
            }
            // an imported component signal declares its own parameters, which carry the checked types (§11.3)
            if (const ImportedComponent* component = imported_component_named(element)) {
                for (const CheckedSignal& declared : component->signals)
                    if (declared.name == signal)
                        return pair_parameters(declared.parameter_types, declared.parameter_names);
                // a signal the import never declared carries no parameters, which only a blocked output reaches (§11.3)
                return {};
            }
            // a builtin element resolves against the catalog, where the raised types are declared (§11.3)
            const ElementType* type = m_catalog == nullptr ? nullptr : m_catalog->find(element);
            if (type != nullptr)
                for (const ElementSignal& declared : type->signals)
                    if (declared.name == signal)
                        return pair_parameters(declared.parameter_types, declared.parameter_names);
            // an element no catalog declares raises nothing a body can read (§11.3)
            return {};
        }

        std::string ComponentEmitter::handler_signature(std::string_view element, std::string_view signal) const {
            // the named parameters decide the fragment, because the catalog declares them (§11.3)
            std::string fragment;
            for (const std::pair<std::string, std::string>& parameter : named_signal_params(element, signal))
                fragment += ", [[maybe_unused]] " + parameter.first + " " + parameter.second;
            return fragment;
        }

        void ComponentEmitter::collect_record_headers(const ValueType& type) {
            // a record is named by its own name, which the glue generator turned into a snake case file (§11.2, AD-17)
            if (type.is(TypeKind::Native)) {
                // the catalog is what distinguishes a record from a plain data type, because both are native (§11.2)
                const RecordType* record = m_catalog == nullptr ? nullptr : m_catalog->find_record(type.native_name());
                if (record == nullptr) {
                    // a native type that is no record is looked up as a value set, which is where a ui enum hides (§11.1)
                    if (m_catalog == nullptr)
                        return;
                    const NamedValueSet* set = m_catalog->find_named_value_set(type.native_name());
                    // only a set the file declared is emitted here, because a builtin has its own header (§11.1)
                    if (set == nullptr || !set->user)
                        return;
                    // a set already collected is not repeated, because the definition is written once (§11.1)
                    if (std::find(m_ui_enums.begin(), m_ui_enums.end(), set) == m_ui_enums.end())
                        m_ui_enums.push_back(set);
                    return;
                }
                // a record the file declared in ui is emitted by the header, which keeps one definition (§11.1)
                if (record->from_ui) {
                    // a record already collected is not repeated, because the definition is written once (§11.1)
                    if (std::find(m_ui_structs.begin(), m_ui_structs.end(), record) == m_ui_structs.end())
                        m_ui_structs.push_back(record);
                    // a collection field pulls the vector header, which the emitted definition names (§8.1, §11.1)
                    for (const RecordFieldType& field : record->fields)
                        if (carries_vector(field.type))
                            m_uses_vector = true;
                    // a colour field pulls the paint header, which the emitted definition names (§11.3)
                    for (const RecordFieldType& field : record->fields)
                        if (field.type.is(TypeKind::Color))
                            m_uses_color = true;
                    // an image field pulls the handle header, which the emitted definition names (§6.4)
                    for (const RecordFieldType& field : record->fields)
                        if (carries_image(field.type))
                            m_uses_image = true;
                    return;
                }
                // the styled range is a portable builtin declared beside the field that consumes it (§9.1)
                if (record->name == "TextDecoration") {
                    // the field header declares it, so the facade includes that rather than inventing one (§9.1)
                    if (std::find(m_record_headers.begin(), m_record_headers.end(), std::string("albor/widgets/text_field.h")) == m_record_headers.end())
                        m_record_headers.push_back("albor/widgets/text_field.h");
                    return;
                }
                // insets is a core geometry record declared in geometry.h (§8.2)
                if (record->name == "Insets" || record->name == "Point") {
                    if (std::find(m_record_headers.begin(), m_record_headers.end(), std::string("albor/core/geometry.h")) == m_record_headers.end())
                        m_record_headers.push_back("albor/core/geometry.h");
                    return;
                }
                // the declaring module names the header, because a ui file may import several manifests (§11.2, AD-17)
                const std::string_view declared = m_catalog == nullptr ? std::string_view{} : m_catalog->record_module(type.native_name());
                const std::string module = !declared.empty() ? std::string(declared) : (m_modules.empty() ? std::string{} : m_modules.front());
                // a record with no known module has no header path, which only a hand built catalog reaches (§11.2)
                if (!module.empty()) {
                    // the header path is the module and the snake cased record, which is what the generator wrote (§11.2)
                    const std::string header = module + "/" + snake_case(type.native_name()) + ".h";
                    // a header already collected is not repeated, because the include is written once (§14.1)
                    if (std::find(m_record_headers.begin(), m_record_headers.end(), header) == m_record_headers.end())
                        m_record_headers.push_back(header);
                }
                return;
            }
            // a parameter form carries its element inside, which is where a nested record hides (§8.1, §11.2)
            if (type.kind() == TypeKind::Vector || type.kind() == TypeKind::Snapshot)
                collect_record_headers(type.element());
        }

        void ComponentEmitter::validate() {
            // the property types are rejected first, because every other pass reads them (§11.3)
            for (const CheckedProperty& property : m_component.properties) {
                // a collection anywhere in a declared type pulls the vector header into the facade (§8.1, §14.1)
                if (carries_vector(property.type))
                    m_uses_vector = true;
                // a record anywhere in a declared type pulls the manifest header that declares its struct (§11.2, AD-17)
                collect_record_headers(property.type);
                // an image anywhere in a declared type pulls the handle header, which the signature names (§6.4)
                m_uses_image = m_uses_image || carries_image(property.type);
                validate_type(property.type, property.span);
            }
            // the signal parameter types are rejected with them, because the facade signatures need them (§11.3)
            for (const CheckedSignal& signal : m_component.signals) {
                // each parameter is rejected on its own, because one bad type must not hide the rest (§11.3)
                for (const ValueType& parameter : signal.parameter_types) {
                    // a collection parameter is spelled in the facade signature, so the header is needed (§8.1, §14.1)
                    if (carries_vector(parameter))
                        m_uses_vector = true;
                    // a record parameter is spelled in the facade signature, so its manifest header is needed (§11.2)
                    collect_record_headers(parameter);
                    // an image parameter pulls the handle header, which the signature names (§6.4)
                    m_uses_image = m_uses_image || carries_image(parameter);
                    validate_type(parameter, signal.span);
                }
            }
            // each default is scanned for physical lengths, because their density is undefined (§11.3, AD-27)
            for (const CheckedProperty& property : m_component.properties) {
                // a default is scanned only when one exists, which an empty default skips (§11.3, AD-27)
                if (property.has_default)
                    scan_expression(*property.default_value);
            }
            // a module-scoped value joins the header needs and the length scan, because its type and value show (§11.1)
            if (m_globals != nullptr)
                for (const CheckedGlobal& global : *m_globals) {
                    // a collection anywhere in the declared type pulls the vector header into the facade (§8.1, §14.1)
                    if (carries_vector(global.type))
                        m_uses_vector = true;
                    // a record anywhere in the declared type pulls the header that declares its struct (§11.2, AD-17)
                    collect_record_headers(global.type);
                    // an image anywhere in the declared type pulls the handle header (§6.4)
                    m_uses_image = m_uses_image || carries_image(global.type);
                    // the type is validated the same way, because a module value is checked like a property (§11.1)
                    validate_type(global.type, global.span);
                    // the value is scanned for physical lengths, because their density is undefined (§11.3, AD-27)
                    scan_expression(*global.value);
                }
            // the file-level functions are scanned too, because a body may embed an asset or name an image (§6.4)
            if (m_functions != nullptr)
                for (const CheckedFunction& function : *m_functions) {
                    // the return and parameter types decide whether the facade needs the handle header (§6.4)
                    m_uses_image = m_uses_image || carries_image(function.return_type);
                    // each parameter carries the same rule, because it is part of the function signature (§11.3)
                    for (const std::pair<std::string, ValueType>& parameter : function.parameters)
                        m_uses_image = m_uses_image || carries_image(parameter.second);
                    // a body embeds the asset its return expression names, which the shared table reads once (§6.4)
                    if (function.return_value != nullptr)
                        scan_expression(*function.return_value);
                }
            // the tree is walked, which finds a repeat, a native element or a physical length (§11.3)
            if (m_component.root != nullptr) {
                // a root that is not an element has no container for the body it materializes (§18.1)
                if (m_component.root->kind != TreeNodeKind::Element) {
                    // the problem points at the root, because that is what the author must replace (§11.1)
                    m_diagnostics.add(Diagnostic::Severity::Error, m_component.root->span, "E0513", "a component root must be an element, because a repeat or conditional needs a container");
                    // the blocking flag is set, which empties the generated output (§11.3)
                    m_blocked = true;
                }
                // the tree is validated even when the root is refused, because nested problems still matter (§11.3)
                validate_node(*m_component.root);
            }
        }

        void ComponentEmitter::validate_node(const CheckedNode& node) {
            // a conditional materializes a body while its condition holds, so the condition is scanned (§11.1)
            if (node.kind == TreeNodeKind::Conditional) {
                // the condition is scanned for physical lengths, because their density is undefined (§11.1, AD-27)
                if (node.condition != nullptr) {
                    scan_expression(*node.condition);
                    scan_color(*node.condition);
                }
                // the body is validated as a tree of its own, because a body is made of those nodes (§11.1)
                if (node.conditional_body != nullptr)
                    validate_node(*node.conditional_body);
                // the children are walked, because a nested problem matters just as much (§11.3)
                for (const std::shared_ptr<CheckedNode>& child : node.children)
                    validate_node(*child);
                return;
            }
            // a repeat materializes keyed rows, so it is checked against a row identity (§18.1, AD-13)
            if (node.kind == TreeNodeKind::Repeat) {
                // the source must be a record, because a row is keyed by a declared field (§18.1)
                if (item_key_field_for(node) == nullptr) {
                    // the problem points at the repeat, because that is what cannot be keyed (§18.1, AD-13)
                    m_diagnostics.add(Diagnostic::Severity::Error, node.span, "E0503", "a repeat needs a record element, because a row is keyed by a field the manifest marks (§18.1, AD-13)");
                    // the blocking flag is set, which empties the generated output (§11.3)
                    m_blocked = true;
                    return;
                }
                // a conditional or repeat inside a row is refused, because a keyed row is built once (§11.1)
                if (node.repeat_body != nullptr)
                    reject_unsupported_in_body(*node.repeat_body);
                // the body is validated as a tree of its own, because a row is made of those nodes (§8.1, §18.1)
                if (node.repeat_body != nullptr)
                    validate_node(*node.repeat_body);
                // the children are walked, because a nested problem matters just as much (§11.3)
                for (const std::shared_ptr<CheckedNode>& child : node.children)
                    validate_node(*child);
                return;
            }
            // an element outside the widget set is native, which constructs through its catalog factory (§11.3, AD-17)
            if (!widget_info().contains(std::string_view(node.element_type)) && !declared_component(std::string_view(node.element_type)) && native_construction(std::string_view(node.element_type)) == nullptr) {
                // the catalog type distinguishes a native without metadata from an unknown name (§11.2, AD-17)
                const ElementType* type = m_catalog == nullptr ? nullptr : m_catalog->find(std::string_view(node.element_type));
                // the problem names what is missing, because that is what the author must fix (§11.2, AD-17)
                const std::string message = type == nullptr ? "'" + node.element_type + "' is not a generated element type" : "'" + node.element_type + "' is a native component with no construction factory";
                // the problem is reported against the element, which is where the author wrote it (§11.3)
                m_diagnostics.add(Diagnostic::Severity::Error, node.span, "E0501", message);
                // the blocking flag is set, which empties the generated output (§11.3)
                m_blocked = true;
            }
            // each assignment is scanned for its type and its expressions (§11.3)
            for (const CheckedAssignment& assignment : node.assignments) {
                // a collection anywhere in the assigned type pulls the vector header, which a sink names (§8.1, §14.1)
                if (carries_vector(assignment.type))
                    m_uses_vector = true;
                // a record anywhere in the assigned type pulls the header that declares its struct (§11.2, AD-17)
                collect_record_headers(assignment.type);
                // an image anywhere in the assigned type pulls the handle header (§6.4)
                m_uses_image = m_uses_image || carries_image(assignment.type);
                // the value type is rejected, because a native or a collection value cannot be built (§11.3)
                validate_type(assignment.type, assignment.span);
                // the value is scanned for physical lengths, because their density is undefined (§11.3, AD-27)
                scan_expression(*assignment.value);
                // the value is scanned for colour use, which the include set depends on (§11.3)
                scan_color(*assignment.value);
            }
            // each handler body is scanned the same way, because it may hold anything (§11.3)
            for (const CheckedHandler& handler : node.handlers) {
                // the raised parameters are typed here, because a conversion in the body reads them (§11.3)
                m_signal_parameter_types = signal_parameter_types(node.element_type, handler.name);
                // each statement is scanned on its own, because one problem must not hide the rest (§11.3)
                for (const CheckedStatement& statement : handler.body) {
                    // an assignment carries its value, which is scanned (§11.3)
                    if (statement.value != nullptr) {
                        // the value is scanned for physical lengths, because their density is undefined (§11.3, AD-27)
                        scan_expression(*statement.value);
                        // the value is scanned for colour use, which the include set depends on (§11.3)
                        scan_color(*statement.value);
                    }
                    // an invocation carries its arguments, which are scanned in order (§11.3)
                    for (const SharedExpression& argument : statement.arguments) {
                        // the argument is scanned for physical lengths, because their density is undefined (§11.3, AD-27)
                        scan_expression(*argument);
                        // the argument is scanned for colour use, which the include set depends on (§11.3)
                        scan_color(*argument);
                    }
                }
                // the parameters are cleared, because the next handler binds its own (§11.3)
                m_signal_parameter_types.clear();
            }
            // a declaration is validated on its own, because it never becomes a layout node (§8.3)
            if (node.context_menu != nullptr)
                validate_context_menu(*node.context_menu);
            // the children are walked, because a nested problem matters just as much (§11.3)
            for (const std::shared_ptr<CheckedNode>& child : node.children)
                validate_node(*child);
        }

        void ComponentEmitter::validate_context_menu(const CheckedNode& declaration) {
            // the flag adds the menu headers and the builder code, which every declaration needs (§8.3)
            m_uses_context_menu = true;
            // one element's assignments are scanned for the types and expressions the unit emits (§8.3)
            const auto scan_assignments = [this](const CheckedNode& node) {
                // each assignment is scanned for its type and its expressions (§11.3)
                for (const CheckedAssignment& assignment : node.assignments) {
                    // a collection anywhere in the assigned type pulls the vector header (§8.1)
                    if (carries_vector(assignment.type))
                        m_uses_vector = true;
                    // a record anywhere in the assigned type pulls the header that declares its struct (§11.2)
                    collect_record_headers(assignment.type);
                    // an image anywhere in the assigned type pulls the handle header (§6.4)
                    m_uses_image = m_uses_image || carries_image(assignment.type);
                    // the value type is rejected when it cannot be built (§11.3)
                    validate_type(assignment.type, assignment.span);
                    // the value is scanned for physical lengths, because their density is undefined (§11.3)
                    scan_expression(*assignment.value);
                    // the value is scanned for colour and translation use, which the includes depend on (§11.3)
                    scan_color(*assignment.value);
                    // an alignment assignment reaches the generated unit, so the enumerator needs its header (§8.2)
                    m_uses_align = m_uses_align || assignment.type.is(TypeKind::Align);
                    // a command assignment names the command type, which the implementation then defines (§18.1)
                    m_uses_command = m_uses_command || assignment.type.is(TypeKind::Command);
                }
            };
            // one element's handlers are scanned, because a local action may hold any expression (§8.3)
            const auto scan_handlers = [this](const CheckedNode& node) {
                // each handler body is scanned the same way, because it may hold anything (§11.3)
                for (const CheckedHandler& handler : node.handlers) {
                    // the raised parameters are typed here, because a conversion in the body reads them (§11.3)
                    m_signal_parameter_types = signal_parameter_types(node.element_type, handler.name);
                    // each statement is scanned on its own, because one problem must not hide the rest (§11.3)
                    for (const CheckedStatement& statement : handler.body) {
                        // an assignment carries a value, which is scanned (§11.3)
                        if (statement.value != nullptr) {
                            // the value is scanned for physical lengths, because their density is undefined (§11.3)
                            scan_expression(*statement.value);
                            // the value is scanned for colour and translation use (§11.3)
                            scan_color(*statement.value);
                        }
                        // an invocation carries its arguments, which are scanned in order (§11.3)
                        for (const SharedExpression& argument : statement.arguments) {
                            // the argument is scanned for physical lengths (§11.3)
                            scan_expression(*argument);
                            // the argument is scanned for colour and translation use (§11.3)
                            scan_color(*argument);
                        }
                    }
                    // the parameters are cleared, because the next handler binds its own (§11.3)
                    m_signal_parameter_types.clear();
                }
            };
            // the declaration's card properties are scanned before the rows (§8.3)
            scan_assignments(declaration);
            // a handler on the declaration itself is scanned like any other (§8.3)
            scan_handlers(declaration);
            // every row is scanned, because its label or local action may use any expression (§8.3)
            for (const std::shared_ptr<CheckedNode>& row : declaration.children) {
                // an empty row carries nothing, which the checker already dropped (§8.3)
                if (row == nullptr)
                    continue;
                // the row properties are scanned first, because they name the label and the command (§8.3)
                scan_assignments(*row);
                // the row handler is scanned last, because its body may invoke a command (§8.3)
                scan_handlers(*row);
            }
        }

        void ComponentEmitter::reject_unsupported_in_body(const CheckedNode& node) {
            // a conditional is reported at its own span, because that is what the author must move out of the row (§11.1)
            if (node.kind == TreeNodeKind::Conditional) {
                // the problem names the rule, because a row is materialized once per keyed item (§11.1, AD-13)
                m_diagnostics.add(Diagnostic::Severity::Error, node.span, "E0504", "a repeat body cannot contain a conditional, because a keyed row is built once");
                // the blocking flag is set, which empties the generated output (§11.3)
                m_blocked = true;
            }
            // a nested repeat is reported for the same reason, because the row builder expects a plain node (§18.1)
            if (node.kind == TreeNodeKind::Repeat) {
                // the problem names the rule, because a row is materialized once per keyed item (§18.1, AD-13)
                m_diagnostics.add(Diagnostic::Severity::Error, node.span, "E0509", "a repeat body cannot contain a repeat, because a keyed row is built once");
                // the blocking flag is set, which empties the generated output (§11.3)
                m_blocked = true;
                // the nested body is reached again by its own repeat, so stopping here keeps one report per node (§18.1)
                return;
            }
            // the children are walked, because a conditional or repeat may hide anywhere in the row (§11.1)
            for (const std::shared_ptr<CheckedNode>& child : node.children)
                reject_unsupported_in_body(*child);
        }

        void ComponentEmitter::validate_type(const ValueType& type, const SourceSpan& span) {
            // a scalar type translates directly, which is what every other check assumes (§11.3)
            if (type.is(TypeKind::Bool) || type.is(TypeKind::Int) || type.is(TypeKind::Float) || type.is(TypeKind::String) || type.is(TypeKind::Color) || type.is(TypeKind::Image) || type.is(TypeKind::Length) || type.is(TypeKind::Align) || type.is(TypeKind::Scrollbar) || type.is(TypeKind::FontWeight) || type.is(TypeKind::Command))
                return;
            // a collection is generatable when its element is, which is the same rule applied one level in (§8.1)
            if (type.is(TypeKind::Vector)) {
                validate_type(type.element(), span);
                return;
            }
            // a record is spelled by its own name, and the manifest header declares the struct (§11.2, AD-17)
            if (type.is(TypeKind::Native)) {
                // a registered record is generatable, because the glue generator wrote its definition (§11.2)
                if (m_catalog != nullptr && m_catalog->find_record(type.native_name()) != nullptr)
                    return;
                // a value set the file declared in ui is generatable, because the header emits the enum (§11.1)
                if (m_catalog != nullptr) {
                    const NamedValueSet* set = m_catalog->find_named_value_set(type.native_name());
                    if (set != nullptr && set->user)
                        return;
                }
                // a data type the manifest declared is not a record, so nothing generates it (§11.2, AD-17)
                m_diagnostics.add(Diagnostic::Severity::Error, span, "E0501", "a value of type '" + type.to_string() + "' cannot be generated yet");
                // the blocking flag is set, which empties the generated output (§11.3)
                m_blocked = true;
                return;
            }
            // a snapshot crosses as the shared immutable pointer its element is, so its element decides (§10.5, §13.2)
            if (type.is(TypeKind::Snapshot)) {
                // the element is what the pointer carries, which only a native name transports (§11.1, §13.2)
                if (!type.element().is(TypeKind::Native)) {
                    m_diagnostics.add(Diagnostic::Severity::Error, span, "E0501", "a value of type '" + type.to_string() + "' cannot be generated yet");
                    // the blocking flag is set, which empties the generated output (§11.3)
                    m_blocked = true;
                    return;
                }
                // the element resolves against the manifest, the single source of truth for native names (§11.2, AD-17)
                const std::string& name = type.element().native_name();
                // a record the manifest wrote is carried by its header, which the collect pass pulled once (§11.2, AD-17)
                const bool record = m_catalog != nullptr && m_catalog->find_record(name) != nullptr;
                // a data type the manifest wrote is carried by its name, which the facade declares ahead (§11.2, AD-17)
                const bool data = m_catalog != nullptr && m_catalog->holds_native(name);
                // an element the manifest never declared cannot type the snapshot, which is refused (§11.2, AD-17)
                if (!record && !data) {
                    m_diagnostics.add(Diagnostic::Severity::Error, span, "E0501", "a value of type '" + type.to_string() + "' cannot be generated yet");
                    // the blocking flag is set, which empties the generated output (§11.3)
                    m_blocked = true;
                    return;
                }
                // a data type has no generated header, which the facade declares ahead once (§11.2, AD-17)
                if (data && std::find(m_data_declarations.begin(), m_data_declarations.end(), name) == m_data_declarations.end())
                    m_data_declarations.push_back(name);
                // a snapshot over a registered name crosses, and its value settles eagerly like a scalar (§13.2, §13.3)
                return;
            }
            // a native element the generator cannot construct has no C++ spell here, which is reported (§11.3, AD-17)
            m_diagnostics.add(Diagnostic::Severity::Error, span, "E0501", "a value of type '" + type.to_string() + "' cannot be generated yet");
            // the blocking flag is set, which empties the generated output (§11.3)
            m_blocked = true;
        }

        void ComponentEmitter::scan_expression(const Expression& expression) {
            // an embedded image is read here, before the include set and the output are fixed (§6.4)
            if (const auto* image = dynamic_cast<const ImageExpression*>(&expression)) {
                // an image reaches the facade, which needs the handle header even without a property (§6.4)
                m_uses_image = true;
                // the shared table reads and caches the bytes, or reports why it cannot (§6.4)
                if (m_assets.accessor(*image) == "nullptr")
                    // a missing asset empties the output, because the generated binding has no handle (§11.3)
                    m_blocked = true;
            }
            // a physical length is reported, because its density is not known at build time (§11.3, AD-27)
            if (const auto* literal = dynamic_cast<const LiteralExpression*>(&expression); literal != nullptr && literal->kind == LiteralExpression::Kind::Length && ends_with(literal->text, "phx")) {
                // the problem points at the literal, because that is what carries the unit (§11.3, AD-27)
                m_diagnostics.add(Diagnostic::Severity::Error, literal->span, "E0502", "a physical pixel length cannot be generated yet");
                // the blocking flag is set, which empties the generated output (§11.3, AD-27)
                m_blocked = true;
            }
            // a conversion wraps a value, which is walked behind it (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression)) {
                // the wrapped value is walked, because the whole expression is scanned (§11.3)
                scan_expression(*conversion->value);
            }
            // a colour operation has two operands, which are both walked (§11.3)
            if (const auto* call = dynamic_cast<const CallExpression*>(&expression)) {
                // every argument is walked in written order, because a bound operand is a dependency (§11.3, AD-04a)
                for (const ExpressionPtr& argument : call->arguments)
                    scan_expression(*argument);
            }
            // a binary application has two operands, which are both walked (§11.3)
            if (const auto* binary = dynamic_cast<const BinaryExpression*>(&expression)) {
                // the left operand comes first, which is the written order (§11.3)
                scan_expression(*binary->left);
                // the right operand follows, which is the written order (§11.3)
                scan_expression(*binary->right);
            }
            // a unary application has one operand, which is walked behind it (§11.3)
            if (const auto* unary = dynamic_cast<const UnaryExpression*>(&expression))
                scan_expression(*unary->value);
            // a grouping has an inner expression, which is walked behind it (§11.3)
            if (const auto* grouping = dynamic_cast<const GroupingExpression*>(&expression))
                scan_expression(*grouping->inner);
            // a bracketed list has elements, each of which is walked because the whole expression is scanned (§8.1)
            if (const auto* array = dynamic_cast<const ArrayExpression*>(&expression))
                for (const ExpressionPtr& element : array->elements)
                    scan_expression(*element);
            // a field read walks its object, because the object may hold anything a scan must refuse (§11.2)
            if (const auto* access = dynamic_cast<const FieldAccessExpression*>(&expression))
                scan_expression(*access->object);
            // a construction carries field values, which are walked because any may hold a length (§11.1)
            if (const auto* construction = dynamic_cast<const RecordConstructionExpression*>(&expression))
                for (const ConstructionField& field : construction->fields)
                    scan_expression(*field.value);
        }

        void ComponentEmitter::scan_color(const Expression& expression) {
            // a string conversion of a float needs the shortest form helper, which prints it (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression); conversion != nullptr && conversion->target_type == "string" && type_of(*conversion->value).is(TypeKind::Float))
                m_uses_float_helper = true;
            // a translation resolves through the catalogue, which needs its own header (§9.2, §11.3)
            if (dynamic_cast<const TranslationExpression*>(&expression) != nullptr)
                m_uses_i18n = true;
            // a colour literal needs the paint header, which its constructor call requires (§11.3)
            if (const auto* literal = dynamic_cast<const LiteralExpression*>(&expression); literal != nullptr && literal->kind == LiteralExpression::Kind::Color)
                m_uses_color = true;
            // a string conversion of a colour needs the hex helper too, which also needs printing (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression); conversion != nullptr && conversion->target_type == "string" && type_of(*conversion->value).is(TypeKind::Color)) {
                // the hex helper forces the cstdio header, which the printer needs (§11.3)
                m_uses_color_helper = true;
                m_uses_color = true;
            }
            // a conversion wraps a value, which is walked behind it (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression))
                scan_color(*conversion->value);
            // a binary application has two operands, which are both walked (§11.3)
            if (const auto* binary = dynamic_cast<const BinaryExpression*>(&expression)) {
                // the left operand comes first, which is the written order (§11.3)
                scan_color(*binary->left);
                // the right operand follows, which is the written order (§11.3)
                scan_color(*binary->right);
            }
            // a unary application has one operand, which is walked behind it (§11.3)
            if (const auto* unary = dynamic_cast<const UnaryExpression*>(&expression))
                scan_color(*unary->value);
            // a grouping has an inner expression, which is walked behind it (§11.3)
            if (const auto* grouping = dynamic_cast<const GroupingExpression*>(&expression))
                scan_color(*grouping->inner);
            // a construction carries field values, which are walked because any may name a colour (§11.1)
            if (const auto* construction = dynamic_cast<const RecordConstructionExpression*>(&expression))
                for (const ConstructionField& field : construction->fields)
                    scan_color(*field.value);
        }

        void ComponentEmitter::collect(const CheckedNode& node, std::size_t parent, std::size_t conditional) {
            // a repeat is not a widget, so it becomes a keyed view rather than a node of its own (§18.1, AD-13)
            if (node.kind == TreeNodeKind::Repeat) {
                // the repeat takes the next index, which names its view member (§18.1)
                const std::size_t index = m_repeats.size();
                // the slot collects the repeat and the body it materializes (§18.1)
                RepeatSlot slot{.index = index, .node = &node, .parent = parent, .body = {}, .offset = {}, .parent_conditional = conditional, .offset_expression = ""};
                // a repeat whose container is a viewport builds only the window, which is virtualization (§8.2, AD-13)
                if (parent != NO_PARENT && m_nodes.at(parent).node->element_type == "ScrollView")
                    slot.virtualized = true;
                // a list box is a viewport too, and it also owns the selection over the rows it windows (§8.2, §18.3)
                if (parent != NO_PARENT && m_nodes.at(parent).node->element_type == "ListBox") {
                    slot.virtualized = true;
                    slot.list_host = true;
                }
                // the body is walked into its own list, because a row is made of those nodes (§18.1)
                if (node.repeat_body != nullptr)
                    collect_body(*node.repeat_body, NO_PARENT, slot.body, {});
                // the repeat is appended, which fixes its order against the other repeats (§18.1)
                m_repeats.push_back(std::move(slot));
                return;
            }
            // a conditional is not a widget either, so it becomes a guarded body rather than a node of its own (§11.1)
            if (node.kind == TreeNodeKind::Conditional) {
                // the conditional takes the next index, which names its condition member (§11.1)
                const std::size_t index = m_conditionals.size();
                // the slot records the container and the conditional that guards this one (§11.1)
                ConditionalSlot slot{.index = index, .node = &node, .parent = parent, .body = {}, .index_expression = "", .parent_conditional = conditional};
                // the slot is appended first, so a nested conditional finds its index during the body walk (§11.1)
                m_conditionals.push_back(std::move(slot));
                // the body is walked into the node list with no parent, because the conditional adopts it (§11.1)
                if (node.conditional_body != nullptr) {
                    // a body with no node of its own shares this container, because its rows hang here (§11.1, §18.1)
                    const bool bodiless = node.conditional_body->kind == TreeNodeKind::Conditional || node.conditional_body->kind == TreeNodeKind::Repeat;
                    collect(*node.conditional_body, bodiless ? parent : NO_PARENT, index);
                }
                return;
            }
            // the node takes the next index, which is its slot in the build order (§8.1)
            const std::size_t index = m_nodes.size();
            // the node is appended, so its children can reference its index (§8.1)
            m_nodes.push_back({.index = index, .node = &node, .parent = parent, .row_path = {}, .conditional = conditional});
            // a body node also joins its conditional slot, because the build and the update walk that list (§11.1)
            if (conditional != NO_CONDITIONAL)
                m_conditionals.at(conditional).body.push_back(m_nodes.back());
            // the children follow in order, which keeps their preorder contiguous (§8.1)
            for (const std::shared_ptr<CheckedNode>& child : node.children)
                collect(*child, index, conditional);
        }

        ValueType ComponentEmitter::repeat_element_type(const CheckedNode& node) const {
            // a vector source carries its element, because a row is built from one item (§8.1)
            if (node.repeat_source_type.is(TypeKind::Vector))
                return node.repeat_source_type.element();
            // any other source is walked as a whole, which the checker required to be a collection (§11.1)
            return node.repeat_source_type;
        }

        const RecordFieldType* ComponentEmitter::item_key_field_for(const CheckedNode& node) const {
            // a non repeat node has no rows, so there is nothing to key (§18.1)
            if (node.kind != TreeNodeKind::Repeat)
                return nullptr;
            // the item is the element, because that is what the body binds (§11.1, §18.1)
            const ValueType item = repeat_element_type(node);
            // only a record declares a key, because only a record has fields to mark (§18.1, AD-13)
            if (!item.is(TypeKind::Native))
                return nullptr;
            // a caller that registered no catalog declares no records, which is not a keyable element (§11.2, AD-17)
            if (m_catalog == nullptr)
                return nullptr;
            // the catalog resolves the name, because the manifest is the only source of a record (§11.2, AD-17)
            const RecordType* record = m_catalog->find_record(item.native_name());
            // an unknown name declares no fields, which the checker already reported (§11.2, AD-17)
            if (record == nullptr)
                return nullptr;
            return record->key_field();
        }

        const RecordFieldType* ComponentEmitter::item_key_field(const RepeatSlot& slot) const {
            // the slot carries the repeat, whose element decides the key (§18.1, AD-13)
            return item_key_field_for(*slot.node);
        }

        std::string ComponentEmitter::item_type(const RepeatSlot& slot) const {
            // the item is the element of the source, which is what one row is built from (§8.1, §18.1)
            return cpp_type(repeat_element_type(*slot.node));
        }

        void ComponentEmitter::collect_body(const CheckedNode& node, std::size_t parent, std::vector<NodeSlot>& out, std::vector<std::size_t> path) {
            // the body node takes the next index, which names its local inside one row (§8.1, §18.1)
            const std::size_t index = m_body_count++;
            // the slot carries the path from the row root, which is how an update reaches this node (§18.1, AD-13)
            out.push_back({.index = index, .node = &node, .parent = parent, .row_path = path, .row_body = true});
            // the children follow in order, because a row nests exactly as the author wrote it (§8.1, §18.1)
            for (std::size_t position = 0; position < node.children.size(); position++) {
                // the extended path names this child under its parent, which is what an update walks (§18.1, AD-13)
                std::vector<std::size_t> child_path = path;
                // the position is appended, because the path is the chain of child positions (§8.1, §18.1)
                child_path.push_back(position);
                collect_body(*node.children.at(position), index, out, std::move(child_path));
            }
        }

        void ComponentEmitter::collect_context_menu_slots() {
            // every open-tree node is visited, because a field may carry a declaration at any depth (§8.3)
            for (const NodeSlot& slot : m_nodes) {
                // a node without a declaration contributes no rows (§8.3)
                if (slot.node->context_menu != nullptr)
                    collect_context_menu(*slot.node->context_menu, false);
            }
            // every row body is visited too, because a repeated field owns its own declaration (§8.3)
            for (const RepeatSlot& repeat : m_repeats) {
                // each body node is read on its own, because the row functions are a separate path (§18.1)
                for (const NodeSlot& slot : repeat.body) {
                    // a row field with a declaration contributes its rows under the row prefix (§8.3)
                    if (slot.node->context_menu != nullptr)
                        collect_context_menu(*slot.node->context_menu, true);
                }
            }
        }

        void ComponentEmitter::collect_context_menu(const CheckedNode& declaration, bool row_body) {
            // each row takes the next unique index, which names its handler in the unit (§8.3)
            for (const std::shared_ptr<CheckedNode>& child : declaration.children) {
                // an empty child carries no handler, which the checker already dropped (§8.3)
                if (child == nullptr)
                    continue;
                // the list position is recorded before the push, because the vector may move (§8.3)
                const std::size_t at = m_menu_slots.size();
                // the index starts after every open and row node, so no handler name collides (§8.3)
                const std::size_t index = m_nodes.size() + m_body_count + at;
                // the row joins the handler list, which the declaration owns rather than the layout (§8.3)
                m_menu_slots.push_back({.index = index, .node = child.get(), .parent = NO_PARENT, .row_path = {}, .conditional = NO_CONDITIONAL, .row_body = row_body});
                // the row remembers its slot, which the builder uses when it wires a local action (§8.3)
                m_menu_slot_of.emplace(child.get(), at);
            }
        }

        const CheckedProperty* ComponentEmitter::property_named(std::string_view name) const {
            // the declarations are scanned, because a component holds only a handful of them (§11.3)
            for (const CheckedProperty& property : m_component.properties) {
                // the name decides, so a reference resolves to exactly one declaration (§11.3)
                if (property.name == name)
                    return &property;
            }
            // a name that is not declared is a checker defect, because the checker already resolved it (§11.3)
            return nullptr;
        }

        const CheckedCommand* ComponentEmitter::command_named(std::string_view name) const {
            // the declarations are scanned, because a component holds only a handful of them (§18)
            for (const CheckedCommand& command : m_component.commands) {
                // the name decides, so a binding resolves to exactly one command (§18)
                if (command.name == name)
                    return &command;
            }
            // a name that is not declared is a checker defect, because the checker already resolved it (§18)
            return nullptr;
        }

        const CheckedGlobal* ComponentEmitter::global_named(std::string_view name) const {
            // the module values are scanned, because a file holds only a handful of them (§11.1)
            if (m_globals != nullptr)
                for (const CheckedGlobal& global : *m_globals) {
                    // the name decides, so a reference resolves to exactly one declaration (§11.1)
                    if (global.name == name)
                        return &global;
                }
            // a name that is not declared is a checker defect, because the checker already resolved it (§11.1)
            return nullptr;
        }

        ValueType ComponentEmitter::type_of(const Expression& expression) const {
            // a literal carries its own type, because its kind says what it is (§11.3)
            if (const auto* literal = dynamic_cast<const LiteralExpression*>(&expression)) {
                // the kind is mapped, which mirrors the checker's literal rule (§11.3)
                switch (literal->kind) {
                case LiteralExpression::Kind::Integer:
                    return scalar(TypeKind::Int);
                case LiteralExpression::Kind::Float:
                    return scalar(TypeKind::Float);
                case LiteralExpression::Kind::String:
                    return scalar(TypeKind::String);
                case LiteralExpression::Kind::Color:
                    return scalar(TypeKind::Color);
                case LiteralExpression::Kind::Length:
                    return scalar(TypeKind::Length);
                case LiteralExpression::Kind::Boolean:
                    return scalar(TypeKind::Bool);
                }
            }
            // a translation always produces a string, because that is what the catalog holds (§11.3)
            if (dynamic_cast<const TranslationExpression*>(&expression) != nullptr)
                return scalar(TypeKind::String);
            // an embedded image produces the immutable handle the render path takes (§6.4)
            if (dynamic_cast<const ImageExpression*>(&expression) != nullptr)
                return scalar(TypeKind::Image);
            // a bracketed list is the collection its first element declares, which is what the initialiser names (§8.1)
            if (const auto* array = dynamic_cast<const ArrayExpression*>(&expression)) {
                // an empty list names no element, and its value initialisation takes the type from the target (§8.1)
                if (array->elements.empty())
                    return ValueType::parameterized(TypeKind::Vector, error_type());
                // the first element decides, because the checker rejected a list whose elements disagree (§8.1)
                return ValueType::parameterized(TypeKind::Vector, type_of(*array->elements.front()));
            }
            // a reference resolves against the component, which is what a generated read needs (§11.3)
            if (const auto* reference = dynamic_cast<const PropertyExpression*>(&expression)) {
                // the signal parameters are read first, because a handler parameter shadows a property (§11.1, §11.3)
                for (const std::pair<std::string, ValueType>& parameter : m_signal_parameter_types) {
                    // the name decides, so a parameter types as the signal raised it (§11.3)
                    if (parameter.first == reference->name)
                        return parameter.second;
                }
                // a function parameter is read next, because a body parameter shadows a property (§11.1, §11.3)
                for (const std::pair<std::string, ValueType>& parameter : m_function_parameters) {
                    // the name decides, so a parameter types as the argument the call passes (§11.3)
                    if (parameter.first == reference->name)
                        return parameter.second;
                }
                // the declared property decides, because a property shadows a module-scoped value (§11.1, §11.3)
                const CheckedProperty* property = property_named(reference->name);
                if (property != nullptr)
                    return property->type;
                // a declared command types as the command it names, which a child binds (§18, AD-15)
                if (command_named(reference->name) != nullptr)
                    return scalar(TypeKind::Command);
                // a name no property declares may still be a module-scoped value, which types as its declaration (§11.1)
                const CheckedGlobal* global = global_named(reference->name);
                // a name neither declares is a checker defect, because the checker already resolved it (§11.3)
                return global != nullptr ? global->type : error_type();
            }
            // a conversion produces its target, which is the closed rule set (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression)) {
                // the target name maps onto a kind, which is how the checker reads it (§11.3)
                TypeKind target = TypeKind::Error;
                // a name the checker already reported is typed as nothing (§11.3)
                return builtin_conversion_target(conversion->target_type, target) ? scalar(target) : error_type();
            }
            // a binary application types through the same closed rules, which decides the operator (§11.3)
            if (const auto* binary = dynamic_cast<const BinaryExpression*>(&expression))
                return type_of(*binary->left).is(TypeKind::String) || type_of(*binary->right).is(TypeKind::String) ? scalar(TypeKind::String) : type_of(*binary->left).is_numeric() && type_of(*binary->right).is_numeric() ? scalar(TypeKind::Float) : error_type();
            // a unary application types through its operand, because only that is read (§11.3)
            if (const auto* unary = dynamic_cast<const UnaryExpression*>(&expression))
                return type_of(*unary->value).is(TypeKind::Bool) ? scalar(TypeKind::Bool) : error_type();
            // a grouping contributes nothing, so its inner expression types the whole (§11.3)
            if (const auto* grouping = dynamic_cast<const GroupingExpression*>(&expression))
                return type_of(*grouping->inner);
            // a call to a declared function carries the declared return type (§11.1)
            if (const auto* call = dynamic_cast<const CallExpression*>(&expression); call != nullptr && m_file_names.functions.contains(call->function) && m_functions != nullptr)
                for (const CheckedFunction& function : *m_functions)
                    if (function.name == call->function)
                        return function.return_type;
            // a construction types as the record its written name declares, which the checker resolved (§11.1)
            if (const auto* construction = dynamic_cast<const RecordConstructionExpression*>(&expression))
                return m_catalog == nullptr ? error_type() : resolve_type_name(construction->type_name, *m_catalog);
            // a shape the checker already rejected cannot be typed here, which is safe because it blocked (§11.3)
            return error_type();
        }

        void ComponentEmitter::emit_header() {
            // the header output is the active target, which the line helper appends to (§14.1)
            m_output = &m_header;
            // every generated file starts with its provenance, which is what the generator owns (§14, AD-03a)
            line(0, "// generated from " + m_class + ".ui, do not edit (§14, AD-03a)");
            line(0, "#pragma once");
            line(0, "");
            line(0, "#include <functional>");
            // the owning pointer needs the memory header, which is in every header (§14.1)
            line(0, "#include <memory>");
            // the string signatures need the string header, which is in every header (§14.1)
            line(0, "#include <string>");
            // a collection signature needs the vector header, which only a collection component has (§8.1, §14.1)
            if (m_uses_vector)
                line(0, "#include <vector>");
            // a repeat materializes keyed rows, so the facade names the view and the key (§18.1, AD-13)
            if (!m_repeats.empty())
                line(0, "#include \"albor/model/keyed_view.h\"");
            // a repeat under a viewport names the windowed view as well (§8.2, AD-13)
            if (std::any_of(m_repeats.begin(), m_repeats.end(), [](const RepeatSlot& slot) { return slot.virtualized; }))
                line(0, "#include \"albor/model/scrollable_rows.h\"");
            line(0, "");
            // each record the component names pulls the manifest header the glue generator wrote (§11.2, AD-17)
            for (const std::string& header : m_record_headers)
                line(0, "#include \"" + header + "\"");
            // a colour signature pulls the paint header, which only a colour component needs (§14.1)
            if (m_uses_color)
                line(0, "#include \"albor/core/paint.h\"");
            // an image signature pulls the handle header, which the facade type names (§6.4)
            if (m_uses_image)
                line(0, "#include \"albor/render/image_resource.h\"");
            // the text engine parameter pulls its header, which every component takes (§14.1)
            line(0, "#include \"albor/text/text_engine.h\"");
            // the base class pulls the component header, which every facade inherits (§14.1)
            line(0, "#include \"albor/ui/component.h\"");
            line(0, "");
            line(0, "namespace albor");
            line(0, "{");
            // a command is a pointer in the facade, so a forward declaration is all a signature needs (§18.1, AD-15)
            if (m_uses_command)
                line(1, "class Command;");
            // the data types a snapshot carries are declared ahead, which keeps the signatures compilable (§13.2)
            if (!m_data_declarations.empty()) {
                line(1, "// the application data types a snapshot carries, which the facade declares ahead rather than includes (§11.2, AD-17)");
                // each declared type is forwarded once, which is all a shared pointer signature needs (§11.2, §13.2)
                for (const std::string& forward : m_data_declarations)
                    line(1, "struct " + forward + ";");
                // the blank closes the forward section, which separates it from the class (§14.1)
                line(0, "");
            }
            // the records the file declares in ui are emitted here, which keeps one definition behind a guard (§11.1)
            for (const RecordType* record : m_ui_structs) {
                // the guard macro is named after the record, so a second header that emits it is skipped (§11.1)
                const std::string guard = "ALBOR_GENERATED_STRUCT_" + record->name;
                // the provenance names the record, which is what a reader of the header sees (§11.1)
                line(1, "// the " + record->name + " record the file declares in ui, which the facade carries by value (§11.1)");
                // the guard opens, so a translation unit that includes two headers defining it takes one (§11.1)
                line(1, "#ifndef " + guard);
                line(1, "#define " + guard);
                // the struct is declared with its fields, which is the shape a field read walks (§11.1)
                line(1, "struct " + record->name);
                line(1, "{");
                // each field renders its C++ type and name, which is what the definition holds (§11.1)
                for (const RecordFieldType& field : record->fields)
                    line(2, cpp_type(field.type) + " " + field.name + ";");
                // the struct closes, which is the whole definition (§11.1)
                line(1, "};");
                // the guard closes, so the definition is taken at most once per translation unit (§11.1)
                line(1, "#endif");
                // the blank separates one record from the next (§11.1)
                line(0, "");
            }
            // the enums the file declares in ui are emitted here, which keeps one definition behind a guard (§11.1)
            for (const NamedValueSet* set : m_ui_enums) {
                // the guard macro is named after the set, so a second header that emits it is skipped (§11.1)
                const std::string guard = "ALBOR_GENERATED_ENUM_" + set->name;
                // the provenance names the set, which is what a reader of the header sees (§11.1)
                line(1, "// the " + set->name + " enum the file declares in ui, which a property of it holds one member of (§11.1)");
                // the guard opens, so a translation unit that includes two headers defining it takes one (§11.1)
                line(1, "#ifndef " + guard);
                line(1, "#define " + guard);
                // the enum is declared with its members, which is the closed set a value may take (§11.1)
                line(1, "enum class " + set->name);
                line(1, "{");
                // each member renders as an enumerator, which is the name the written form matches (§11.1)
                for (std::size_t index = 0; index < set->members.size(); ++index) {
                    // a trailing comma keeps the last member from needing special casing (§11.1)
                    line(2, set->members[index].code + ",");
                }
                // the enum closes, which is the whole definition (§11.1)
                line(1, "};");
                // the guard closes, so the definition is taken at most once per translation unit (§11.1)
                line(1, "#endif");
                // the blank separates one set from the next (§11.1)
                line(0, "");
            }
            line(1, "// the concrete facade of the " + m_class + " component, which hides its generated body (§14.1, AD-03)");
            line(1, "class " + m_class + " final : public Component");
            line(1, "{");
            line(1, "public:");
            line(2, "// build the component over the engines its body reads, which constructs the whole tree (§14.1)");
            line(2, m_class + "(BindingEngine* engine, TextEngine* text_engine, std::string explicit_id = {});");
            line(0, "");
            line(2, "// destroy the component, which tears down the tree the body owns (§14.1)");
            line(2, "~" + m_class + "() override;");
            line(0, "");
            // every property contributes a read and a write, which is what a host binds against (§14.1)
            for (const CheckedProperty& property : m_component.properties) {
                // the accessor name is the shared C++ name of the property (§14.1)
                const std::string& name = m_property_names.at(property.name);
                // a large value is handed out by reference, which avoids a copy on the read path (§14.1)
                const std::string ret = read_return_type(property.type);
                line(2, "// hand out the current value of the " + property.name + " property, which reads the reactive value (§14.1, §7.1)");
                line(2, "[[nodiscard]] " + ret + " " + name + "() const;");
                line(0, "");
                line(2, "// replace the value of the " + property.name + " property, which drives the bindings that read it (§14.1, §7.1)");
                line(2, "void set_" + name + "(" + cpp_type(property.type) + " value);");
                line(0, "");
            }
            // every command contributes the pointer a host binds its work to, which every child shares (§18.1, AD-15)
            for (const CheckedCommand& command : m_component.commands) {
                // the accessor name is the sanitised declaration name behind the command (§18)
                const std::string& name = m_command_names.at(command.name);
                line(2, "// hand out the " + command.name + " command, which every bound child shares (§18.1, AD-15)");
                line(2, "[[nodiscard]] Command* command_" + name + "() const;");
                line(0, "");
            }
            // every signal contributes a slot, which is how a host receives an invocation (§8.3)
            for (const CheckedSignal& signal : m_component.signals) {
                // the slot name is the shared C++ name of the signal (§14.1)
                const std::string& name = m_signal_names.at(signal.name);
                // the parameters are rendered as the C++ list, which the handler signature needs (§14.1)
                std::string params;
                // each parameter appends its own text, which is the declaration order (§11.3)
                for (const ValueType& parameter : signal.parameter_types) {
                    // a comma joins the earlier parameters, which is how a signature reads (§11.3)
                    if (!params.empty())
                        params += ", ";
                    // the type is the C++ spelling of a checked scalar (§11.3)
                    params += cpp_type(parameter);
                }
                line(2, "// install the work a " + signal.name + " invocation reports, which the generated handler runs (§14.1, §8.3)");
                line(2, "void set_on_" + name + "(std::function<void(" + params + ")> handler);");
                line(0, "");
            }
            line(1, "private:");
            line(2, "// the generated body, which owns the widget tree and the bindings (§14.1, AD-03)");
            line(2, "struct Impl;");
            line(0, "");
            line(2, "// the owned body, which the whole facade hides (§14.1, AD-03)");
            line(2, "std::unique_ptr<Impl> m_impl;");
            line(1, "};");
            line(0, "} // namespace albor");
        }

        void ComponentEmitter::emit_functions() {
            // a file with no function declares nothing here, which keeps the unit small (§11.1)
            if (m_functions == nullptr || m_functions->empty())
                return;
            // the signature of each function is built once, which the forward declaration shares (§11.1)
            std::vector<std::string> signatures;
            signatures.reserve(m_functions->size());
            for (std::size_t index = 0; index < m_functions->size(); index++) {
                const CheckedFunction& function = m_functions->at(index);
                // the types are the resolved ones, which the record header already declares (§11.1)
                std::string signature = cpp_type(function.return_type) + " " + m_file_names.functions.at(function.name) + "(";
                for (std::size_t parameter = 0; parameter < function.parameters.size(); parameter++) {
                    // a comma joins the earlier parameters, which is how a C++ parameter list reads (§11.1)
                    if (parameter != 0)
                        signature += ", ";
                    // the parameter name is the generated one, which the signature and the body share (§11.1)
                    signature += cpp_type(function.parameters.at(parameter).second) + " " + m_file_names.parameters.at(index).at(parameter);
                }
                // the list is closed, which is what the forward declaration and the definition both need (§11.1)
                signature += ")";
                signatures.push_back(std::move(signature));
            }
            // a forward declaration precedes every definition, because a function may call one written after it (§11.1)
            for (const std::string& signature : signatures)
                line(0, "[[maybe_unused]] static " + signature + ";");
            // each definition follows, which is what a call site below then reaches (§11.1)
            for (std::size_t index = 0; index < m_functions->size(); index++) {
                const CheckedFunction& function = m_functions->at(index);
                line(0, "");
                // the guard keeps one definition when two components share one unit (§11.1, AD-03b)
                line(0, "#ifndef ALBOR_GENERATED_FN_" + function.name);
                line(0, "#define ALBOR_GENERATED_FN_" + function.name);
                // the parameters are published, so a reference inside the body reads the argument by name (§11.1)
                m_function_parameters.clear();
                m_function_parameter_names.clear();
                for (std::size_t parameter = 0; parameter < function.parameters.size(); parameter++) {
                    // the written name and type let the body resolve the argument (§11.1)
                    m_function_parameters.push_back(function.parameters.at(parameter));
                    // the generated name is what the body emits for that argument (§11.1)
                    m_function_parameter_names.emplace(function.parameters.at(parameter).first, m_file_names.parameters.at(index).at(parameter));
                }
                // the body is a single return, which is the whole of the computation in this form (§11.1)
                line(0, "[[maybe_unused]] static " + signatures.at(index) + " {");
                // a body with no return expression is empty, which the checker already allowed (§11.1)
                if (function.return_value != nullptr)
                    line(1, "return " + emit_expression(*function.return_value) + ";");
                line(0, "}");
                // the parameters are cleared, because the next body binds its own (§11.1)
                m_function_parameters.clear();
                m_function_parameter_names.clear();
                line(0, "#endif");
            }
        }

        void ComponentEmitter::emit_globals() {
            // a file with no module-scoped value declares nothing here, which keeps the unit small (§11.1)
            if (m_globals == nullptr || m_globals->empty())
                return;
            for (const CheckedGlobal& global : *m_globals) {
                line(0, "");
                // the guard keeps one definition when two components share one unit (§11.1, AD-03b)
                line(0, "#ifndef ALBOR_GENERATED_GLOBAL_" + global.name);
                line(0, "#define ALBOR_GENERATED_GLOBAL_" + global.name);
                // the value is a file-level static, because a component instance does not hold it (§11.1)
                line(0, "[[maybe_unused]] static const " + cpp_type(global.type) + " " + m_file_names.globals.at(global.name) + " = " + emit_expression(*global.value) + ";");
                line(0, "#endif");
            }
        }

        void ComponentEmitter::emit_source() {
            // the implementation output is the active target, which the line helper appends to (§14.1)
            m_output = &m_source;
            line(0, "// generated from " + m_class + ".ui, do not edit (§14, AD-03a)");
            line(0, "");
            line(0, "#include \"" + m_stem + ".h\"");
            line(0, "");
            // the printing helpers need them, which only a number or colour to text conversion reaches (§11.3)
            if (m_uses_color_helper || m_uses_float_helper) {
                line(0, "#include <array>");
                line(0, "#include <cstdio>");
                line(0, "#include <cstdlib>");
                line(0, "#include <cstring>");
            }
            // the signal slots need the functional header, which a signal component reaches (§8.3)
            if (m_has_signals)
                line(0, "#include <functional>");
            // the owning pointers need the memory header, which the builder uses (§8.1)
            line(0, "#include <memory>");
            // a canvas line primitive names a span, which the generated unit includes itself (§6.4)
            if (m_uses_canvas)
                line(0, "#include <span>");
            // the text types need the string header, which every generated file uses (§14.1)
            line(0, "#include <string>");
            // the move calls need the utility header, which the setters use (§14.1)
            line(0, "#include <utility>");
            line(0, "");
            std::vector<std::string> project_headers;
            // an embedded asset is reached through the per-source accessors, which the unit includes (§6.4)
            if (m_assets.has_source())
                project_headers.push_back(m_assets.header_name());
            // the emits above only need the cstdio section, so the project section is the tree's (§14.1)
            if (m_uses_canvas)
                project_headers.push_back("albor/core/geometry.h");
            // a colour emission needs the paint header, which only a colour component reaches (§14.1)
            if (m_uses_color)
                project_headers.push_back("albor/core/paint.h");
            // an alignment emission names an enumerator, which the align header declares (§14.1, §8.2)
            if (m_uses_align)
                project_headers.push_back("albor/core/align.h");
            // a translated emission resolves through the catalogue, which only a translated component needs (§9.2)
            if (m_uses_i18n)
                project_headers.push_back("albor/i18n/catalog.h");
            // an invocation needs the command definition, which the forward declaration only names (§18.1, AD-15)
            if (m_uses_command)
                project_headers.push_back("albor/commands/command.h");
            // the widget headers join the set, because each constructed class must be declared (§14.1)
            for (const NodeSlot& slot : m_nodes) {
                // the widget info of the element names the header to include (§14.1)
                const WidgetInfo& info = info_of(std::string_view(slot.node->element_type));
                // the header is added once, because the set deduplicates (§14.1)
                project_headers.push_back(std::string(info.header));
            }
            // a repeat body builds widgets inside the row functions, so its headers join the set (§18.1, AD-13)
            for (const RepeatSlot& repeat : m_repeats)
                // each body node contributes its header, because the row functions construct it (§11.3)
                for (const NodeSlot& slot : repeat.body)
                    // the widget info of the element names the header to include (§14.1)
                    project_headers.push_back(std::string(info_of(std::string_view(slot.node->element_type)).header));
            // a declaration's builder names the menu and its rows, so both headers join the set (§8.3)
            if (m_uses_context_menu) {
                // the menu owns the card, the separators and the activation hook (§8.3)
                project_headers.push_back("albor/widgets/menu.h");
                // the row carries the label, the command and the local action (§8.3)
                project_headers.push_back("albor/widgets/menu_item.h");
            }
            // the engine type needs its header, which every widget body uses (§14.1)
            project_headers.push_back("albor/runtime/binding_engine.h");
            // the property type needs its header, which every body uses (§14.1)
            project_headers.push_back("albor/runtime/property.h");
            // the text engine type needs its header, which a label body uses (§14.1)
            if (m_uses_text_engine)
                project_headers.push_back("albor/text/text_engine.h");
            // the base class needs its header, which every facade inherits (§14.1)
            project_headers.push_back("albor/ui/component.h");
            // the set is sorted, because generated includes must be canonical (§14.1)
            std::sort(project_headers.begin(), project_headers.end());
            // the set is deduplicated, because a repeated element includes its header once (§14.1)
            project_headers.erase(std::unique(project_headers.begin(), project_headers.end()), project_headers.end());
            // the project includes are emitted in canonical order, which is what the build checks (§14.1)
            for (const std::string& header : project_headers)
                line(0, "#include \"" + header + "\"");
            line(0, "");
            line(0, "namespace albor");
            line(0, "{");
            // the file-level functions and values come first, because an evaluator or a handler below reads them (§11.1)
            emit_functions();
            emit_globals();
            // the printing helpers come first, because an evaluator below may call one (§11.3)
            if (m_uses_float_helper)
                emit_float_helper();
            if (m_uses_color_helper)
                emit_color_helper();
            emit_body();
            emit_lifecycle();
            emit_accessors();
            emit_build();
            emit_evaluators();
            emit_computes();
            emit_handlers();
            emit_draw_bodies();
            // the row functions belong to this unit, which is why they are emitted inside it (§18.1, AD-13)
            emit_repeat_row_functions_all();
            // each repeat emits its evaluator, which is what a source change calls (§18.1, AD-13)
            for (const RepeatSlot& slot : m_repeats) {
                // the suffix names every member of this repeat, which keeps them unique across repeats (§18.1)
                const std::string at = "_" + std::to_string(slot.index);
                line(0, "");
                line(1, "std::vector<" + item_type(slot) + "> " + m_class + "::Impl::evaluate_repeat" + at + "(void* raw) {");
                line(2, "// the body is recovered from the context, which keeps the row path allocation free (§13.3)");
                line(2, "auto* self = static_cast<Impl*>(raw);");
                m_object = "self";
                line(2, "// the source is read once, because the rows reconcile against that one value (§18.1)");
                line(2, "const std::vector<" + item_type(slot) + "> value = " + repeat_source_expression(slot) + ";");
                // a guarded repeat reconciles through its entry point, because its view may be absent (§11.1, §18.1)
                if (slot.parent_conditional != NO_CONDITIONAL)
                    line(2, "self->reconcile" + at + "();");
                // a windowed repeat borrows a body member, because the rows outlive this frame's local (§8.2, AD-13)
                else if (slot.virtualized) {
                    line(2, "// the source is stored in the body, because the rows borrow it past this call (§8.2)");
                    line(2, "self->m_repeat_items" + at + " = value;");
                    line(2, "self->m_repeat" + at + "->set_items(self->m_repeat_items" + at + ");");
                    // a list re-reads its row count, because a source change may have grown or shrunk it (§18.3)
                    if (slot.list_host)
                        line(2, "self->m_node_" + std::to_string(slot.parent) + "->set_item_count(self->m_repeat_items" + at + ".size());");
                }
                // an unwindowed repeat reconciles the whole container, because every item has a row (§18.1, AD-13)
                else
                    line(2, "self->reconcile" + at + "();");
                line(2, "// the value is returned, which the engine stores as the bound value (§13.3)");
                line(2, "return value;");
                line(1, "}");
                m_object.clear();
            }
            // each repeat emits its reconcile entry points, which are what the source binding calls (§18.1, AD-13)
            for (const RepeatSlot& slot : m_repeats) {
                // the suffix names every member of this repeat, which keeps them unique across repeats (§18.1)
                const std::string at = "_" + std::to_string(slot.index);
                line(0, "");
                line(1, "void " + m_class + "::Impl::reconcile" + at + "() {");
                reconcile(slot);
                line(1, "}");
            }
            // each conditional emits its build, update and evaluator, which is what a condition change calls (§11.1)
            for (const ConditionalSlot& slot : m_conditionals) {
                // the suffix names every function of this conditional (§11.1)
                const std::string at = "_" + std::to_string(slot.index);
                line(0, "");
                line(1, "bool " + m_class + "::Impl::evaluate_conditional" + at + "(void* raw) {");
                line(2, "// the body is recovered from the context, which keeps the path allocation free (§13.3)");
                line(2, "auto* self = static_cast<Impl*>(raw);");
                m_object = "self";
                line(2, "// the condition is read once, which is what decides whether the body exists (§11.1)");
                line(2, "const bool value = " + conditional_condition(slot, "self") + ";");
                // a nested conditional also needs its guard to hold, because its body sits inside its parent's (§11.1)
                if (slot.parent_conditional != NO_CONDITIONAL) {
                    line(2, "// a nested body exists only while its enclosing body exists (§11.1)");
                    line(2, "self->update_conditional" + at + "(self->m_cond_present_" + std::to_string(slot.parent_conditional) + " && value);");
                }
                else {
                    line(2, "// the body settles against the fresh condition, which rebuilds or destroys it (§11.1)");
                    line(2, "self->update_conditional" + at + "(value);");
                }
                line(2, "// the value is returned, which the engine stores as the bound value (§13.3)");
                line(2, "return value;");
                line(1, "}");
                m_object.clear();
                emit_conditional_build(slot);
                emit_conditional_update(slot);
            }
            line(0, "} // namespace albor");
        }

        void ComponentEmitter::emit_body() {
            line(1, "// the generated body of " + m_class + ", which owns the widget tree and the bindings (§14.1, AD-03)");
            line(1, "struct " + m_class + "::Impl");
            line(1, "{");
            line(2, "// the owning facade, which the body registers through (§7.2)");
            line(2, m_class + "* owner = nullptr;");
            line(0, "");
            // the text engine is stored only when a label reads it, which keeps the body tight (§9.1)
            if (m_uses_text_engine) {
                line(2, "// the text engine the labels measure through, which the application owns (§9.1)");
                line(2, "TextEngine* text_engine = nullptr;");
                line(0, "");
            }
            // each property becomes a reactive member, which holds its current value (§7.2)
            for (const CheckedProperty& property : m_component.properties) {
                // the member name is the shared C++ name behind the accessor (§14.1)
                const std::string& name = m_property_names.at(property.name);
                line(2, "// the property behind " + property.name + ", which the bindings read (§7.2)");
                // a literal default initialises the member, which is what the facade presents at once (§14.1)
                if (property.has_default && property.default_dependencies.empty()) {
                    // the default expression is rendered as a member initializer, which the literal decides (§14.1)
                    line(2, "Property<" + cpp_type(property.type) + "> m_" + name + "{" + emit_expression(*property.default_value) + "};");
                }
                // any other default is installed by the builder, so the member starts empty (§7.2)
                else {
                    line(2, "Property<" + cpp_type(property.type) + "> m_" + name + ";");
                }
                line(0, "");
            }
            // each command becomes an owned object, which every bound child shares (§18.1, AD-15)
            for (const CheckedCommand& command : m_component.commands) {
                // the member name is the sanitised declaration name behind the accessor (§18)
                const std::string& name = m_command_names.at(command.name);
                line(2, "// the " + command.name + " command, which every consumer binds rather than copies (§18.1)");
                line(2, "std::unique_ptr<Command> m_command_" + name + ";");
                line(0, "");
            }
            // each widget becomes an owned pointer member, which the evaluators write through (§8.1)
            for (const NodeSlot& slot : m_nodes) {
                // the class name is the constructed type, which decides the pointer type (§8.1)
                const std::string class_name = info_of(std::string_view(slot.node->element_type)).class_name;
                line(2, "// the " + slot.node->element_type + " node, which the bindings write through (§8.1)");
                line(2, std::string(class_name) + "* m_node_" + std::to_string(slot.index) + " = nullptr;");
                line(0, "");
            }
            // a canvas tracks its two dimensions, which the intrinsic size combines (§11.3)
            for (const NodeSlot& slot : m_nodes) {
                // only a canvas carries the tracks, because its size is declared not measured (§11.3)
                if (slot.node->element_type != "Canvas")
                    continue;
                line(2, "// the declared canvas width, which the intrinsic size reads (§11.3)");
                line(2, "float m_canvas_w_" + std::to_string(slot.index) + " = 0.0f;");
                line(2, "// the declared canvas height, which the intrinsic size reads (§11.3)");
                line(2, "float m_canvas_h_" + std::to_string(slot.index) + " = 0.0f;");
                line(0, "");
            }
            // a scroll view tracks its two viewport extents, which one setter combines (§11.3)
            for (const NodeSlot& slot : m_nodes) {
                // the scroll view and the list carry the tracks, which one extent combines (§11.3)
                if (slot.node->element_type != "ScrollView" && slot.node->element_type != "ListBox")
                    continue;
                line(2, "// the declared viewport width, which the viewport extent combines (§11.3)");
                line(2, "float m_viewport_w_" + std::to_string(slot.index) + " = 0.0f;");
                line(2, "// the declared viewport height, which the viewport extent combines (§11.3)");
                line(2, "float m_viewport_h_" + std::to_string(slot.index) + " = 0.0f;");
                line(0, "");
            }
            // a slider tracks its two bounds, which the range setter combines (§11.3)
            for (const NodeSlot& slot : m_nodes) {
                // only a slider carries the tracks, because a range is written as bounds (§11.3)
                if (slot.node->element_type != "Slider")
                    continue;
                // a bound the author did not write keeps the widget default, which is zero to one (§8)
                bool wrote_min = false;
                bool wrote_max = false;
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    wrote_min = wrote_min || assignment.name == "min";
                    wrote_max = wrote_max || assignment.name == "max";
                }
                line(2, "// the lower bound, which defaults to the widget range when the author wrote none (§8)");
                line(2, "float m_slider_min_" + std::to_string(slot.index) + " = 0.0f;");
                line(2, "// the upper bound, which defaults to the widget range when the author wrote none (§8)");
                line(2, "float m_slider_max_" + std::to_string(slot.index) + (wrote_max ? " = 0.0f;" : " = 1.0f;"));
                line(0, "");
            }
            // each bound assignment becomes a sink property, which the engine keeps current (§13.3)
            for (const NodeSlot& slot : m_nodes) {
                // the sinks are walked per assignment, which matches the builder's order (§13.3)
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // an assignment with no sources is applied directly, so it needs no sink (§13.3)
                    if (assignment.dependencies.empty())
                        continue;
                    // a bound offset writes the widget's own property, so a sink would only detach it (§7.3, AD-24)
                    if (slot.node->element_type == "ScrollView" && assignment.name == "offset")
                        continue;
                    // the sink name is the composite of the node and the property (§13.3)
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "// the sink behind the " + assignment.name + " assignment, which the engine keeps current (§13.3)");
                    line(2, "Property<" + cpp_type(assignment.type) + "> " + sink + ";");
                    line(0, "");
                }
            }
            // each signal becomes a slot, which the generated handler invokes (§8.3)
            for (const CheckedSignal& signal : m_component.signals) {
                // the slot name is the shared C++ name of the signal (§14.1)
                const std::string& name = m_signal_names.at(signal.name);
                std::string params;
                // each parameter appends its own text, which is the declaration order (§11.3)
                for (const ValueType& parameter : signal.parameter_types) {
                    // a comma joins the earlier parameters, which is how a signature reads (§11.3)
                    if (!params.empty())
                        params += ", ";
                    // the type is the C++ spelling of a checked scalar (§11.3)
                    params += cpp_type(parameter);
                }
                line(2, "// the slot behind " + signal.name + ", which the generated handler invokes (§8.3)");
                line(2, "std::function<void(" + params + ")> m_on_" + name + ";");
                line(0, "");
            }
            // each repeat declares its view and its row functions, which is what materializes a row (§18.1, AD-13)
            if (!m_repeats.empty())
                emit_repeat_members();
            // each conditional declares its body nodes, root and condition, which is what materializes a body (§11.1)
            if (!m_conditionals.empty())
                emit_conditional_members();
            // each canvas body node declares row local tracks, because every row owns its own (§11.3, §18.1)
            for (const RepeatSlot& slot : m_repeats) {
                // the body is walked per node, because only a canvas publishes two dimensions (§11.3, §18.1)
                for (const NodeSlot& body : slot.body) {
                    // a canvas row needs the two tracks, because its setter takes one size (§11.3, §18.1)
                    if (body.node->element_type != "Canvas")
                        continue;
                    line(0, "");
                    line(2, "// the canvas tracks of this row node, which every row owns separately (§11.3, §18.1)");
                    line(2, "float m_row_canvas_w_" + std::to_string(body.index) + " = 0.0f;");
                    line(2, "float m_row_canvas_h_" + std::to_string(body.index) + " = 0.0f;");
                }
            }
            line(0, "");
            line(2, "// build the whole tree and install the bindings, which runs once (§14.1)");
            line(2, "void build();");
            // a blank line separates each declaration, which keeps the body readable (§14.1)
            for (const NodeSlot& slot : m_nodes) {
                // the evaluator is walked per assignment, which names it after the property (§13.3)
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // a constant assignment has no evaluator, because the builder applies it directly (§13.3)
                    if (assignment.dependencies.empty())
                        continue;
                    // the declaration reads after a blank, which separates it from the previous one (§14.1)
                    line(0, "");
                    const std::string evaluator = "evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "// evaluate the " + assignment.name + " into the widget and the sink, which is the binding body (§13.3)");
                    line(2, "static " + cpp_type(assignment.type) + " " + evaluator + "(void* raw);");
                }
            }
            // each bound default declares its evaluator, which the property thunk runs (§13.3)
            for (const CheckedProperty& property : m_component.properties) {
                // a default with no sources has no evaluator, because the builder applies it directly (§13.3)
                if (!property.has_default || property.default_dependencies.empty())
                    continue;
                // the declaration reads after a blank, which separates it from the previous one (§14.1)
                line(0, "");
                // the evaluator is named after the property, which the builder registered (§13.3)
                const std::string& name = m_property_names.at(property.name);
                line(2, "// evaluate the default of " + property.name + ", which recomputes it when a source changes (§13.3)");
                line(2, "static " + cpp_type(property.type) + " compute_" + name + "(void* raw);");
            }
            // each handler declares its body, which the wiring runs (§11.3)
            for (const NodeSlot* slot : handler_slots()) {
                // the handler is walked per attachment, which wires it after the node is built (§11.3)
                for (const CheckedHandler& handler : slot->node->handlers) {
                    // the declaration reads after a blank, which separates it from the previous one (§14.1)
                    line(0, "");
                    const std::string handle = handler_name(*slot, handler.name);
                    line(2, "// run the " + handler.name + " body, which is what the written handler does (§11.3)");
                    line(2, "static void " + handle + "(void* raw" + handler_signature(slot->node->element_type, handler.name) + ");");
                }
            }
            // a canvas with a draw block declares its body, which the wiring runs (§6.4)
            for (const NodeSlot& slot : m_nodes) {
                // a node with no draw block declares nothing, because it paints itself (§6.4)
                if (slot.node->draw_calls.empty())
                    continue;
                // the declaration reads after a blank, which separates it from the previous one (§14.1)
                line(0, "");
                line(2, "// draw the canvas content, which is what the written draw block does (§6.4)");
                line(2, "static void draw_" + std::to_string(slot.index) + "_body(void* raw, RenderContext& context);");
            }
            line(1, "};");
        }

        void ComponentEmitter::emit_lifecycle() {
            line(0, "");
            line(1, m_class + "::" + m_class + "(BindingEngine* engine, TextEngine* text_engine, std::string explicit_id) :");
            line(1, "    Component(engine, std::move(explicit_id)), m_impl(std::make_unique<Impl>()) {");
            line(2, "// the body needs the facade, which owns the widgets and the bindings (§14.1)");
            line(2, "m_impl->owner = this;");
            // the text engine is handed over only when a label reads it, which the body needs (§9.1)
            if (m_uses_text_engine) {
                line(2, "// the body measures labels through the engine, which the application owns (§9.1)");
                line(2, "m_impl->text_engine = text_engine;");
            }
            // a component with no label never reads the engine, which marks the parameter used (§9.1)
            else {
                line(2, "// no label reads the engine, so the parameter stays unused (§9.1)");
                line(2, "(void)text_engine;");
            }
            line(2, "// the tree and bindings are installed once, at construction (§14.1)");
            line(2, "m_impl->build();");
            line(1, "}");
            line(0, "");
            line(1, m_class + "::~" + m_class + "() = default;");
        }

        void ComponentEmitter::emit_accessors() {
            // each property contributes its read and its write, which the host uses (§14.1)
            for (const CheckedProperty& property : m_component.properties) {
                // the accessor name is the shared C++ name of the property (§14.1)
                const std::string& name = m_property_names.at(property.name);
                // the read returns a reference for a large value, which avoids a copy (§14.1)
                const std::string ret = read_return_type(property.type);
                line(0, "");
                line(1, ret + " " + m_class + "::" + name + "() const {");
                line(2, "// the value is read through the body, which the facade hides (§14.1)");
                line(2, "return m_impl->m_" + name + ".get();");
                line(1, "}");
                line(0, "");
                line(1, "void " + m_class + "::set_" + name + "(" + cpp_type(property.type) + " value) {");
                line(2, "// the imperative write drives the bindings that read it, which the engine settles (§7.1)");
                line(2, "m_impl->m_" + name + ".set(std::move(value));");
                line(1, "}");
            }
            // each command hands out the object its consumers share, which the host installs work on (§18.1, AD-15)
            for (const CheckedCommand& command : m_component.commands) {
                // the accessor name is the sanitised declaration name behind the command (§18)
                const std::string& name = m_command_names.at(command.name);
                line(0, "");
                line(1, "Command* " + m_class + "::command_" + name + "() const {");
                line(2, "// the body owns the command, so the accessor hands out the pointer every child holds (§18.1)");
                line(2, "return m_impl->m_command_" + name + ".get();");
                line(1, "}");
            }
            // each signal contributes its slot, which the host wires (§8.3)
            for (const CheckedSignal& signal : m_component.signals) {
                // the slot name is the shared C++ name of the signal (§14.1)
                const std::string& name = m_signal_names.at(signal.name);
                std::string params;
                // each parameter appends its own text, which is the declaration order (§11.3)
                for (const ValueType& parameter : signal.parameter_types) {
                    // a comma joins the earlier parameters, which is how a signature reads (§11.3)
                    if (!params.empty())
                        params += ", ";
                    // the type is the C++ spelling of a checked scalar (§11.3)
                    params += cpp_type(parameter);
                }
                line(0, "");
                line(1, "void " + m_class + "::set_on_" + name + "(std::function<void(" + params + ")> handler) {");
                line(2, "// the slot is stored, which the generated handler invokes (§8.3)");
                line(2, "m_impl->m_on_" + name + " = std::move(handler);");
                line(1, "}");
            }
        }

        void ComponentEmitter::emit_build() {
            line(0, "");
            line(1, "void " + m_class + "::Impl::build() {");
            // the engine is resolved once, which every widget construction below takes (§7.2)
            if (m_build_needs_engine) {
                line(2, "// the engine settles the registered properties, which the widgets read (§7.2)");
                line(2, "BindingEngine* const engine = owner->engine();");
                line(0, "");
            }
            // every property joins the component scope, which gives it an identifier (§7.2)
            for (const CheckedProperty& property : m_component.properties) {
                // the member name is the shared C++ name of the property (§7.2)
                const std::string& name = m_property_names.at(property.name);
                line(2, "// the property joins the component scope, which gives it a unique id (§7.2)");
                line(2, "owner->register_property(m_" + name + ");");
            }
            // every command is built before the widgets that bind it (§18.1, AD-15)
            for (const CheckedCommand& command : m_component.commands) {
                // the member name is the sanitised declaration name behind the accessor (§18)
                const std::string& name = m_command_names.at(command.name);
                line(2, "// the " + command.name + " command is built once, so every consumer shares one label and enablement (§18.1)");
                line(2, "m_command_" + name + " = std::make_unique<Command>(" + emit_string_literal(m_class + "." + command.name) + ", " + emit_string_literal(command.label) + ");");
            }
            // every sink joins the scope too, which the binding engine keys on (§13.3)
            for (const NodeSlot& slot : m_nodes) {
                // the sink is walked per assignment, which matches the registration order (§13.3)
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // a constant assignment has no sink, because the builder applies it directly (§13.3)
                    if (assignment.dependencies.empty())
                        continue;
                    // a bound offset has no sink, because it is the widget property that is bound (§7.3, AD-24)
                    if (slot.node->element_type == "ScrollView" && assignment.name == "offset")
                        continue;
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "// the sink joins the component scope, which gives the binding a unique id (§13.3)");
                    line(2, "owner->register_property(" + sink + ");");
                }
            }
            // each conditional condition joins the scope too, which the binding engine keys on (§13.3)
            for (const ConditionalSlot& conditional : m_conditionals) {
                // the suffix names the condition member of this conditional (§11.1)
                const std::string at = "_" + std::to_string(conditional.index);
                line(2, "// the condition joins the component scope, which gives the binding a unique id (§13.3)");
                line(2, "owner->register_property(m_cond" + at + ");");
            }
            // a default that reads no source is computed once, which is what the builder owns (§14.1)
            for (const CheckedProperty& property : m_component.properties) {
                // the member name is the shared C++ name of the property (§14.1)
                const std::string& name = m_property_names.at(property.name);
                // a default that reads sources is bound, which is handled after the plain ones (§13.3)
                if (!property.has_default || !property.default_dependencies.empty())
                    continue;
                line(0, "");
                line(2, "// the default of " + property.name + " is computed once, because it reads no source (§14.1)");
                line(2, "m_" + name + ".set(" + emit_expression(*property.default_value) + ");");
            }
            // a default that reads sources is bound, which the engine keeps live (§13.3)
            for (const CheckedProperty& property : m_component.properties) {
                // the member name and the dependencies decide, which is what the binding needs (§13.3)
                if (!property.has_default || property.default_dependencies.empty())
                    continue;
                // the member name is the shared C++ name of the property (§13.3)
                const std::string& name = m_property_names.at(property.name);
                line(0, "");
                line(2, "// the default of " + property.name + " reads its sources, so it is bound (§13.3)");
                line(2, "const PropertyId deps_" + name + "[] = {" + dep_list(property.default_dependencies) + "};");
                line(2, "m_" + name + ".bind_static(&Impl::compute_" + name + ", this, deps_" + name + ");");
            }
            // each conditional claims the position its body occupies, which must precede its siblings (§11.1)
            assign_conditional_offsets();
            // each repeat claims the position its rows occupy, which may borrow a guarded body's position (§18.1, AD-13)
            assign_repeat_offsets();
            // the tree is built in preorder, which hangs every node of the facade together (§8.1)
            for (const NodeSlot& slot : m_nodes) {
                // a conditional body node is built inside its own build, so the main pass skips it (§11.1)
                if (slot.conditional != NO_CONDITIONAL)
                    continue;
                line(0, "");
                emit_node_block(slot);
                // each repeat inside this container is created where it was written (§18.1, AD-13)
                for (const RepeatSlot& repeat : m_repeats) {
                    // a repeat belongs to this container, which is what makes its rows hang here (§8.1, §18.1)
                    if (repeat.parent != slot.index || repeat.parent_conditional != NO_CONDITIONAL)
                        continue;
                    line(0, "");
                    emit_repeat_materialize(repeat);
                    emit_repeat_binding(repeat);
                }
            }
            // the root is adopted last, which is the only owned node of the facade (§8.1)
            if (!m_nodes.empty())
                line(2, "owner->add_child(std::move(node_0));");
            // a guarded repeat is bound once here, because its view comes and goes with the body (§11.1, §18.1)
            for (const RepeatSlot& repeat : m_repeats) {
                // a repeat in the open tree was already bound beside its materialization (§18.1)
                if (repeat.parent_conditional == NO_CONDITIONAL)
                    continue;
                line(0, "");
                emit_repeat_binding(repeat);
            }
            // every conditional is bound, because a nested one reacts to its own condition like any other (§11.1)
            for (const ConditionalSlot& conditional : m_conditionals) {
                // the suffix names every member of this conditional (§11.1)
                const std::string at = "_" + std::to_string(conditional.index);
                line(0, "");
                line(2, "// the condition is bound, which keeps the body live against its sources (§13.3)");
                line(2, "const PropertyId deps_cond" + at + "[] = {" + dep_list(conditional_dependencies(conditional)) + "};");
                line(2, "m_cond" + at + ".bind_static(&Impl::evaluate_conditional" + at + ", this, deps_cond" + at + ");");
                // a top level condition settles once here, because a nested one is settled by its enclosing body (§11.1)
                if (conditional.parent_conditional == NO_CONDITIONAL)
                    line(2, "update_conditional" + at + "(" + conditional_condition(conditional, "this") + ");");
            }
            line(1, "}");
        }

        void ComponentEmitter::emit_node_block(const NodeSlot& slot) {
            // the class name decides the constructor, which the element carries (§8.1)
            const WidgetInfo& info = info_of(std::string_view(slot.node->element_type));
            // the constructor arguments depend on the engines the widget reads (§8.1)
            std::string arguments = "()";
            // a widget construction pulls the engine, which the builder resolved above (§7.2)
            if (info.needs_engine && info.needs_text_engine)
                arguments = "(engine, text_engine)";
            // a widget without a label only pulls the engine, which the other widgets take (§7.2)
            else if (info.needs_engine)
                arguments = "(engine)";
            line(2, "// allocate the " + slot.node->element_type + " node, which hangs under its parent (§8.1)");
            // a manifest component constructs through its factory, because its facade is abstract (§11.2, AD-17)
            if (const NativeConstruction* native = native_construction(std::string_view(slot.node->element_type)))
                line(2, "auto node_" + std::to_string(slot.index) + " = " + native->factory + "(engine);");
            // every other element constructs directly, because its class is concrete (§11.3)
            else
                line(2, "auto node_" + std::to_string(slot.index) + " = std::make_unique<" + std::string(info.class_name) + ">" + arguments + ";");
            line(2, "// the node is configured through the raw pointer, which the unique pointer moves later (§8.1)");
            line(2, std::string(info.class_name) + "* const n" + std::to_string(slot.index) + " = node_" + std::to_string(slot.index) + ".get();");
            line(2, "// record the node, which the bindings write through (§8.1)");
            line(2, "m_node_" + std::to_string(slot.index) + " = n" + std::to_string(slot.index) + ";");
            // the author identity is applied, which makes the node addressable (AD-11)
            if (!slot.node->explicit_id.empty()) {
                line(2, "// assign the author identity, which everything selects by (AD-11)");
                line(2, "n" + std::to_string(slot.index) + "->set_explicit_id(std::string(\"" + slot.node->explicit_id + "\"));");
            }
            // the assignments are applied in order, which a constant reaches directly (§14.1)
            bool canvas_written = false;
            // whether a slider range was written, which is applied after both bounds (§8)
            bool range_written = false;
            // the stepper value is applied after its range, because a clamp before the authored bounds would lose it (§8)
            const CheckedAssignment* stepper_value = nullptr;
            // whether a viewport extent was written, which is applied after both halves (§8.2)
            bool viewport_written = false;
            // each assignment decides between a direct set and a bound sink (§13.3)
            for (const CheckedAssignment& assignment : slot.node->assignments) {
                // the canvas width and height are tracked separately, because one setter combines them (§11.3)
                if (slot.node->element_type == "Canvas" && (assignment.name == "width" || assignment.name == "height")) {
                    // the identity decision is the member to write, which the two dimensions share (§11.3)
                    const std::string member = assignment.name == "width" ? "m_canvas_w_" + std::to_string(slot.index) : "m_canvas_h_" + std::to_string(slot.index);
                    // a constant dimension is written straight into the track, which the intrinsic size reads (§11.3)
                    if (assignment.dependencies.empty()) {
                        line(2, "// track the canvas " + assignment.name + ", which the intrinsic size reads (§11.3)");
                        line(2, member + " = " + emit_expression(*assignment.value) + ";");
                    }
                    // a bound dimension runs through a sink, which recomputes it when a source changes (§13.3)
                    else {
                        const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                        line(2, "// bind the canvas " + assignment.name + " over its sources, which recomputes it when one changes (§13.3)");
                        line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + "[] = {" + dep_list(assignment.dependencies) + "};");
                        line(2, sink + ".bind_static(&Impl::evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ", this, deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ");");
                    }
                    canvas_written = true;
                    continue;
                }
                // the viewport extent is one setter for two properties, because the widget takes the pair (§8.2)
                if ((slot.node->element_type == "ScrollView" || slot.node->element_type == "ListBox") && (assignment.name == "viewport_width" || assignment.name == "viewport_height")) {
                    // the identity decision is the member to write, which the two extents share (§11.3)
                    const std::string member = assignment.name == "viewport_width" ? "m_viewport_w_" + std::to_string(slot.index) : "m_viewport_h_" + std::to_string(slot.index);
                    // the extent is tracked per node, because set_viewport_extent takes the pair (§8.2)
                    line(2, "// track the " + assignment.name + ", which the viewport extent reads (§11.3)");
                    line(2, member + " = " + emit_expression(*assignment.value) + ";");
                    viewport_written = true;
                    // a constant extent is settled here, while a bound one needs a sink (§13.3)
                    if (assignment.dependencies.empty())
                        continue;
                    // a bound extent runs through a sink, which the evaluator keeps current (§13.3)
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "// bind the " + assignment.name + " over its sources, which recomputes it when one changes (§13.3)");
                    line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + "[] = {" + dep_list(assignment.dependencies) + "};");
                    line(2, sink + ".bind_static(&Impl::evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ", this, deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ");");
                    continue;
                }
                // a bound offset attaches to the widget property, which a user scroll outranks (§7.3, AD-24)
                if (slot.node->element_type == "ScrollView" && assignment.name == "offset" && !assignment.dependencies.empty()) {
                    line(2, "// bind the offset onto the widget property, which a user scroll outranks (§7.3, AD-24)");
                    line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_offset[] = {" + dep_list(assignment.dependencies) + "};");
                    line(2, "n" + std::to_string(slot.index) + "->bind_offset(&Impl::evaluate_" + std::to_string(slot.index) + "_offset, this, deps_" + std::to_string(slot.index) + "_offset);");
                    continue;
                }
                // the stepper value waits for its range, because a clamp against the default bounds would lose it (§8)
                if (slot.node->element_type == "NumericStepper" && assignment.name == "value") {
                    // the assignment is recorded rather than applied, because the bounds are written around it (§8)
                    stepper_value = &assignment;
                    continue;
                }
                // the stepper bounds apply current values before sinks settle, so the first clamp sees the range (§8)
                if (slot.node->element_type == "NumericStepper" && (assignment.name == "min" || assignment.name == "max")) {
                    // the setter is fetched by the element and the property, which the catalog named (§11.3)
                    const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                    // the current expression is applied now, because a bound sink settles only on the next pass (§7.3)
                    line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
                    // a bound bound keeps following its source, while a static one is already settled (§8)
                    if (assignment.dependencies.empty())
                        continue;
                    // the sink is registered now and settles before the deferred value sink (§13.3)
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + "[] = {" + dep_list(assignment.dependencies) + "};");
                    line(2, sink + ".bind_static(&Impl::evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ", this, deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ");");
                    continue;
                }
                // the slider range is one setter for two properties, because the widget takes both bounds (§8)
                if (slot.node->element_type == "Slider" && (assignment.name == "min" || assignment.name == "max")) {
                    // the missing bound is the default the widget already carries, so one written bound is enough (§8)
                    const std::string low = assignment.name == "min" ? emit_expression(*assignment.value) : "m_slider_min_" + std::to_string(slot.index);
                    const std::string high = assignment.name == "max" ? emit_expression(*assignment.value) : "m_slider_max_" + std::to_string(slot.index);
                    // the bounds are tracked per node, because set_range takes them together (§8)
                    line(2, "// track the slider " + assignment.name + ", which the range reads (§11.3)");
                    line(2, (assignment.name == "min" ? "m_slider_min_" : "m_slider_max_") + std::to_string(slot.index) + " = " + emit_expression(*assignment.value) + ";");
                    // the range is applied after both bounds, which is what the setter needs (§8)
                    range_written = true;
                    continue;
                }
                // a constant reaches the widget setter directly, which what a static value is (§14.1)
                if (assignment.dependencies.empty()) {
                    // the setter is fetched by the element and the property, which the catalog named (§11.3)
                    const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                    line(2, "// apply the static " + assignment.name + ", which is the value the author wrote (§14.1)");
                    line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
                }
                // a bound assignment runs through its sink, which the evaluator keeps live (§13.3)
                else {
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(2, "// bind the " + assignment.name + " over its sources, which recomputes it when one changes (§13.3)");
                    line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + "[] = {" + dep_list(assignment.dependencies) + "};");
                    line(2, sink + ".bind_static(&Impl::evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ", this, deps_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment) + ");");
                }
            }
            // the canvas intrinsic size is applied once, after both tracks were written (§11.3)
            if (canvas_written)
                line(2, "n" + std::to_string(slot.index) + "->set_intrinsic_size(Size{m_canvas_w_" + std::to_string(slot.index) + ", m_canvas_h_" + std::to_string(slot.index) + "});");
            // the viewport extent is applied once, after both halves were written (§8.2)
            if (viewport_written)
                line(2, "n" + std::to_string(slot.index) + "->set_viewport_extent(Size{m_viewport_w_" + std::to_string(slot.index) + ", m_viewport_h_" + std::to_string(slot.index) + "});");
            // the slider range is applied once, after both bounds were written (§8)
            if (range_written)
                line(2, "n" + std::to_string(slot.index) + "->set_range(m_slider_min_" + std::to_string(slot.index) + ", m_slider_max_" + std::to_string(slot.index) + ");");
            // the stepper value is applied after its bounds, because the clamp reads the authored range (§8)
            if (stepper_value != nullptr) {
                // a constant lands directly, after the setters that widened the range around it (§8)
                if (stepper_value->dependencies.empty())
                    line(2, "n" + std::to_string(slot.index) + "->set_value(" + emit_expression(*stepper_value->value) + ");");
                // a bound value re-evaluates after the range, so the first read sees the authored bounds (§8)
                else {
                    const std::string sink = "m_sink_" + std::to_string(slot.index) + "_value";
                    line(2, "const PropertyId deps_" + std::to_string(slot.index) + "_value[] = {" + dep_list(stepper_value->dependencies) + "};");
                    line(2, sink + ".bind_static(&Impl::evaluate_" + std::to_string(slot.index) + "_value, this, deps_" + std::to_string(slot.index) + "_value);");
                }
            }
            // a canvas with a draw block installs its body, which the callback runs every frame (§6.4)
            if (!slot.node->draw_calls.empty()) {
                line(2, "// install the drawn body, which records the canvas content into the context (§6.4)");
                line(2, "n" + std::to_string(slot.index) + "->set_draw([this](RenderContext& context) { draw_" + std::to_string(slot.index) + "_body(this, context); });");
            }
            // each handler wires its callback, which a widget signal triggers (§11.3)
            for (const CheckedHandler& handler : slot.node->handlers) {
                // the callback setter comes from the element and the signal, which the catalog named (§11.3)
                const std::string setter = signal_setter_of(std::string_view(slot.node->element_type), handler.name);
                // the lambda carries the signal parameters by name, so the body reads what the widget raised (§11.3)
                const std::string lambda = handler_lambda(slot, handler, "this");
                line(2, "// wire the " + handler.name + " to the generated handler, which runs the written body (§11.3)");
                line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + lambda + ");");
            }
            // a declaration is installed on the field, because the menu is not a layout child (§8.3)
            if (slot.node->context_menu != nullptr)
                emit_context_menu_builder(slot, "this", 2);
            // the node is adopted by its parent, which is the only place the ownership moves (§8.1)
            if (slot.parent != NO_PARENT)
                line(2, "n" + std::to_string(slot.parent) + "->add_child(std::move(node_" + std::to_string(slot.index) + "));");
        }

        const CheckedAssignment* ComponentEmitter::context_assignment(const CheckedNode& node, std::string_view name) const {
            // the assignments are read in written order, which is the order the builder applies (§8.3)
            for (const CheckedAssignment& assignment : node.assignments) {
                // the name decides, because a declaration carries one value per card property (§8.3)
                if (assignment.name == name)
                    return &assignment;
            }
            // a property the author did not write keeps the menu default (§8.3)
            return nullptr;
        }

        std::string ComponentEmitter::context_rows_visible(const CheckedNode& declaration) {
            // the condition accumulates the visible rows, because the separator follows them (§8.3)
            std::string condition;
            // each custom item is read, because a separator cannot justify the rule (§8.3)
            for (const std::shared_ptr<CheckedNode>& child : declaration.children) {
                // a separator has no visibility of its own in this condition (§8.3)
                if (child->element_type != "MenuItem")
                    continue;
                // the row visibility is evaluated at open time, which is what the separator guard reads (§8.3)
                const CheckedAssignment* const visible = context_assignment(*child, "visible");
                // a row with no visible binding is always present, so the rule is unconditional (§8.3)
                if (visible == nullptr)
                    return "true";
                // the earlier rows join the condition, because any visible row needs the rule (§8.3)
                if (!condition.empty())
                    condition += " || ";
                // the expression is grouped, because a binding may contain an operator (§8.3)
                condition += "(" + emit_expression(*visible->value) + ")";
            }
            // no custom item means no generated rule, which the caller turns into no separator (§8.3)
            return condition.empty() ? "false" : condition;
        }

        void ComponentEmitter::emit_menu_item(const CheckedNode& item, const std::string& object, int indent) {
            // the row slot names the local and the handler, and every row was collected (§8.3)
            const NodeSlot& slot = m_menu_slots.at(m_menu_slot_of.at(&item));
            // the setter map is the closed row surface, which the catalog also names (§8.3)
            const auto setter_for = [](std::string_view property) -> std::string_view {
                // a label is the row's text (§8.3)
                if (property == "text")
                    return "set_label";
                // a command is the shared action the row presents (§8.3)
                if (property == "command")
                    return "set_command";
                // a shortcut is the accelerator spelling (§8.3)
                if (property == "shortcut")
                    return "set_shortcut_text";
                // a disabled row refuses activation (§8.3)
                if (property == "disabled")
                    return "set_disabled";
                // a hidden row leaves the menu (§8.3)
                if (property == "visible")
                    return "set_visible";
                // a checked row presents its mark (§8.3)
                if (property == "checked")
                    return "set_checked";
                // a checkable row reserves the mark column (§8.3)
                if (property == "checkable")
                    return "set_checkable";
                // a radio row joins one selection group (§8.3)
                if (property == "radio_group")
                    return "set_radio_group";
                // a default row runs on Return while no row is focused (§8.3)
                if (property == "default")
                    return "set_default";
                // an icon draws in the leading column (§8.3)
                if (property == "icon")
                    return "set_icon";
                // a tooltip is the common hover text (§8.3)
                if (property == "tooltip")
                    return "set_tooltip";
                // a name outside the map is a checker defect, because the catalog only exposes these (§8.3)
                return {};
            };
            // a row with no written state and no action is built directly, so no unused local is emitted (§8.3)
            bool writes = false;
            // the row is written when at least one assignment reaches a setter (§8.3)
            for (const CheckedAssignment& assignment : item.assignments)
                writes = writes || !setter_for(assignment.name).empty();
            // the row is written when a local action runs through its activation (§8.3)
            bool activates = false;
            // only the activation signal belongs to the row's local action (§8.3)
            for (const CheckedHandler& handler : item.handlers)
                activates = activates || handler.name == "activated";
            // a row with no state and no action is a direct call, because nothing reads the local (§8.3)
            if (!writes && !activates) {
                // the row is built from its authored id, which is empty when the author wrote none (§8.3)
                line(indent, "menu.add_item(std::string{}, " + emit_string_literal(item.explicit_id) + ");");
                return;
            }
            // the local name is unique, because every written row declares one in the builder (§8.3)
            const std::string local = "item_" + std::to_string(slot.index);
            // a braced scope keeps the row locals from colliding across rows (§8.3)
            line(indent, "{");
            // the row is built from its authored id, which is empty when the author wrote none (§8.3)
            line(indent + 1, "MenuItem& " + local + " = menu.add_item(std::string{}, " + emit_string_literal(item.explicit_id) + ");");
            // each written property is applied through the row setter, which is the declarative surface (§8.3)
            for (const CheckedAssignment& assignment : item.assignments) {
                // the setter map is the closed row surface, which the checker also enforces (§8.3)
                const std::string_view setter = setter_for(assignment.name);
                // the value is rendered against the component, which evaluates the current state (§8.3)
                line(indent + 1, local + "." + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
            }
            // a local activation is the row action, which the builder wires to the generated body (§8.3)
            for (const CheckedHandler& handler : item.handlers) {
                // only the activation signal runs an action, because the row has no other behavior (§8.3)
                if (handler.name != "activated")
                    continue;
                // the lambda adapts the row signal to the static handler the unit emits (§8.3)
                const std::string lambda = handler_lambda(slot, handler, object);
                // the row stores the local action, which MenuItem::activate copies before the hook (§8.3)
                line(indent + 1, local + ".set_on_activate(" + lambda + ");");
            }
            // the scope closes after the row is complete (§8.3)
            line(indent, "}");
        }

        void ComponentEmitter::emit_menu_separator(const CheckedNode& separator, int indent) {
            // a rule with no written state is built directly, so no unused local is emitted (§8.3)
            const bool writes = std::any_of(separator.assignments.begin(), separator.assignments.end(), [](const CheckedAssignment& assignment) { return assignment.name == "visible"; });
            // the direct call is the whole rule, because nothing else reads the local (§8.3)
            if (!writes) {
                // the rule is built between the rows it groups (§8.3)
                line(indent, "menu.add_separator();");
                return;
            }
            // the separator slot names the local, and every row was collected (§8.3)
            const NodeSlot& slot = m_menu_slots.at(m_menu_slot_of.at(&separator));
            // the local name is unique, because every written separator declares one in the builder (§8.3)
            const std::string local = "separator_" + std::to_string(slot.index);
            // a braced scope keeps the separator locals apart (§8.3)
            line(indent, "{");
            // the rule is built between the rows it groups (§8.3)
            line(indent + 1, "MenuSeparator& " + local + " = menu.add_separator();");
            // the only property a separator carries is the common visibility, which the checker enforces (§8.3)
            for (const CheckedAssignment& assignment : separator.assignments) {
                // the value is rendered against the component, which evaluates the current state (§8.3)
                line(indent + 1, local + ".set_visible(" + emit_expression(*assignment.value) + ");");
            }
            // the scope closes after the rule is complete (§8.3)
            line(indent, "}");
        }

        void ComponentEmitter::emit_context_menu(const CheckedNode& declaration, const std::string& access, const std::string& object, int indent) {
            // the expressions read through the component object, which is this or the row context (§8.3)
            const std::string previous_object = m_object;
            // the builder body reads the current component state, so every reference names its owner (§8.3)
            m_object = object;
            // a hidden declaration opens nothing, which is the first check the builder makes (§8.3)
            if (const CheckedAssignment* const visible = context_assignment(declaration, "visible")) {
                // the false case returns before any row is added (§8.3)
                line(indent, "if (!(" + emit_expression(*visible->value) + "))");
                // the early return leaves the measured menu empty, so the popup stays shut (§8.3)
                line(indent + 1, "return;");
            }
            // the author identity reaches the popup menu, which keeps the declaration addressable (§8.3)
            if (!declaration.explicit_id.empty())
                line(indent, "menu.set_explicit_id(" + emit_string_literal(declaration.explicit_id) + ");");
            // the standard group is the default, because a plain declaration still edits text (§8.3)
            const CheckedAssignment* const standard = context_assignment(declaration, "standard_items");
            // the switch is evaluated at open time, so a bound property is read then (§8.3)
            const std::string standard_condition = standard != nullptr ? emit_expression(*standard->value) : "true";
            // a literal false removes the group entirely, so the builder emits no dead call (§8.3)
            const bool standard_possible = standard == nullptr || standard_condition != "false";
            // the framework group is appended before the custom rows, which is the fixed order (§8.3)
            if (standard_possible) {
                // a default or literal true call is unconditional, because the group is always present (§8.3)
                if (standard == nullptr || standard_condition == "true") {
                    // the framework group is appended without a guard (§8.3)
                    line(indent, access + "->append_standard_context_menu(menu);");
                }
                else {
                    // an authored switch is tested where it is written (§8.3)
                    line(indent, "if (" + standard_condition + ")");
                    // the framework group is appended only while the switch holds (§8.3)
                    line(indent + 1, access + "->append_standard_context_menu(menu);");
                }
            }
            // a rule separates the standard group from the first custom row, which the author did not write (§8.3)
            bool custom_rows = false;
            // a leading authored separator already separates the groups, so the generated one is skipped (§8.3)
            bool leading_separator = false;
            // the custom rows are inspected once, because both decisions read the same list (§8.3)
            for (std::size_t index = 0; index < declaration.children.size(); index++) {
                // the first custom row decides whether the author wrote the rule (§8.3)
                if (index == 0)
                    leading_separator = declaration.children[index]->element_type == "MenuSeparator";
                // an item is the custom content a separator precedes (§8.3)
                custom_rows = custom_rows || declaration.children[index]->element_type == "MenuItem";
            }
            // the rule is generated only when the standard group can exist and no authored rule leads (§8.3)
            if (standard_possible && custom_rows && !leading_separator) {
                // the rows' visibility gates the rule, because a hidden set has no group to separate (§8.3)
                const std::string rows_visible = context_rows_visible(declaration);
                // a switch and a visibility condition are both required when both are authored (§8.3)
                std::string condition = rows_visible;
                // a standard switch narrows the rule, because no group exists when the switch is off (§8.3)
                if (standard != nullptr && standard_condition != "true")
                    condition = "(" + standard_condition + ") && (" + rows_visible + ")";
                // an always visible custom set needs no runtime condition (§8.3)
                if (condition == "true") {
                    // the rule is unconditional, because the group is always present (§8.3)
                    line(indent, "menu.add_separator();");
                }
                else {
                    // the rule appears only while the custom group is present (§8.3)
                    line(indent, "if (" + condition + ")");
                    // the generated rule sits between the standard group and the custom rows (§8.3)
                    line(indent + 1, "menu.add_separator();");
                }
            }
            // each card property the author wrote is applied through the menu surface (§8.3)
            for (const CheckedAssignment& assignment : declaration.assignments) {
                // the switch and the visibility are handled above, because they change control flow (§8.3)
                if (assignment.name == "standard_items" || assignment.name == "visible")
                    continue;
                // the card setter map is the menu surface the issue names (§8.3)
                const std::string setter = assignment.name == "padding" ? "set_padding" : assignment.name == "spacing" ? "set_spacing" : assignment.name == "background" ? "set_background" : assignment.name == "corner_radius" ? "set_corner_radius" : assignment.name == "border_width" ? "set_border_width" : assignment.name == "border_color" ? "set_border_color" : assignment.name == "drop_shadow" ? "set_shadow" : assignment.name == "maximum_height" ? "set_maximum_height" : std::string{};
                // a name outside the card surface is a checker defect, because the catalog exposes no other (§8.3)
                if (setter.empty())
                    continue;
                // the value is rendered against the component, which evaluates the current state (§8.3)
                line(indent, "menu." + setter + "(" + emit_expression(*assignment.value) + ");");
            }
            // each row is emitted in written order, because a menu is an ordered list (§8.3)
            for (const std::shared_ptr<CheckedNode>& child : declaration.children) {
                // an item carries the action and its state (§8.3)
                if (child->element_type == "MenuItem")
                    emit_menu_item(*child, object, indent);
                // a separator groups the rows around it (§8.3)
                else if (child->element_type == "MenuSeparator")
                    emit_menu_separator(*child, indent);
            }
            // the previous object is restored, so the surrounding builder continues unchanged (§8.3)
            m_object = previous_object;
        }

        void ComponentEmitter::emit_context_menu_builder(const NodeSlot& slot, const std::string& object, int indent) {
            // the field the builder is installed on is the raw pointer the block already declared (§8.3)
            const std::string access = "n" + std::to_string(slot.index);
            // the lambda captures the component and the field, because the builder opens after the build (§8.3)
            line(indent, access + "->set_context_menu_builder([" + object + ", " + access + "](Menu& menu) {");
            // the captures are marked used, because a literal-only declaration may read neither one (§8.3)
            line(indent + 1, "(void)" + object + ";");
            // the field pointer is marked used for the same reason, because a custom-only menu skips it (§8.3)
            line(indent + 1, "(void)" + access + ";");
            // the menu parameter is marked used for an empty declaration, which adds no row (§8.3)
            line(indent + 1, "(void)menu;");
            // the declaration body adds the standard group, the card and the custom rows (§8.3)
            emit_context_menu(*slot.node->context_menu, access, object, indent + 1);
            // the lambda closes after the whole declaration is emitted (§8.3)
            line(indent, "});");
        }

        void ComponentEmitter::emit_row_node_block(const NodeSlot& slot) {
            // the class name decides the constructor, which the element carries (§8.1, §18.1)
            const WidgetInfo& info = info_of(std::string_view(slot.node->element_type));
            // the constructor arguments depend on the engines the widget reads (§8.1, §18.1)
            std::string arguments = "()";
            // a widget construction pulls the engine, which the builder resolved above (§7.2, §18.1)
            if (info.needs_engine && info.needs_text_engine)
                arguments = "(engine, text_engine)";
            // a widget without a label only pulls the engine, which the other widgets take (§7.2, §18.1)
            else if (info.needs_engine)
                arguments = "(engine)";
            // the local is per row rather than per component, because every row owns its own nodes (§18.1, AD-13)
            line(2, "// allocate the row node, which is local because every row owns its own (§18.1, AD-13)");
            // a manifest component constructs through its factory, because its facade is abstract (§11.2, AD-17)
            if (const NativeConstruction* native = native_construction(std::string_view(slot.node->element_type)))
                line(2, "auto node_" + std::to_string(slot.index) + " = " + native->factory + "(engine);");
            // every other element constructs directly, because its class is concrete (§11.3)
            else
                line(2, "auto node_" + std::to_string(slot.index) + " = std::make_unique<" + std::string(info.class_name) + ">" + arguments + ";");
            line(2, "// the node is reached through the raw pointer, which the unique pointer moves later (§18.1)");
            line(2, std::string(info.class_name) + "* const n" + std::to_string(slot.index) + " = node_" + std::to_string(slot.index) + ".get();");
            // the author identity is applied, which makes the node addressable (AD-11)
            if (!slot.node->explicit_id.empty()) {
                line(2, "// assign the author identity, which everything selects by (AD-11)");
                line(2, "n" + std::to_string(slot.index) + "->set_explicit_id(std::string(\"" + slot.node->explicit_id + "\"));");
            }
            // the stepper bounds are written before its value, because the row has no sink and the clamp is immediate (§8)
            const bool stepper = slot.node->element_type == "NumericStepper";
            if (stepper) {
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // only the range waits for this pass, because the value reads it (§8)
                    if (assignment.name != "min" && assignment.name != "max")
                        continue;
                    const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                    line(2, "// apply the " + assignment.name + ", which the row stepper must see before its value (§8)");
                    line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
                }
            }
            // every assignment is written straight into the widget, because a row has no sink of its own (§18.1)
            for (const CheckedAssignment& assignment : slot.node->assignments) {
                // a stepper bound was written above, and its value waits until after both bounds (§8)
                if (stepper && (assignment.name == "min" || assignment.name == "max" || assignment.name == "value"))
                    continue;
                // the canvas tracks are local too, because one row must not overwrite another's (§11.3, §18.1)
                if (slot.node->element_type == "Canvas" && (assignment.name == "width" || assignment.name == "height")) {
                    const bool width = assignment.name == "width";
                    line(2, "// track the canvas " + assignment.name + ", which the intrinsic size reads (§11.3, §18.1)");
                    line(2, std::string(width ? "m_row_canvas_w_" : "m_row_canvas_h_") + std::to_string(slot.index) + " = " + emit_expression(*assignment.value) + ";");
                    continue;
                }
                // the setter is fetched by the element and the property, which the catalog named (§11.3)
                const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                line(2, "// apply the " + assignment.name + ", which is what this row shows (§18.1)");
                line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
            }
            // the stepper value follows both bounds, because the row's clamp is immediate (§8)
            if (stepper) {
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // only the value waits, because the bounds were written above (§8)
                    if (assignment.name != "value")
                        continue;
                    line(2, "// apply the value after the row stepper bounds, which is the range it is clamped into (§8)");
                    line(2, "n" + std::to_string(slot.index) + "->set_value(" + emit_expression(*assignment.value) + ");");
                }
            }
            // a canvas row publishes its declared size once both tracks were written (§11.3, §18.1)
            if (slot.node->element_type == "Canvas")
                line(2, "n" + std::to_string(slot.index) + "->set_intrinsic_size(Size{m_row_canvas_w_" + std::to_string(slot.index) + ", m_row_canvas_h_" + std::to_string(slot.index) + "});");
            // each handler wires its callback, because a row handler runs the written body (§11.3, §18.1)
            for (const CheckedHandler& handler : slot.node->handlers) {
                // the callback setter comes from the element and the signal, which the catalog named (§11.3)
                const std::string setter = signal_setter_of(std::string_view(slot.node->element_type), handler.name);
                // the lambda carries the signal parameters by name, so the body reads what the widget raised (§11.3)
                const std::string lambda = handler_lambda(slot, handler, "self");
                line(2, "// wire the " + handler.name + ", which runs the written handler for this row (§11.3, §18.1)");
                line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + lambda + ");");
            }
            // a declaration is installed on the row field, because the menu is not a layout child (§8.3)
            if (slot.node->context_menu != nullptr)
                emit_context_menu_builder(slot, "self", 2);
            // the node is adopted by its row parent, which is the only place the ownership moves (§8.1, §18.1)
            if (slot.parent != NO_PARENT)
                line(2, "n" + std::to_string(slot.parent) + "->add_child(std::move(node_" + std::to_string(slot.index) + "));");
        }

        void ComponentEmitter::emit_row_update_block(const NodeSlot& slot) {
            // the canvas tracks are declared first, because a canvas publishes them together (§11.3, §18.1)
            if (slot.node->element_type == "Canvas") {
                line(2, "// the canvas tracks are row local, because one row must not overwrite another (§11.3, §18.1)");
                line(2, "float m_row_canvas_w_" + std::to_string(slot.index) + " = 0.0f;");
                line(2, "float m_row_canvas_h_" + std::to_string(slot.index) + " = 0.0f;");
            }
            // the stepper bounds are rewritten before its value, because the row clamp is immediate (§8)
            const bool stepper = slot.node->element_type == "NumericStepper";
            if (stepper) {
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // only the range waits for this pass, because the value reads it (§8)
                    if (assignment.name != "min" && assignment.name != "max")
                        continue;
                    const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                    line(2, "// rewrite the " + assignment.name + ", which the row stepper must see before its value (§8)");
                    line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
                }
            }
            // every assignment is rewritten, because a matched row must show the item it now holds (§18.1, AD-13)
            for (const CheckedAssignment& assignment : slot.node->assignments) {
                // a stepper bound was rewritten above, and its value waits until after both bounds (§8)
                if (stepper && (assignment.name == "min" || assignment.name == "max" || assignment.name == "value"))
                    continue;
                // the canvas tracks are rewritten first, because one setter combines them (§11.3, §18.1)
                if (slot.node->element_type == "Canvas" && (assignment.name == "width" || assignment.name == "height")) {
                    const bool width = assignment.name == "width";
                    line(2, "// track the canvas " + assignment.name + ", which the intrinsic size reads (§11.3, §18.1)");
                    line(2, std::string(width ? "m_row_canvas_w_" : "m_row_canvas_h_") + std::to_string(slot.index) + " = " + emit_expression(*assignment.value) + ";");
                    continue;
                }
                // the setter is the same one the build used, because both paths write the same widget (§11.3)
                const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                line(2, "// rewrite the " + assignment.name + ", because the row now shows another item (§18.1, AD-13)");
                line(2, "n" + std::to_string(slot.index) + "->" + std::string(setter) + "(" + emit_expression(*assignment.value) + ");");
            }
            // the stepper value follows both bounds, because the row's clamp is immediate (§8)
            if (stepper) {
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // only the value waits, because the bounds were rewritten above (§8)
                    if (assignment.name != "value")
                        continue;
                    line(2, "// rewrite the value after the row stepper bounds, which is the range it is clamped into (§8)");
                    line(2, "n" + std::to_string(slot.index) + "->set_value(" + emit_expression(*assignment.value) + ");");
                }
            }
            // a canvas row publishes its declared size once both tracks were written (§11.3, §18.1)
            if (slot.node->element_type == "Canvas")
                line(2, "n" + std::to_string(slot.index) + "->set_intrinsic_size(Size{m_row_canvas_w_" + std::to_string(slot.index) + ", m_row_canvas_h_" + std::to_string(slot.index) + "});");
        }

        std::string ComponentEmitter::repeat_source_expression(const RepeatSlot& slot) {
            // the source is read through the body, because the evaluator runs inside it (§18.1, AD-13)
            m_object = "self";
            // the item binding is not in scope here, because the source is a component property (§8.1, §18.1)
            m_repeat_item_name.clear();
            m_repeat_index_name.clear();
            // the rendered source is what the evaluator reads, which is the property the author named (§8.1, §18.1)
            const std::string rendered = emit_expression(*slot.node->repeat_source);
            m_object.clear();
            return rendered;
        }

        std::vector<std::string> ComponentEmitter::repeat_dependencies(const RepeatSlot& slot) {
            // the dependencies start as the source's own, because a change materializes rows (§18.1, AD-13)
            std::vector<std::string> dependencies = slot.node->repeat_dependencies;
            // a row body that reads a component property needs a reconcile when that property changes (§18.1, AD-13)
            for (const NodeSlot& body : slot.body) {
                // each assignment contributes, because a row shows whatever its bindings compute (§13.3, §18.1)
                for (const CheckedAssignment& assignment : body.node->assignments) {
                    // each source joins once, because the engine keeps a set (§7.3, AD-04a)
                    for (const std::string& source : assignment.dependencies) {
                        // a duplicate would register the same id twice (§7.3, AD-04a)
                        if (std::find(dependencies.begin(), dependencies.end(), source) == dependencies.end())
                            dependencies.push_back(source);
                    }
                }
            }
            return dependencies;
        }

        void ComponentEmitter::assign_repeat_offsets() {
            // each repeat needs the child position its first row takes, which is where it was written (§18.1, AD-13)
            for (RepeatSlot& repeat : m_repeats) {
                // a repeat with no parent has no container to count, which the checker already refused (§11.1)
                if (repeat.parent == NO_PARENT) {
                    // the offset stays zero, because an orphan is reported rather than emitted (§18.1)
                    repeat.offset = 0;
                    continue;
                }
                // the parent is located, because its children decide where the rows begin (§8.1, §18.1)
                const NodeSlot* parent = nullptr;
                for (const NodeSlot& slot : m_nodes) {
                    // the index decides, so the parent is the one this repeat hangs from (§8.1, §18.1)
                    if (slot.index == repeat.parent)
                        parent = &slot;
                }
                // a repeat whose parent is missing cannot place its rows, which would be a generator defect (§18.1)
                if (parent == nullptr) {
                    repeat.offset = 0;
                    continue;
                }
                // the ordinary children before the repeat are counted, because the rows start after them (§8.1, §18.1)
                std::size_t preceding = 0;
                // whether the repeat sits among the children, which a bare guarded one does not (§18.1, §11.1)
                bool found = false;
                // the siblings are walked in order, which is what fixes the row position (§8.1, §18.1)
                for (const std::shared_ptr<CheckedNode>& child : parent->node->children) {
                    // this repeat is located, which places its rows where it was written (§18.1, AD-13)
                    if (child.get() == repeat.node) {
                        found = true;
                        continue;
                    }
                    // the first repeat sibling ends the count, because that is where the rows begin (§18.1, AD-13)
                    if (child->kind == TreeNodeKind::Repeat)
                        break;
                    // only a child written before this repeat moves its rows (§18.1, AD-13)
                    if (!found)
                        preceding++;
                }
                // a repeat that is the whole guarded body takes the runtime position of that body (§11.1, §18.1)
                if (!found && repeat.parent_conditional != NO_CONDITIONAL) {
                    repeat.offset = 0;
                    repeat.offset_expression = m_conditionals.at(repeat.parent_conditional).index_expression;
                    continue;
                }
                repeat.offset = preceding;
            }
        }

        void ComponentEmitter::assign_conditional_offsets() {
            // each conditional needs the child position its body takes, which is where it was written (§11.1)
            for (ConditionalSlot& conditional : m_conditionals) {
                // a conditional with no parent has no container to count, which the checker already refused (§11.1)
                if (conditional.parent == NO_PARENT) {
                    // the index stays zero, because an orphan is reported rather than emitted (§11.1)
                    conditional.index_expression = "0";
                    continue;
                }
                // the parent is located, because its children decide where the body begins (§11.1)
                const NodeSlot* parent = nullptr;
                for (const NodeSlot& slot : m_nodes) {
                    // the index decides, so the parent is the one this conditional hangs from (§11.1)
                    if (slot.index == conditional.parent)
                        parent = &slot;
                }
                // a conditional whose parent is missing cannot place its body, which would be a generator defect (§11.1)
                if (parent == nullptr) {
                    conditional.index_expression = "0";
                    continue;
                }
                // the element siblings before this conditional are counted, because each is always present (§11.1)
                std::size_t preceding = 0;
                // whether the conditional sits among the children, which a directly nested one does not (§11.1)
                bool found = false;
                // every preceding sibling contributes a term, because a repeat and a conditional are counted (§11.1)
                std::vector<std::string> terms;
                // the siblings are walked in order, which is what fixes the body position (§11.1)
                for (const std::shared_ptr<CheckedNode>& child : parent->node->children) {
                    // this conditional ends the count, because that is where the body begins (§11.1)
                    if (child.get() == conditional.node) {
                        found = true;
                        break;
                    }
                    // an element holds exactly one position, because it is always present (§11.1)
                    if (child->kind == TreeNodeKind::Element) {
                        preceding++;
                        continue;
                    }
                    // a repeat holds as many positions as it has rows, which is a runtime count (§8.1, §11.1)
                    if (child->kind == TreeNodeKind::Repeat) {
                        for (const RepeatSlot& repeat : m_repeats)
                            if (repeat.node == child.get())
                                terms.push_back("m_repeat_" + std::to_string(repeat.index) + "->size()");
                        continue;
                    }
                    // a conditional holds one position only while it is present, which is a runtime count (§11.1)
                    if (child->kind == TreeNodeKind::Conditional) {
                        for (const ConditionalSlot& earlier : m_conditionals)
                            if (earlier.node == child.get())
                                terms.push_back("(m_cond_present_" + std::to_string(earlier.index) + " ? std::size_t{1} : std::size_t{0})");
                    }
                }
                // the expression starts from the always present elements, because they are counted at build time (§11.1)
                std::string expression = std::to_string(preceding);
                // each runtime term is appended, because a repeat and a conditional move the body's position (§11.1)
                for (const std::string& term : terms)
                    expression += " + " + term;
                // a directly nested conditional is not among the children, so it takes its enclosing position (§11.1)
                if (!found && conditional.parent_conditional != NO_CONDITIONAL)
                    expression = m_conditionals.at(conditional.parent_conditional).index_expression;
                conditional.index_expression = expression;
            }
        }

        std::string ComponentEmitter::conditional_condition(const ConditionalSlot& slot, const std::string& object) {
            // the object decides how a property read renders, because a member function reads directly (§13.3)
            m_object = object;
            // the condition is rendered exactly as written, because the checker already typed it (§11.1)
            const std::string rendered = emit_expression(*slot.node->condition);
            // the object is cleared, because the caller resumes its own rendering mode (§13.3)
            m_object.clear();
            return rendered;
        }

        std::vector<std::string> ComponentEmitter::conditional_dependencies(const ConditionalSlot& slot) {
            // the dependencies start as the condition's own, because a change shows or hides the body (§11.1)
            std::vector<std::string> dependencies = slot.node->condition_dependencies;
            // a body that reads a component property needs a rebuild when that property changes (§11.1)
            for (const NodeSlot& body : slot.body) {
                // each assignment contributes, because a body shows whatever its bindings compute (§13.3)
                for (const CheckedAssignment& assignment : body.node->assignments) {
                    // each source joins once, because the engine keeps a set (§7.3, AD-04a)
                    for (const std::string& source : assignment.dependencies) {
                        // a duplicate would register the same id twice (§7.3, AD-04a)
                        if (std::find(dependencies.begin(), dependencies.end(), source) == dependencies.end())
                            dependencies.push_back(source);
                    }
                }
            }
            return dependencies;
        }

        void ComponentEmitter::emit_conditional_members() {
            // each conditional contributes a root, a presence flag and a condition, which is what a body needs (§11.1)
            for (const ConditionalSlot& slot : m_conditionals) {
                // the suffix names every member of this conditional, which keeps them unique across conditionals (§11.1)
                const std::string at = "_" + std::to_string(slot.index);
                line(0, "");
                // the body root node pointers are already members, because a body node joins the main node list (§11.1)
                line(2, "// the owning root of this conditional body, which the tree holds while the condition holds (§11.1)");
                line(2, "std::unique_ptr<UiNode> m_cond_root" + at + ";");
                line(0, "");
                line(2, "// the raw identity of the inserted body root, which removes it after the owner moved into the parent (§11.1)");
                line(2, "UiNode* m_cond_node" + at + " = nullptr;");
                line(0, "");
                line(2, "// whether this conditional body currently exists, which is what an update guards on (§11.1)");
                line(2, "bool m_cond_present" + at + " = false;");
                line(0, "");
                line(2, "// the condition the body hangs on, which the engine keeps current (§11.1, §13.3)");
                line(2, "Property<bool> m_cond" + at + ";");
                line(0, "");
                line(2, "// materialize or destroy the body against the condition, which is what a change does (§11.1)");
                line(2, "void update_conditional" + at + "(bool present);");
                line(0, "");
                line(2, "// build the body nodes, which runs once each time the condition becomes true (§11.1)");
                line(2, "void build_conditional" + at + "();");
                line(0, "");
                line(2, "// recompute the condition and rebuild the body, which is what a source change does (§11.1)");
                line(2, "static bool evaluate_conditional" + at + "(void* raw);");
            }
        }

        void ComponentEmitter::emit_conditional_build(const ConditionalSlot& slot) {
            // the suffix names every function of this conditional, which keeps them unique (§11.1)
            const std::string at = "_" + std::to_string(slot.index);
            line(0, "");
            line(1, "void " + m_class + "::Impl::build_conditional" + at + "() {");
            // this body's own widgets decide whether the engine is resolved, because another body may need none (§11.1)
            bool body_needs_engine = false;
            for (const NodeSlot& body : slot.body)
                body_needs_engine = body_needs_engine || info_of(std::string_view(body.node->element_type)).needs_engine;
            // the engine is resolved once, because a widget construction takes it (§7.2)
            if (body_needs_engine) {
                line(2, "// the engine settles the registered properties, which the widgets read (§7.2)");
                line(2, "BindingEngine* const engine = owner->engine();");
            }
            // the body is built in preorder, which hangs the body together exactly as written (§8.1)
            for (const NodeSlot& body : slot.body) {
                // each body node is a plain node block, because a body has a single instance (§11.1)
                line(0, "");
                emit_node_block(body);
            }
            // the body root is stored, because the conditional owns it from here (§11.1)
            if (!slot.body.empty()) {
                line(2, "m_cond_root" + at + " = std::move(node_" + std::to_string(slot.body.front().index) + ");");
                // the raw identity is kept beside the owner, because removal reads it after the owner moved (§11.1)
                line(2, "m_cond_node" + at + " = m_cond_root" + at + ".get();");
            }
            // each repeat this body guards materializes now, because its container exists (§11.1, §18.1)
            for (const RepeatSlot& repeat : m_repeats) {
                // a repeat this conditional guards is the one whose rows appear with the body (§11.1, §18.1)
                if (repeat.parent_conditional != slot.index)
                    continue;
                line(0, "");
                emit_repeat_materialize(repeat);
            }
            line(1, "}");
        }

        void ComponentEmitter::emit_conditional_update(const ConditionalSlot& slot) {
            // the suffix names every member of this conditional, which keeps them unique (§11.1)
            const std::string at = "_" + std::to_string(slot.index);
            // a body that is itself a conditional owns no node of its own, because it only guards the inner one (§11.1)
            const bool has_root = !slot.body.empty();
            line(0, "");
            line(1, "void " + m_class + "::Impl::update_conditional" + at + "(bool present) {");
            // an unchanged presence does nothing, because there is no body to add or remove (§11.1)
            line(2, "// the update is a transition, so an unchanged presence leaves the tree alone (§11.1)");
            line(2, "if (present == m_cond_present" + at + ")");
            line(3, "return;");
            line(2, "m_cond_present" + at + " = present;");
            // the body appears when the condition turns true, so it is built and adopted once (§11.1)
            line(2, "if (present) {");
            // the build runs even for a body with no node, because it materializes the repeats it guards (§11.1, §18.1)
            line(3, "build_conditional" + at + "();");
            // the body is inserted at the position the conditional was written at (§11.1)
            if (has_root && slot.parent != NO_PARENT) {
                // the index counts the present siblings, because adjacent bodies must keep their order (§11.1)
                line(3, "const std::size_t position" + at + " = " + slot.index_expression + ";");
                line(3, "m_node_" + std::to_string(slot.parent) + "->insert_child(position" + at + ", std::move(m_cond_root" + at + "));");
            }
            // each nested conditional settles now, because its enclosing body exists (§11.1)
            for (const ConditionalSlot& nested : m_conditionals) {
                // a nested conditional is one this body guards, so its condition is read here (§11.1)
                if (nested.parent_conditional != slot.index)
                    continue;
                const std::string nested_at = "_" + std::to_string(nested.index);
                line(3, "update_conditional" + nested_at + "(" + conditional_condition(nested, "this") + ");");
            }
            line(2, "}");
            // the body disappears when the condition turns false, so it is destroyed at once (§11.1)
            line(2, "else {");
            // each nested conditional is torn down first, because its body hangs from a node destroyed below (§11.1)
            for (const ConditionalSlot& nested : m_conditionals) {
                // a nested conditional is one this body guards, so it is removed with the body (§11.1)
                if (nested.parent_conditional != slot.index)
                    continue;
                const std::string nested_at = "_" + std::to_string(nested.index);
                line(3, "update_conditional" + nested_at + "(false);");
            }
            // each repeat this body guards is torn down, because its rows hang from a node about to go (§11.1, §18.1)
            for (const RepeatSlot& repeat : m_repeats) {
                // a repeat this conditional guards is the one whose rows disappear with the body (§11.1, §18.1)
                if (repeat.parent_conditional != slot.index)
                    continue;
                emit_repeat_teardown(repeat);
            }
            if (has_root && slot.parent != NO_PARENT) {
                line(3, "// the root is removed from the tree, which takes it out of the frame (§11.1)");
                line(3, "m_cond_root" + at + " = m_node_" + std::to_string(slot.parent) + "->remove_child(m_cond_node" + at + ");");
            }
            // every body node pointer is cleared, because the evaluators guard on absence (§11.1)
            for (const NodeSlot& body : slot.body)
                line(3, "m_node_" + std::to_string(body.index) + " = nullptr;");
            line(3, "m_cond_root" + at + ".reset();");
            line(3, "m_cond_node" + at + " = nullptr;");
            line(2, "}");
            line(1, "}");
        }

        void ComponentEmitter::emit_repeat_row_functions_all() {
            // each repeat emits its own three functions, because they share the body node names (§18.1, AD-13)
            for (const RepeatSlot& slot : m_repeats)
                emit_repeat_row_functions(slot);
        }

        void ComponentEmitter::emit_repeat_row_functions(const RepeatSlot& slot) {
            // the suffix names every function of this repeat, which keeps them unique across repeats (§18.1)
            const std::string at = "_" + std::to_string(slot.index);
            // the item type is the element of the source, which every row function receives (§8.1, §18.1)
            const std::string item = item_type(slot);
            // the key field is the manifest declaration the row is keyed by (§18.1, AD-13)
            const RecordFieldType* key = item_key_field(slot);
            // the author bindings decide which names render as the row parameters (§11.1, §18.1)
            m_repeat_item_name = slot.node->repeat_item_name;
            m_repeat_index_name = slot.node->repeat_index_name;

            line(0, "");
            line(1, "std::unique_ptr<UiNode> " + m_class + "::Impl::build_row" + at + "(void* raw, const " + item + "& item, std::size_t index) {");
            line(2, "// the body is recovered from the context, which keeps the row path allocation free (§13.3)");
            line(2, "auto* self = static_cast<Impl*>(raw);");
            m_object = "self";
            line(2, "// the engine is resolved once, because a widget construction takes it (§7.2, §18.1)");
            line(2, "BindingEngine* const engine = self->owner->engine();");
            // the row needs the text engine only when one of its widgets measures through it (§9.1, §18.1)
            bool row_uses_text_engine = false;
            // each body node decides, because a native row may carry no label at all (§11.2, §18.1)
            for (const NodeSlot& body : slot.body)
                row_uses_text_engine = row_uses_text_engine || info_of(std::string_view(body.node->element_type)).needs_text_engine;
            // the local is emitted only when it is read, because an unused one would warn (§9.1, §18.1)
            if (row_uses_text_engine) {
                line(2, "// the text engine is resolved once, because a label measures through it (§9.1, §18.1)");
                line(2, "TextEngine* const text_engine = self->text_engine;");
            }
            // the item is marked used, because a body that binds no field would otherwise leave it unused (§11.1, §18.1)
            line(2, "(void)item;");
            // the index is marked used, because a body that binds no index would otherwise leave it unused (§11.1, §18.1)
            if (slot.node->repeat_index_name.empty())
                line(2, "(void)index;");
            // the body is built in preorder, which hangs one row together exactly as written (§8.1, §18.1)
            for (const NodeSlot& body : slot.body)
                emit_row_node_block(body);
            line(2, "// the row root is returned by name, which c++20 moves through the converting constructor (§18.1)");
            line(2, slot.body.empty() ? "return nullptr;" : "return node_" + std::to_string(slot.body.front().index) + ";");
            line(1, "}");
            m_object.clear();

            line(0, "");
            line(1, "void " + m_class + "::Impl::update_row" + at + "(void* raw, UiNode& row, const " + item + "& item, std::size_t index) {");
            line(2, "// the body is recovered from the context, which keeps the row path allocation free (§13.3)");
            line(2, "auto* self = static_cast<Impl*>(raw);");
            m_object = "self";
            line(2, "// the row root is the node the view owns, which every body node is reached from (§18.1, AD-13)");
            line(2, "UiNode* const row_root = &row;");
            // the item is marked used, because a body that binds no field would otherwise leave it unused (§11.1, §18.1)
            line(2, "(void)item;");
            // the index is marked used, because a body that binds no index would otherwise leave it unused (§11.1, §18.1)
            if (slot.node->repeat_index_name.empty())
                line(2, "(void)index;");
            // each body node is reached by walking down from the row root, the root included (§18.1, AD-13)
            for (const NodeSlot& body : slot.body)
                emit_row_walk(body);
            // every body assignment is rewritten, because a matched row shows the item it now holds (§18.1, AD-13)
            for (const NodeSlot& body : slot.body)
                emit_row_update_block(body);
            line(2, "// the body is recovered only to keep the generated signature uniform (§13.3)");
            line(2, "(void)self;");
            line(1, "}");
            m_object.clear();

            line(0, "");
            line(1, "albor::model::ItemKey " + m_class + "::Impl::key_of" + at + "(void* raw, const " + item + "& item) {");
            line(2, "// the context is recovered only to keep the generated signature uniform (§13.3)");
            line(2, "(void)static_cast<Impl*>(raw);");
            // the identity is the manifest field, because a row is keyed by a declared field (§18.1, AD-13)
            line(2, "// the identity is the manifest field the record marked, which is what a row is keyed by (§18.1, AD-13)");
            line(2, "return albor::model::ItemKey(item." + key->name + ");");
            line(1, "}");
            // a list box reads a row identity by index, which its selection navigates by (§18.1, AD-13)
            if (slot.list_host) {
                line(0, "");
                line(1, "albor::model::ItemKey " + m_class + "::Impl::key_at" + at + "(void* raw, std::size_t index) {");
                line(2, "// the context is recovered, because the reader reads the source the body owns (§13.3)");
                line(2, "auto* self = static_cast<Impl*>(raw);");
                line(2, "// the identity is the key of the item at that index, which is what the list selects by (§18.1, AD-13)");
                line(2, "return Impl::key_of" + at + "(raw, self->m_repeat_items" + at + "[index]);");
                line(1, "}");
            }
            m_repeat_item_name.clear();
            m_repeat_index_name.clear();
        }

        void ComponentEmitter::emit_row_walk(const NodeSlot& slot) {
            // the concrete class is what the walk casts to, because an assignment needs the widget setter (§11.3, §18.1)
            const std::string cls(info_of(std::string_view(slot.node->element_type)).class_name);
            // the body root is the node the view handed back, so its walk is a cast rather than a descent (§18.1, AD-13)
            if (slot.row_path.empty()) {
                line(2, "// the body root is the row itself, which the view handed back (§18.1, AD-13)");
                line(2, cls + "* const n" + std::to_string(slot.index) + " = static_cast<" + cls + "*>(row_root);");
                return;
            }
            // the parent is the slot that adopted this node, which preorder reached already (§8.1, §18.1)
            const std::size_t parent = slot.parent;
            // the step is the child position under the parent, which the walk recorded (§8.1, §18.1)
            const std::size_t position = slot.row_path.back();
            // the node is reached by its child position, which keeps the shape the author wrote (§18.1)
            line(2, cls + "* const n" + std::to_string(slot.index) + " = static_cast<" + cls + "*>(static_cast<UiNode*>(n" + std::to_string(parent) + ")->child_at(" + std::to_string(position) + "));");
        }

        void ComponentEmitter::emit_repeat_materialize(const RepeatSlot& slot) {
            // the suffix names every function of this repeat, which keeps them unique across repeats (§18.1)
            const std::string at = "_" + std::to_string(slot.index);
            // the container is the node the rows hang from, which exists wherever this repeat is built (§8.1, §18.1)
            const std::string container = "m_node_" + std::to_string(slot.parent);
            // a windowed repeat hangs under a viewport, so it owns its own rows (§8.2, AD-13)
            if (slot.virtualized) {
                // the view is built in a local, because the tree owns it once it is adopted (§8.2, AD-13)
                const std::string rows = "rows" + at;
                // a list box owns an internal viewport, so the rows are adopted into it (§8.2, §18.3)
                const std::string access = container + (slot.list_host ? "->scroll_view()." : "->");
                line(2, "// the windowed view owns the rows, keyed by the manifest identity (§8.2, AD-13)");
                line(2, "auto " + rows + " = std::make_unique<albor::model::ScrollableRows<" + item_type(slot) + ">>(0.0f, 64);");
                line(2, "// the row height comes from the viewport, which makes an index a position (§8.2, AD-13)");
                line(2, rows + "->set_row_extent(" + container + "->row_height());");
                line(2, "// the three plain functions the rows are built and matched through (§13.3, §18.1)");
                line(2, rows + "->set_view(&Impl::build_row" + at + ", &Impl::update_row" + at + ", &Impl::key_of" + at + ", this);");
                line(2, "// the rows are reconciled now, so the tree is complete at construction (§18.1)");
                line(2, "m_repeat_items" + at + " = m_repeat_source" + at + ".get();");
                line(2, rows + "->set_items(m_repeat_items" + at + ");");
                line(2, "// the viewport adopts the view, which is what hands ownership to the tree (§8.2, AD-13)");
                line(2, access + "add_child(std::move(" + rows + "));");
                line(2, "// the body keeps a view onto the rows, because the tree owns them from here (§8.2, AD-13)");
                line(2, "m_repeat" + at + " = static_cast<albor::model::ScrollableRows<" + item_type(slot) + ">*>(" + access + "child_at(0));");
                // a list box navigates the rows it windows, so it is told their identity and count (§18.1, §18.3)
                if (slot.list_host) {
                    line(2, "// the list is told how to name a row and how many there are, which is what navigation reads (§18.1, §18.3)");
                    line(2, container + "->set_key_reader(&Impl::key_at" + at + ", this);");
                    line(2, container + "->set_item_count(m_repeat_items" + at + ".size());");
                }
                return;
            }
            // the view is built against the container, because its rows hang where the repeat was written (§8.1, §18.1)
            line(2, "// the view owns the rows this repeat materializes, keyed by the manifest identity (§18.1, AD-13)");
            line(2, "m_repeat" + at + " = std::make_unique<albor::model::KeyedView<" + item_type(slot) + ">>(" + container + ", " + std::to_string(slot.offset) + ");");
            line(2, "// the rows are reconciled now, so the tree is complete at construction (§18.1)");
            reconcile(slot);
        }

        void ComponentEmitter::emit_repeat_binding(const RepeatSlot& slot) {
            // the suffix names every function of this repeat, which keeps them unique across repeats (§18.1)
            const std::string at = "_" + std::to_string(slot.index);
            // the sink joins the component scope, which gives the reconcile a unique id (§13.3, §18.1)
            line(2, "// the sink joins the component scope, which gives the reconcile a unique id (§13.3, §18.1)");
            line(2, "owner->register_property(m_repeat_source" + at + ");");
            // the binding is declared here, because the evaluator below writes through it (§13.3, §18.1)
            line(2, "// the binding is declared here, because the evaluator below writes through it (§13.3, §18.1)");
            line(2, "const PropertyId deps_repeat" + at + "[] = {" + dep_list(repeat_dependencies(slot)) + "};");
            line(2, "m_repeat_source" + at + ".bind_static(&Impl::evaluate_repeat" + at + ", this, deps_repeat" + at + ");");
        }

        void ComponentEmitter::emit_repeat_teardown(const RepeatSlot& slot) {
            // the suffix names every function of this repeat, which keeps them unique across repeats (§18.1)
            const std::string at = "_" + std::to_string(slot.index);
            // a repeat that is the whole guarded body owns its rows, so they are removed explicitly (§11.1, §18.1)
            const bool bare = !slot.offset_expression.empty();
            // a windowed repeat hands its view node back, because the row owner is the tree (§8.2, AD-13)
            if (slot.virtualized) {
                // a windowed body view is a child of the container, so it is removed from the tree (§8.2, AD-13)
                if (bare) {
                    // a list box keeps the view inside its viewport, so the removal targets that view (§8.2, §18.3)
                    const std::string access = "m_node_" + std::to_string(slot.parent) + (slot.list_host ? "->scroll_view()." : "->");
                    line(3, "(void)" + access + "remove_child(m_repeat" + at + ");");
                }
                line(3, "m_repeat" + at + " = nullptr;");
                return;
            }
            // a body that owns its rows directly has them removed from the container (§18.1, AD-13)
            if (bare)
                line(3, "m_repeat" + at + "->clear();");
            // the view stops naming the rows, because they died with the body or were cleared above (§11.1, §18.1)
            line(3, "m_repeat" + at + ".reset();");
        }

        void ComponentEmitter::reconcile(const RepeatSlot& slot) {
            // the suffix names every function of this repeat, which keeps them unique across repeats (§18.1)
            const std::string at = "_" + std::to_string(slot.index);
            // the source is read through the body, because the reconcile runs inside it (§18.1, AD-13)
            m_object = "this";
            // the item binding is not in scope here, because the source is a component property (§8.1, §18.1)
            m_repeat_item_name.clear();
            m_repeat_index_name.clear();
            // a guarded view exists only while its body does, so an absent body has nothing to reconcile (§11.1, §18.1)
            if (slot.parent_conditional != NO_CONDITIONAL)
                line(2, "if (m_repeat" + at + " == nullptr) return;");
            // the rows are reconciled against the source, matching by identity (§18.1, AD-13)
            if (slot.virtualized) {
                line(2, "m_repeat_items" + at + " = m_repeat_source" + at + ".get();");
                line(2, "m_repeat" + at + "->set_items(m_repeat_items" + at + ");");
                m_object.clear();
                return;
            }
            // a body that is the whole guarded repeat takes the runtime position of that body (§11.1, §18.1)
            if (!slot.offset_expression.empty())
                line(2, "m_repeat" + at + "->set_offset(" + slot.offset_expression + ");");
            line(2, "m_repeat" + at + "->reconcile(this, " + emit_expression(*slot.node->repeat_source) + ", &Impl::build_row" + at + ", &Impl::update_row" + at + ", &Impl::key_of" + at + ");");
            m_object.clear();
        }

        void ComponentEmitter::emit_repeat_members() {
            // each repeat contributes a view and three row functions, which is what a keyed row needs (§18.1, AD-13)
            for (const RepeatSlot& slot : m_repeats) {
                // the suffix names every member of this repeat, which keeps them unique across repeats (§18.1)
                const std::string at = "_" + std::to_string(slot.index);
                // the item type is the element of the source, which the view is keyed over (§8.1, §18.1)
                const std::string item = item_type(slot);
                line(0, "");
                // a windowed repeat views the rows the tree owns, because only the window is built (§8.2, AD-13)
                if (slot.virtualized) {
                    line(2, "// the view onto the windowed rows, which the tree owns as the viewport's child (§8.2, AD-13)");
                    line(2, "albor::model::ScrollableRows<" + item + ">* m_repeat" + at + " = nullptr;");
                    line(0, "");
                    line(2, "// the source the rows borrow, which the body owns so it outlives every frame (§8.2, AD-13)");
                    line(2, "std::vector<" + item + "> m_repeat_items" + at + ";");
                    // a list box navigates rows by index, so it needs a row identity per position (§18.1, AD-13)
                    if (slot.list_host) {
                        line(0, "");
                        line(2, "// read the identity of the row at an index, which is what the list selection navigates by (§18.1, AD-13)");
                        line(2, "static albor::model::ItemKey key_at" + at + "(void* raw, std::size_t index);");
                    }
                }
                // an unwindowed repeat hangs its rows from the container it was written in (§18.1, AD-13)
                else {
                    line(2, "// the view over the rows this repeat materializes, which owns them keyed (§18.1, AD-13)");
                    line(2, "std::unique_ptr<albor::model::KeyedView<" + item + ">> m_repeat" + at + ";");
                }
                line(0, "");
                line(2, "// materialize one row from its item, which is what a new key builds (§18.1, AD-13)");
                line(2, "static std::unique_ptr<UiNode> build_row" + at + "(void* raw, const " + item + "& item, std::size_t index);");
                line(0, "");
                line(2, "// rewrite one matched row from the item it now shows, which is what a moved key does (§18.1, AD-13)");
                line(2, "static void update_row" + at + "(void* raw, UiNode& row, const " + item + "& item, std::size_t index);");
                line(0, "");
                line(2, "// read the identity an item carries, which is the field the manifest marked (§18.1, AD-13)");
                line(2, "static albor::model::ItemKey key_of" + at + "(void* raw, const " + item + "& item);");
                line(0, "");
                line(2, "// reconcile the rows against the source, which runs when the source changes (§18.1, AD-13)");
                line(2, "void reconcile" + at + "();");
                line(0, "");
                line(2, "// the source the rows are reconciled against, which the engine keeps current (§18.1, §13.3)");
                line(2, "Property<std::vector<" + item + ">> m_repeat_source" + at + ";");
                line(0, "");
                line(2, "// recompute the rows when any source they read changes, which is what keeps them live (§18.1)");
                line(2, "static std::vector<" + item + "> evaluate_repeat" + at + "(void* raw);");
            }
        }

        void ComponentEmitter::emit_evaluators() {
            // the evaluator output is a set of functions, which the implementation unit appends (§13.3)
            for (const NodeSlot& slot : m_nodes) {
                // the evaluator is walked per assignment, which matches the bind above (§13.3)
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // a constant assignment has no evaluator, because the builder applies it directly (§13.3)
                    if (assignment.dependencies.empty())
                        continue;
                    const std::string evaluator = "evaluate_" + std::to_string(slot.index) + "_" + assignment_name(slot, assignment);
                    line(0, "");
                    line(1, cpp_type(assignment.type) + " " + m_class + "::Impl::" + evaluator + "(void* raw) {");
                    line(2, "// the body is recovered from the context, which keeps the path allocation free (§13.3)");
                    line(2, "auto* self = static_cast<Impl*>(raw);");
                    m_object = "self";
                    line(2, "// the value is computed once, which the widget and the sink both take (§13.3)");
                    // a pointer value stays mutable, because the widget setter takes a non-const command (§18.1, AD-15)
                    const std::string value_type = cpp_type(assignment.type);
                    line(2, (value_type.ends_with('*') ? std::string() : std::string("const ")) + value_type + " value = " + emit_expression(*assignment.value) + ";");
                    // a body that is not built writes nothing, because the node does not exist yet (§11.1)
                    if (slot.conditional != NO_CONDITIONAL) {
                        line(2, "// the conditional body may be absent, so nothing is written when it is (§11.1)");
                        line(2, "if (self->m_node_" + std::to_string(slot.index) + " == nullptr)");
                        line(3, "return value;");
                    }
                    // the widget setter receives the value, which is what makes the binding visible (§13.3)
                    if (slot.node->element_type == "Canvas" && (assignment.name == "width" || assignment.name == "height")) {
                        // the width track updates first, which the intrinsic size then combines (§13.3)
                        const bool width = assignment.name == "width";
                        line(2, "// the " + std::string(width ? "width" : "height") + " track updates, which the intrinsic size reads (§11.3)");
                        line(2, "self->m_canvas_" + std::string(width ? "w" : "h") + "_" + std::to_string(slot.index) + " = value;");
                        line(2, "// the canvas resizes, which is what the binding changes (§11.3)");
                        line(2, "self->m_node_" + std::to_string(slot.index) + "->set_intrinsic_size(Size{self->m_canvas_w_" + std::to_string(slot.index) + ", self->m_canvas_h_" + std::to_string(slot.index) + "});");
                    }
                    // a bound viewport extent updates its track and re-applies the pair (§8.2, §11.3)
                    else if ((slot.node->element_type == "ScrollView" || slot.node->element_type == "ListBox") && (assignment.name == "viewport_width" || assignment.name == "viewport_height")) {
                        // the width track updates first, which the viewport extent then combines (§11.3)
                        const bool width = assignment.name == "viewport_width";
                        line(2, "// the " + std::string(width ? "width" : "height") + " track updates, which the viewport reads (§11.3)");
                        line(2, "self->m_viewport_" + std::string(width ? "w" : "h") + "_" + std::to_string(slot.index) + " = value;");
                        line(2, "self->m_node_" + std::to_string(slot.index) + "->set_viewport_extent(Size{self->m_viewport_w_" + std::to_string(slot.index) + ", self->m_viewport_h_" + std::to_string(slot.index) + "});");
                    }
                    // a bound offset writes the widget property, so the evaluator only produces the value (§7.3)
                    else if (slot.node->element_type == "ScrollView" && assignment.name == "offset") {
                        line(2, "// the widget property takes this value, so nothing is set here (§7.3, AD-24)");
                        line(2, "(void)value;");
                    }
                    else {
                        const std::string setter = setter_of(std::string_view(slot.node->element_type), assignment.name);
                        line(2, "// the widget shows the computed value, which is what makes the binding visible (§13.3)");
                        line(2, "self->m_node_" + std::to_string(slot.index) + "->" + std::string(setter) + "(value);");
                    }
                    line(2, "// the computed value is returned, which the engine stores as the bound value (§13.3)");
                    line(2, "return value;");
                    line(1, "}");
                    m_object.clear();
                }
            }
        }

        void ComponentEmitter::emit_computes() {
            // the evaluator output is a set of functions, which the implementation unit appends (§13.3)
            for (const CheckedProperty& property : m_component.properties) {
                // a default with no sources is applied directly, so it needs no evaluator (§13.3)
                if (!property.has_default || property.default_dependencies.empty())
                    continue;
                // the evaluator is named after the property, which the builder registered (§13.3)
                const std::string& name = m_property_names.at(property.name);
                line(0, "");
                line(1, cpp_type(property.type) + " " + m_class + "::Impl::compute_" + name + "(void* raw) {");
                line(2, "// the body is recovered from the context, which keeps the path allocation free (§13.3)");
                line(2, "auto* self = static_cast<Impl*>(raw);");
                m_object = "self";
                line(2, "// the fresh value is computed, which the engine stores in the property (§13.3)");
                line(2, "const " + cpp_type(property.type) + " value = " + emit_expression(*property.default_value) + ";");
                line(2, "// the computed value is returned, which the engine records as the bound value (§13.3)");
                line(2, "return value;");
                line(1, "}");
                m_object.clear();
            }
        }

        void ComponentEmitter::emit_handlers() {
            // the handler output is a set of functions, which the implementation unit appends (§11.3)
            for (const NodeSlot* slot_ptr : handler_slots()) {
                // the slot is read by reference, because every emitted name comes from it (§11.3)
                const NodeSlot& slot = *slot_ptr;
                // each handler is emitted on its own, which the builder wired above (§11.3)
                for (const CheckedHandler& handler : slot.node->handlers) {
                    const std::string handle = handler_name(slot, handler.name);
                    line(0, "");
                    line(1, "void " + m_class + "::Impl::" + handle + "(void* raw" + handler_signature(slot.node->element_type, handler.name) + ") {");
                    line(2, "// the body is recovered from the context, which keeps the path allocation free (§13.3)");
                    line(2, "auto* self = static_cast<Impl*>(raw);");
                    m_object = "self";
                    // the signal parameters are readable as names, because they are the arguments this body took (§11.1)
                    m_signal_parameters.clear();
                    // their types are published too, because a conversion in the body resolves against them (§11.3)
                    m_signal_parameter_types = signal_parameter_types(slot.node->element_type, handler.name);
                    // the generated name is paired with its written name, which is the key the body resolves (§11.3)
                    const std::vector<std::pair<std::string, std::string>> named_parameters = named_signal_params(slot.node->element_type, handler.name);
                    for (std::size_t index = 0; index < named_parameters.size(); index++)
                        m_signal_parameters.emplace_back(index < m_signal_parameter_types.size() ? m_signal_parameter_types[index].first : std::string{}, named_parameters[index].second);
                    // a body that reads no context still carries it, so the generated signature stays uniform (§13.3)
                    if (handler.body.empty())
                        line(2, "(void)self;");
                    // each statement is emitted as a write, a signal invocation or a built-in method (§11.3)
                    for (const CheckedStatement& statement : handler.body) {
                        // an assignment writes the target property, which the engine settles (§11.3)
                        if (statement.kind == HandlerStatementKind::Assignment) {
                            line(2, "// the written assignment runs, which updates the component property (§11.3)");
                            line(2, "self->m_" + property_name(statement.target) + ".set(" + emit_expression(*statement.value) + ");");
                        }
                        // a built-in method either fires a command or mutates a collection in place (§11.1, §18.1)
                        else if (statement.kind == HandlerStatementKind::PropertyMethod) {
                            // the property name is shared, because the mutation writes through it (§11.3)
                            const std::string property = "self->m_" + property_name(statement.target);
                            // a command invocation fires the action in the slot and needs no working copy (§18.1, AD-15)
                            if (statement.method == "invoke") {
                                line(2, "// the shared action is invoked, and an unfilled slot makes it a no-op (§18.1, AD-15)");
                                line(2, "if (Command* command = " + property + ".get())");
                                line(3, "(void)command->invoke();");
                            }
                            // clear drops every element, which needs no working copy (§11.1)
                            else if (statement.method == "clear") {
                                line(2, "// the collection is emptied, which the engine settles (§11.1)");
                                line(2, property + ".set({});");
                            }
                            else {
                                // the mutation is scoped, so each statement owns its working names (§11.1)
                                line(2, "{");
                                // a working copy is taken, because the mutation rebuilds the vector it sets back (§11.1)
                                line(3, "// a working copy of the collection is taken, which the mutation rebuilds (§11.1)");
                                line(3, "auto list = " + property + ".get();");
                                // the index is bound once, because both the bounds check and the access read it (§11.1)
                                if (statement.method == "remove_at" || statement.method == "set") {
                                    line(3, "// the index is read once, because the bounds check and the access agree on it (§11.1)");
                                    line(3, "const int index = " + emit_expression(*statement.arguments.at(0)) + ";");
                                }
                                // the element is appended, which grows the collection by one (§11.1)
                                if (statement.method == "append") {
                                    line(3, "// the element is pushed, which grows the collection by one (§11.1)");
                                    line(3, "list.push_back(" + emit_expression(*statement.arguments.at(0)) + ");");
                                }
                                // the element at the index is erased, which shrinks the collection by one (§11.1)
                                else if (statement.method == "remove_at") {
                                    line(3, "// the element is erased when the index is in range, which shrinks the collection (§11.1)");
                                    line(3, "if (index >= 0 && index < static_cast<int>(list.size()))");
                                    line(4, "list.erase(list.begin() + index);");
                                }
                                // the element at the index is replaced, which keeps the size (§11.1)
                                else if (statement.method == "set") {
                                    line(3, "// the element is replaced when the index is in range, which keeps the size (§11.1)");
                                    line(3, "if (index >= 0 && index < static_cast<int>(list.size()))");
                                    line(4, "list[static_cast<std::size_t>(index)] = " + emit_expression(*statement.arguments.at(1)) + ";");
                                }
                                // the rebuilt collection is set back, which the engine settles (§11.1)
                                line(3, "// the rebuilt collection is set back, which the engine settles (§11.1)");
                                line(3, property + ".set(std::move(list));");
                                line(2, "}");
                            }
                        }
                        // a field write copies the record, writes the field and sets it back (§11.1)
                        else if (statement.kind == HandlerStatementKind::FieldAssignment) {
                            // the property name is shared, because the write goes through it (§11.3)
                            const std::string property = "self->m_" + property_name(statement.target);
                            // the mutation is scoped, so the statement owns its working name (§11.1)
                            line(2, "{");
                            // a working copy is taken, because the field write rebuilds the record it sets back (§11.1)
                            line(3, "// a working copy of the record is taken, which the field write rebuilds (§11.1)");
                            line(3, "auto record = " + property + ".get();");
                            // the field is assigned, which is the whole point of the write (§11.1)
                            line(3, "record." + statement.field + " = " + emit_expression(*statement.value) + ";");
                            // the rebuilt record is set back, which the engine settles (§11.1)
                            line(3, property + ".set(std::move(record));");
                            line(2, "}");
                        }
                        // an invocation reports the slot, which the host installed (§11.3)
                        else {
                            std::string arguments;
                            // each argument appends its own text, which is the invocation order (§11.3)
                            for (const SharedExpression& argument : statement.arguments) {
                                // a comma joins the earlier arguments, which is how a call reads (§11.3)
                                if (!arguments.empty())
                                    arguments += ", ";
                                arguments += emit_expression(*argument);
                            }
                            line(2, "// the written invocation runs, which reports the component signal (§11.3)");
                            line(2, "if (self->m_on_" + signal_name(statement.target) + ")");
                            line(3, "self->m_on_" + signal_name(statement.target) + "(" + arguments + ");");
                        }
                    }
                    line(1, "}");
                    m_object.clear();
                    m_signal_parameters.clear();
                    m_signal_parameter_types.clear();
                }
            }
        }

        std::string ComponentEmitter::handler_name(const NodeSlot& slot, std::string_view signal) const {
            // a row body takes its own prefix, because its index counts row bodies across the component (§18.1, §11.3)
            const std::string prefix = slot.row_body ? "handle_row_" : "handle_";
            // the name joins the slot index and the resolved signal, which the wiring and the definition share (§11.3)
            return prefix + std::to_string(slot.index) + "_" + element_signal_name(slot.node->element_type, signal);
        }

        std::string ComponentEmitter::handler_lambda(const NodeSlot& slot, const CheckedHandler& handler, std::string_view capture) const {
            // the written body is the generated function, which every path runs (§11.3)
            const std::string body = handler_name(slot, handler.name);
            // a builtin context-menu request carries a point, while the language body reads the two scalars (§8.3)
            if (handler.name == "context_menu" && !declared_component(slot.node->element_type) && native_construction(slot.node->element_type) == nullptr)
                return "[" + std::string(capture) + "](Point point) { " + body + "(" + std::string(capture) + ", point.x, point.y); }";
            // the lambda carries the signal parameters by name, so the body reads what the widget raised (§11.3)
            const std::vector<std::pair<std::string, std::string>> named = named_signal_params(slot.node->element_type, handler.name);
            std::string lambda_parameters;
            std::string lambda_arguments;
            // each parameter joins both lists, because a lambda declares and forwards the same names (§11.3)
            for (const std::pair<std::string, std::string>& parameter : named) {
                lambda_parameters += (lambda_parameters.empty() ? "" : ", ") + parameter.first + " " + parameter.second;
                lambda_arguments += (lambda_arguments.empty() ? "" : ", ") + parameter.second;
            }
            // the wiring forwards every parameter, which is how the body reads the raised value (§11.3)
            return "[" + std::string(capture) + "](" + lambda_parameters + ") { " + body + "(" + std::string(capture) + (lambda_arguments.empty() ? "" : ", " + lambda_arguments) + "); }";
        }

        std::vector<const ComponentEmitter::NodeSlot*> ComponentEmitter::handler_slots() const {
            // the component's own nodes come first, because a handler may sit anywhere in the open tree (§11.3)
            std::vector<const NodeSlot*> slots;
            for (const NodeSlot& slot : m_nodes)
                slots.push_back(&slot);
            // each repeat contributes its row body, because a row node carries its own handler (§18.1, AD-13)
            for (const RepeatSlot& repeat : m_repeats)
                for (const NodeSlot& slot : repeat.body)
                    slots.push_back(&slot);
            // each menu row contributes its local action, because the builder wires it at open time (§8.3)
            for (const NodeSlot& slot : m_menu_slots)
                slots.push_back(&slot);
            return slots;
        }

        void ComponentEmitter::emit_draw_bodies() {
            // the draw output is one function per canvas, which the builder wired above (§6.4)
            for (const NodeSlot& slot : m_nodes) {
                // a node with no draw block contributes nothing, because it paints itself (§6.4)
                if (slot.node->draw_calls.empty())
                    continue;
                // the body is named after the node, because a canvas may write several (§6.4)
                const std::string body = "draw_" + std::to_string(slot.index) + "_body";
                line(0, "");
                line(1, "void " + m_class + "::Impl::" + body + "(void* raw, RenderContext& context) {");
                line(2, "// the body is recovered from the context, which keeps the path allocation free (§13.3)");
                line(2, "auto* self = static_cast<Impl*>(raw);");
                line(2, "// the canvas extent is read here, because a drawing is laid out in the node (§6.4)");
                line(2, "const float canvas_width = self->m_node_" + std::to_string(slot.index) + "->bounds().width;");
                line(2, "const float canvas_height = self->m_node_" + std::to_string(slot.index) + "->bounds().height;");
                // the origin is the node corner, because a recorded rect is absolute in the scene (§6.1, §6.2)
                line(2, "const Rect canvas_bounds = self->m_node_" + std::to_string(slot.index) + "->bounds();");
                line(2, "const Point canvas_origin{canvas_bounds.x, canvas_bounds.y};");
                m_object = "self";
                // the extent names resolve inside the body, because that is where the layout answers (§6.4)
                m_draw_extent = true;
                // the canvas index lets a measure call reach the node that owns the text engine (§6.4, §9.1)
                m_draw_node_index = slot.index;
                // the paint is declared once, because a block fills and then draws with it (§6.2)
                bool painted = false;
                // each call emits one primitive, which the vocabulary the checker matched (§6.4)
                for (std::size_t call_index = 0; call_index < slot.node->draw_calls.size(); call_index++) {
                    // the call is read by name, because the line primitive needs a stable local (§6.4)
                    const CheckedDrawCall& call = slot.node->draw_calls.at(call_index);
                    // the paint is declared for the first primitive that records one (§6.2)
                    if (!painted && call.primitive != "stroke_line") {
                        line(2, "// the paint every filled or composited primitive records (§6.2)");
                        line(2, "Paint paint;");
                        painted = true;
                    }
                    // the arguments render in written order, which the primitive layout below names (§6.4)
                    std::vector<std::string> values;
                    values.reserve(call.arguments.size());
                    for (const SharedExpression& argument : call.arguments)
                        values.push_back(emit_expression(*argument));
                    // the origin is the canvas corner plus the written offset, because the scene is absolute (§6.2)
                    const auto x = [&values](std::size_t index) { return "canvas_origin.x + " + values.at(index); };
                    // the vertical coordinate follows the same origin, because both axes are node relative (§6.2)
                    const auto y = [&values](std::size_t index) { return "canvas_origin.y + " + values.at(index); };
                    // the rectangle is built from the first four numbers, which every rectangular primitive shares (§6.4)
                    const auto rect = [&x, &y, &values] { return "Rect::from_origin_size(Point{" + x(0) + ", " + y(1) + "}, Size{" + values.at(2) + ", " + values.at(3) + "})"; };
                    // the final argument is the colour, because every primitive that paints ends with one (§6.4)
                    const std::string& colour = values.back();
                    line(2, "// the " + call.primitive + " primitive records what it draws into the context (§6.4)");
                    if (call.primitive == "fill_rect") {
                        line(2, "paint = Paint{};");
                        line(2, "paint.fill = " + colour + ";");
                        line(2, "context.draw_rect(" + rect() + ", paint);");
                    }
                    else if (call.primitive == "stroke_rect") {
                        line(2, "paint = Paint{};");
                        line(2, "paint.stroke = " + colour + ";");
                        line(2, "paint.stroke_width = " + values.at(4) + ";");
                        line(2, "context.draw_rect(" + rect() + ", paint);");
                    }
                    else if (call.primitive == "fill_rounded_rect") {
                        line(2, "paint = Paint{};");
                        line(2, "paint.fill = " + colour + ";");
                        line(2, "context.draw_rounded_rect(" + rect() + ", " + values.at(4) + ", paint);");
                    }
                    else if (call.primitive == "stroke_rounded_rect") {
                        line(2, "paint = Paint{};");
                        line(2, "paint.stroke = " + colour + ";");
                        line(2, "paint.stroke_width = " + values.at(5) + ";");
                        line(2, "context.draw_rounded_rect(" + rect() + ", " + values.at(4) + ", paint);");
                    }
                    else if (call.primitive == "stroke_line") {
                        line(2, "const Point line_" + std::to_string(call_index) + "[] = {Point{" + x(0) + ", " + y(1) + "}, Point{" + x(2) + ", " + y(3) + "}};");
                        line(2, "context.draw_polyline(std::span<const Point>(line_" + std::to_string(call_index) + "), StrokeStyle{" + colour + ", " + values.at(4) + "});");
                    }
                    else if (call.primitive == "fill_circle" || call.primitive == "stroke_circle") {
                        // a circle is a square whose corner radius is half its side (§6.4)
                        const std::string diameter = "(" + values.at(2) + " * 2.0f)";
                        const std::string circle_rect = "Rect::from_origin_size(Point{" + x(0) + " - " + values.at(2) + ", " + y(1) + " - " + values.at(2) + "}, Size{" + diameter + ", " + diameter + "})";
                        line(2, "paint = Paint{};");
                        if (call.primitive == "fill_circle") {
                            line(2, "paint.fill = " + colour + ";");
                        }
                        else {
                            line(2, "paint.stroke = " + colour + ";");
                            line(2, "paint.stroke_width = " + values.at(3) + ";");
                        }
                        line(2, "context.draw_rounded_rect(" + circle_rect + ", " + values.at(2) + ", paint);");
                    }
                    else if (call.primitive == "draw_text") {
                        line(2, "paint = Paint{};");
                        line(2, "paint.fill = " + colour + ";");
                        line(2, "context.draw_text(self->m_node_" + std::to_string(slot.index) + "->measure_text(" + values.at(0) + ", " + values.at(3) + "), Point{" + x(1) + ", " + y(2) + "}, paint);");
                    }
                    else {
                        // the last vocabulary entry is an image, which the context composites into its destination (§6.4)
                        const std::string image_rect = "Rect::from_origin_size(Point{" + x(1) + ", " + y(2) + "}, Size{" + values.at(3) + ", " + values.at(4) + "})";
                        line(2, "paint = Paint{};");
                        line(2, "paint.fill = " + colour + ";");
                        line(2, "context.draw_image(" + values.at(0) + ", " + image_rect + ", paint);");
                    }
                }
                m_draw_extent = false;
                m_object.clear();
                line(1, "}");
            }
        }

        void ComponentEmitter::emit_float_helper() {
            line(0, "");
            line(1, "// render a float as the shortest text that reads it back, which is what a readout shows (§11.3)");
            line(1, "std::string " + m_stem + "_float_to_text(float value) {");
            line(2, "// six digits is the shortest form that reads a float back exactly, which is what %g guarantees (§11.3)");
            line(2, "std::array<char, 32> buffer{};");
            line(2, "const int written = std::snprintf(buffer.data(), buffer.size(), \"%g\", value);");
            line(2, "if (written <= 0 || static_cast<std::size_t>(written) >= buffer.size())");
            line(3, "return std::to_string(value);");
            // the text ends where snprintf says, because the array may hold more (§11.3)
            line(2, "std::string text(buffer.data(), static_cast<std::size_t>(written));");
            line(2, "// a whole value renders without a decimal point, because a readout should not say 2 (§11.3)");
            line(2, "if (text.find('.') == std::string::npos && text.find('e') == std::string::npos && text.find('E') == std::string::npos)");
            line(3, "text += \".0\";");
            line(2, "return text;");
            line(1, "}");
        }

        void ComponentEmitter::emit_color_helper() {
            line(0, "");
            line(1, "// render a colour as hex text, which is what the string conversion produces (§11.3)");
            line(1, "std::string " + m_stem + "_color_to_hex(Color value) {");
            line(2, "// the red channel is printed first, which is the digit pair at the front (§11.3)");
            line(2, "const unsigned int red = static_cast<unsigned int>(value.red * 255.0f + 0.5f);");
            line(2, "// the green channel follows the red, which is the digit pair in the middle (§11.3)");
            line(2, "const unsigned int green = static_cast<unsigned int>(value.green * 255.0f + 0.5f);");
            line(2, "// the blue channel follows the green, which is the digit pair at the end (§11.3)");
            line(2, "const unsigned int blue = static_cast<unsigned int>(value.blue * 255.0f + 0.5f);");
            line(2, "// the buffer holds the six digits and the terminator, which is the whole text (§11.3)");
            line(2, "char buffer[8];");
            line(2, "// the channels are printed, which is the #RRGGBB spelling of §11.1 (§11.3)");
            line(2, "std::snprintf(buffer, sizeof(buffer), \"#%02X%02X%02X\", red, green, blue);");
            line(2, "// the text is returned, which concatenation and the label both take (§11.3)");
            line(2, "return std::string(buffer);");
            line(1, "}");
        }

        std::string ComponentEmitter::emit_record_construction(const RecordConstructionExpression& construction) {
            // the written name resolves to the record, which the checker already confirmed exists (§11.1)
            const ValueType type = m_catalog == nullptr ? error_type() : resolve_type_name(construction.type_name, *m_catalog);
            // only a record renders here, because the checker rejected any other construction (§11.1)
            const RecordType* record = type.is(TypeKind::Native) ? m_catalog->find_record(type.native_name()) : nullptr;
            // a construction the checker rejected cannot render, which the empty literal stands in for (§11.3)
            if (record == nullptr)
                return emit_string_literal({});
            // the record's name opens the initialiser, which is the type the value lands in (§11.1)
            std::string out = cpp_type(type) + "{";
            // each field is offered its written value, because designated initializers follow declaration order (§11.1)
            for (const RecordFieldType& field : record->fields) {
                // the written field is looked up per declared field, because the written order may differ (§11.1)
                const ConstructionField* provided = nullptr;
                for (const ConstructionField& candidate : construction.fields)
                    if (candidate.name == field.name) {
                        // the match is kept, because the value renders for exactly this field (§11.1)
                        provided = &candidate;
                        break;
                    }
                // a field the construction left out stays value initialised, which a partial construction means (§11.1)
                if (provided == nullptr)
                    continue;
                // a comma joins the earlier fields, which is how an initialiser list reads (§11.1)
                if (out.back() != '{')
                    out += ", ";
                out += "." + field.name + " = " + emit_expression(*provided->value);
            }
            // the closing brace ends the initialiser (§11.1)
            return out + "}";
        }

        std::string ComponentEmitter::emit_expression(const Expression& expression) {
            // a literal renders from its value, which carries its own spelling (§11.3)
            if (const auto* literal = dynamic_cast<const LiteralExpression*>(&expression))
                return emit_literal(*literal);
            // a translation is resolved through the catalog, which is what makes @tr mean something (§9.2, §11.3)
            if (const auto* translation = dynamic_cast<const TranslationExpression*>(&expression))
                return "albor::i18n::translate(" + emit_string_literal(translation->text) + ")";
            // an embedded image renders as its accessor call, which registers the bytes once (§6.4)
            if (const auto* image = dynamic_cast<const ImageExpression*>(&expression))
                return m_assets.accessor(*image);
            // a construction renders in the record's declared field order, which designated initializers require (§11.1)
            if (const auto* construction = dynamic_cast<const RecordConstructionExpression*>(&expression))
                return emit_record_construction(*construction);
            // a reference reads the property member, which is the reactive value (§11.3)
            if (const auto* reference = dynamic_cast<const PropertyExpression*>(&expression)) {
                // a repeat item is the row parameter, because the body binds it for the row being built (§11.1, §18.1)
                if (!m_repeat_item_name.empty() && reference->name == m_repeat_item_name)
                    return "item";
                // a repeat index is the row position, because the body binds it for the row being built (§11.1, §18.1)
                if (!m_repeat_index_name.empty() && reference->name == m_repeat_index_name)
                    return "index";
                // the canvas extent is the arranged node, which only a draw body reads (§6.4)
                if (m_draw_extent && reference->name == "canvas_width")
                    return "canvas_width";
                if (m_draw_extent && reference->name == "canvas_height")
                    return "canvas_height";
                // a signal parameter is the handler argument, which the catalog names for the body (§11.1)
                for (const std::pair<std::string, std::string>& parameter : m_signal_parameters) {
                    // the written name decides, so a parameter resolves to the forwarded argument (§11.3)
                    if (parameter.first == reference->name)
                        return parameter.second;
                }
                // a function parameter is the argument the static function received, which the body reads by name (§11.1)
                for (const std::pair<std::string, ValueType>& parameter : m_function_parameters) {
                    // the name decides, so a parameter resolves to the argument the call passed (§11.1)
                    if (parameter.first == reference->name)
                        return m_function_parameter_names.at(parameter.first);
                }
                // a declared command is handed out as the pointer a widget binds, because the body owns it (§18, AD-15)
                if (command_named(reference->name) != nullptr)
                    return m_object.empty() ? "m_command_" + command_name(reference->name) + ".get()" : m_object + "->m_command_" + command_name(reference->name) + ".get()";
                // a name no property declares may still be a module-scoped value, which is the file-level static (§11.1)
                if (global_named(reference->name) != nullptr)
                    return m_file_names.globals.at(reference->name);
                return m_object.empty() ? "m_" + property_name(reference->name) + ".get()" : m_object + "->m_" + property_name(reference->name) + ".get()";
            }
            // a conversion renders through its operand, which the operand type decides (§11.3)
            if (const auto* conversion = dynamic_cast<const ConversionExpression*>(&expression))
                return emit_conversion(*conversion);
            // a colour operation renders as the method call it names, which the core colour carries (§6.1)
            if (const auto* call = dynamic_cast<const CallExpression*>(&expression))
                return emit_call(*call);
            // a binary application renders its operands, which keep the written parentheses (§11.3)
            if (const auto* binary = dynamic_cast<const BinaryExpression*>(&expression))
                return emit_binary(*binary);
            // a unary application renders its operand, which keeps the written parentheses (§11.3)
            if (const auto* unary = dynamic_cast<const UnaryExpression*>(&expression))
                return emit_unary(*unary);
            // a grouping re-emits its inner expression, which keeps the written parentheses (§11.3)
            if (const auto* grouping = dynamic_cast<const GroupingExpression*>(&expression))
                return "(" + emit_expression(*grouping->inner) + ")";
            // a bracketed list renders as a braced initialiser, whose element type comes from the checker (§8.1)
            if (const auto* array = dynamic_cast<const ArrayExpression*>(&expression))
                return emit_array(*array);
            // a field read renders as the member access the record declares (§11.2, AD-17)
            if (const auto* access = dynamic_cast<const FieldAccessExpression*>(&expression)) {
                // a written value renders as the enumerator the set declares, which the checker resolved (§11.1, §8.2)
                if (const auto* set_name = dynamic_cast<const PropertyExpression*>(access->object.get()); set_name != nullptr) {
                    // the catalog carries a declared set first, and the builtin table is the fallback (§11.1)
                    const NamedValueSet* set = m_catalog != nullptr ? m_catalog->find_named_value_set(set_name->name) : find_named_value_set(set_name->name);
                    // the name decides, so a written value resolves to exactly one set (§11.1)
                    if (set != nullptr) {
                        // the member decides the enumerator, because the two spellings differ (§11.3, §8.2)
                        if (const NamedValueMember* member = set->find_member(access->field); member != nullptr)
                            return "albor::" + (set->cpp_name.empty() ? set->name : set->cpp_name) + "::" + member->code;
                    }
                }
                return emit_expression(*access->object) + "." + access->field;
            }
            // a form the checker rejected cannot render, which the empty literal stands in for (§11.3)
            return emit_string_literal({});
        }

        std::string ComponentEmitter::emit_literal(const LiteralExpression& literal) {
            // an integer is emitted as written, because its digits are the value (§11.3)
            if (literal.kind == LiteralExpression::Kind::Integer)
                return literal.text.empty() ? "0" : literal.text;
            // a float is emitted as the shortest round trip, which reads the hex form too (§11.3)
            if (literal.kind == LiteralExpression::Kind::Float)
                return shortest_float(parse_number(literal.text));
            // a string is re-escaped, which keeps the C++ literal identical (§11.3)
            if (literal.kind == LiteralExpression::Kind::String)
                return emit_string_literal(literal.text);
            // a colour is emitted as its constructor, which scales the channels (§11.3)
            if (literal.kind == LiteralExpression::Kind::Color)
                return emit_color_literal(literal.text);
            // a length is emitted as its number, because layout is logical and the surface owns the density (§11.3, AD-27)
            if (literal.kind == LiteralExpression::Kind::Length) {
                // the trailing unit is removed, because only the logical number reaches the C++ (§11.3, AD-27)
                std::string_view text = literal.text;
                // the two logical units spell the tail, which the number precedes (§11.3, AD-27)
                if (ends_with(text, "px"))
                    text.remove_suffix(2);
                return shortest_float(parse_number(text));
            }
            // a truth literal is emitted as its keyword, which is the only spelling (§11.3)
            return literal.text;
        }

        std::string ComponentEmitter::emit_array(const ArrayExpression& array) {
            // an empty list renders as braces, because the target property names the element type it needs (§8.1)
            if (array.elements.empty())
                return "{}";
            // the collection is named so the initialiser lands in exactly that type rather than a deduced one (§8.1)
            std::string out = cpp_type(type_of(array)) + "{";
            // each element appends itself in written order, which is the order the collection preserves (§8.1)
            for (std::size_t index = 0; index < array.elements.size(); index++) {
                // a comma joins the earlier elements, which is how an initialiser list reads (§8.1)
                if (index != 0)
                    out += ", ";
                out += emit_expression(*array.elements.at(index));
            }
            // the closing brace ends the initialiser (§8.1)
            return out + "}";
        }

        std::string ComponentEmitter::emit_call(const CallExpression& call) {
            // a call to a declared function renders as a plain C++ call, which the static function above defines (§11.1)
            if (m_file_names.functions.contains(call.function)) {
                // the arguments render in written order, because the call reads them left to right (§11.1)
                std::string out = m_file_names.functions.at(call.function) + "(";
                for (std::size_t index = 0; index < call.arguments.size(); index++) {
                    // a comma joins the earlier arguments, which is how a C++ argument list reads (§11.1)
                    if (index != 0)
                        out += ", ";
                    out += emit_expression(*call.arguments.at(index));
                }
                // the list is closed, which is what a call needs (§11.1)
                return out + ")";
            }
            // a draw block measures a run through its canvas, which is the only node that owns a text engine (§6.4, §9.1)
            if (m_draw_extent && call.function == "measure_text")
                return "self->m_node_" + std::to_string(m_draw_node_index) + "->measure_text(" + emit_expression(*call.arguments.at(0)) + ", " + emit_expression(*call.arguments.at(1)) + ").size.width";
            // the colour renders first, because every operation is a method on it (§6.1)
            const std::string colour = emit_expression(*call.arguments.at(0));
            // the amount renders second, because it is the fraction or alpha the operation works by (§6.1)
            const std::string amount = emit_expression(*call.arguments.at(1));
            // the three operations are spelled as the methods core/paint.h declares (§6.1)
            if (call.function == "transparentize")
                return "(" + colour + ").transparentized(" + amount + ")";
            // an alpha modulation scales the alpha rather than replacing it (§6.1)
            if (call.function == "alpha")
                return "(" + colour + ").with_alpha(" + amount + ")";
            // an alpha replacement sets the alpha outright, which is what an explicit opacity asks for (§6.1)
            return "(" + colour + ").alpha_set(" + amount + ")";
        }

        std::string ComponentEmitter::emit_conversion(const ConversionExpression& conversion) {
            // the operand renders first, which every target wraps (§11.3)
            const std::string operand = emit_expression(*conversion.value);
            // the operand type decides the form, which mirrors the conversion rules (§11.3)
            const TypeKind from = type_of(*conversion.value).kind();
            // a string target renders the value as text, which each type spells differently (§11.3)
            if (conversion.target_type == "string") {
                // a colour has its own text spelling, which the helper below produces (§11.3)
                if (from == TypeKind::Color) {
                    // the helper is needed, which the source then includes and defines (§11.3)
                    m_uses_color_helper = true;
                    return m_stem + "_color_to_hex(" + operand + ")";
                }
                // a bool renders as the truth words, which the ternary spells (§11.3)
                if (from == TypeKind::Bool)
                    return "(" + operand + " ? std::string(\"true\") : std::string(\"false\"))";
                // a text renders as itself, which is the identity of the conversion (§11.3)
                if (from == TypeKind::String)
                    return "(" + operand + ")";
                // a whole number renders without a decimal, because a readout should not say 2.000000 (§11.3)
                if (from == TypeKind::Int)
                    return "std::to_string(" + operand + ")";
                // a float renders through the shortest round trip, which to_string lacks (§11.3)
                m_uses_float_helper = true;
                return m_stem + "_float_to_text(" + operand + ")";
            }
            // an integer target parses or narrows, which the operand type decides (§11.3)
            if (conversion.target_type == "int") {
                // a text parses, which reads the digits off the string (§11.3)
                if (from == TypeKind::String)
                    return "std::stoi(" + operand + ")";
                // a float narrows, which is the explicit cast of §11.1 (§11.3)
                if (from == TypeKind::Float)
                    return "static_cast<int>(" + operand + ")";
                // an integer renders as itself, which is the identity of the conversion (§11.3)
                return "(" + operand + ")";
            }
            // a float target parses or widens, which the operand type decides (§11.3)
            if (conversion.target_type == "float") {
                // a text parses, which reads the digits off the string (§11.3)
                if (from == TypeKind::String)
                    return "std::stof(" + operand + ")";
                // an integer widens, which is the explicit cast of §11.1 (§11.3)
                if (from == TypeKind::Int)
                    return "static_cast<float>(" + operand + ")";
                // a float renders as itself, which is the identity of the conversion (§11.3)
                return "(" + operand + ")";
            }
            // a bool target compares against empty, which every scalar interprets (§11.3)
            if (from == TypeKind::String)
                return "!" + operand + ".empty()";
            // a colour is present unless it is the default black, which is the comparison (§11.3)
            if (from == TypeKind::Color)
                return "(" + operand + " != Color{})";
            // a length or a float is present unless it is zero, which the comparison spells (§11.3)
            if (from == TypeKind::Length || from == TypeKind::Float)
                return "(" + operand + " != 0.0f)";
            // an integer is present unless it is zero, which the comparison spells (§11.3)
            if (from == TypeKind::Int)
                return "(" + operand + " != 0)";
            // a bool renders as itself, which is the identity of the conversion (§11.3)
            return "(" + operand + ")";
        }

        std::string ComponentEmitter::emit_binary(const BinaryExpression& binary) {
            // both operands render first, which the operator then joins (§11.3)
            const std::string left = emit_expression(*binary.left);
            // the right operand renders after the left, which is the written order (§11.3)
            const std::string right = emit_expression(*binary.right);
            // the operator spells as written, which every form keeps its own symbol (§11.3)
            switch (binary.op) {
            case BinaryOperator::Add:
                return "(" + left + " + " + right + ")";
            case BinaryOperator::Subtract:
                return "(" + left + " - " + right + ")";
            case BinaryOperator::Multiply:
                return "(" + left + " * " + right + ")";
            case BinaryOperator::Divide:
                return "(" + left + " / " + right + ")";
            case BinaryOperator::Modulo:
                return "(" + left + " % " + right + ")";
            case BinaryOperator::Equal:
                return "(" + left + " == " + right + ")";
            case BinaryOperator::NotEqual:
                return "(" + left + " != " + right + ")";
            case BinaryOperator::Less:
                return "(" + left + " < " + right + ")";
            case BinaryOperator::LessEqual:
                return "(" + left + " <= " + right + ")";
            case BinaryOperator::Greater:
                return "(" + left + " > " + right + ")";
            case BinaryOperator::GreaterEqual:
                return "(" + left + " >= " + right + ")";
            case BinaryOperator::And:
                return "(" + left + " && " + right + ")";
            case BinaryOperator::Or:
                return "(" + left + " || " + right + ")";
            }
            // an operator the checker rejected cannot render, which the empty literal stands in for (§11.3)
            return emit_string_literal({});
        }

        std::string ComponentEmitter::emit_unary(const UnaryExpression& unary) {
            // the operand renders first, which the operator then wraps (§11.3)
            const std::string operand = emit_expression(*unary.value);
            // a logical negation wraps the operand, which flips the truth (§11.3)
            if (unary.op == UnaryOperator::Not)
                return "(" + operand + " == false)";
            // a numeric negation wraps the operand, which flips the sign (§11.3)
            return "(-" + operand + ")";
        }

        std::string ComponentEmitter::dep_list(const std::vector<std::string>& dependencies) const {
            // the ids accumulate, which the array initialiser lists in order (§13.3)
            std::string out;
            // each dependency appends its member id, which is what the array holds (§13.3)
            for (const std::string& dependency : dependencies) {
                // a comma joins the earlier ids, which is how an array initialiser reads (§13.3)
                if (!out.empty())
                    out += ", ";
                // the dependency id is the property member id, which the engine keys on (§13.3)
                out += "m_" + property_name(dependency) + ".id()";
            }
            return out;
        }

        bool ComponentEmitter::emit() {
            // the component is validated first, because a blocked one has nothing to generate (§11.3)
            validate();
            // a blocking condition empties the output, which the caller reports as empty (§11.3)
            if (m_blocked)
                return false;
            // the names are fixed up front, which every emitted line reads (§14.1)
            DeclarationNames declared = declaration_names(m_component.properties, m_component.signals);
            m_property_names = std::move(declared.properties);
            m_signal_names = std::move(declared.signals);
            // each command takes the first spelling the properties and signals left free (§18, AD-15)
            for (const CheckedCommand& command : m_component.commands)
                m_command_names[command.name] = unique_name(command.name, declared.used);
            // the signal flag drives the functional headers, which a signal component needs (§8.3)
            m_has_signals = !m_component.signals.empty();
            // the tree is walked into preorder, which is how the builder emits it (§8.1)
            m_nodes.clear();
            // the repeats are cleared with the tree, because both are rebuilt per component (§18.1, AD-13)
            m_repeats.clear();
            // the conditionals are cleared with them, because both are rebuilt per component (§11.1)
            m_conditionals.clear();
            // the body counter restarts, because body names need only be unique within one component (§18.1, AD-13)
            m_body_count = 0;
            // the menu rows from a previous component are discarded, because each declaration is per component (§8.3)
            m_menu_slots.clear();
            // the row index is cleared with the rows, because it points into the same list (§8.3)
            m_menu_slot_of.clear();
            // the walk starts at the root, which has no parent (§8.1)
            if (m_component.root != nullptr)
                collect(*m_component.root, NO_PARENT);
            // the menu rows are collected after the tree, because their indices follow the open and row nodes (§8.3)
            collect_context_menu_slots();
            // the engine and the colour flags are gathered from the tree, which the headers need (§14.1)
            for (const NodeSlot& slot : m_nodes) {
                // the widget info decides when each engine is needed, which the builder then resolves (§14.1)
                const WidgetInfo& info = info_of(std::string_view(slot.node->element_type));
                // the engine flag rises with each widget, because the builder resolves it once (§14.1)
                m_uses_engine = m_uses_engine || info.needs_engine;
                // a widget outside a conditional body needs the builder's engine, because a body resolves its own (§11.1)
                if (slot.conditional == NO_CONDITIONAL)
                    m_build_needs_engine = m_build_needs_engine || info.needs_engine;
                // the text engine flag rises with each label, because the body stores it (§14.1)
                m_uses_text_engine = m_uses_text_engine || info.needs_text_engine;
                // the canvas flag rises with each canvas, which adds the geometry header (§14.1)
                m_uses_canvas = m_uses_canvas || slot.node->element_type == "Canvas";
                // an alignment assignment reaches the generated unit, so the enumerator needs its header (§14.1, §8.2)
                for (const CheckedAssignment& assignment : slot.node->assignments) {
                    // only an alignment property raises the flag, because nothing else names an enumerator (§8.2)
                    if (assignment.type.is(TypeKind::Align))
                        m_uses_align = true;
                }
            }
            // a repeat body builds widgets inside the row functions, so its needs join the include set (§18.1, AD-13)
            for (const RepeatSlot& repeat : m_repeats) {
                // each body node is scanned alone, because the row functions are a separate path (§11.3)
                for (const NodeSlot& slot : repeat.body) {
                    // the widget info decides when each engine is needed, exactly as an ordinary node does (§11.3)
                    const WidgetInfo& info = info_of(std::string_view(slot.node->element_type));
                    // the engine flag rises with each widget, because the builder resolves it once (§14.1)
                    m_uses_engine = m_uses_engine || info.needs_engine;
                    // the text engine flag rises with each label, because the row functions store it (§9.1)
                    m_uses_text_engine = m_uses_text_engine || info.needs_text_engine;
                    // the canvas flag rises with each canvas, which adds the geometry header (§14.1)
                    m_uses_canvas = m_uses_canvas || slot.node->element_type == "Canvas";
                    // an alignment assignment inside a row reaches the generated unit too (§8.2)
                    for (const CheckedAssignment& assignment : slot.node->assignments)
                        // only an alignment property raises the flag, because nothing else names an enumerator (§8.2)
                        if (assignment.type.is(TypeKind::Align))
                            m_uses_align = true;
                }
            }
            // the colour flag rises with any colour surface, which the paint header then joins (§14.1)
            for (const CheckedProperty& property : m_component.properties)
                m_uses_color = m_uses_color || property.type.is(TypeKind::Color);
            // a command slot or an action binding names the command type, which the header then forwards (§18.1, AD-15)
            for (const CheckedProperty& property : m_component.properties)
                m_uses_command = m_uses_command || property.type.is(TypeKind::Command);
            // a declared command is built and handed out by the facade, so its definition is needed (§18.1, AD-15)
            if (!m_component.commands.empty())
                m_uses_command = true;
            // an action assignment binds a command to a widget, so it carries the same need (§18.1, AD-15)
            for (const NodeSlot& slot : m_nodes)
                for (const CheckedAssignment& assignment : slot.node->assignments)
                    m_uses_command = m_uses_command || assignment.type.is(TypeKind::Command);
            // the signal parameters carry the same need, which the facade signatures then spell (§14.1)
            for (const CheckedSignal& signal : m_component.signals) {
                // each parameter is checked, because any one of them forces the header (§14.1)
                for (const ValueType& parameter : signal.parameter_types) {
                    m_uses_color = m_uses_color || parameter.is(TypeKind::Color);
                    // a command parameter names the command type, which the header then forwards (§18.1, AD-15)
                    m_uses_command = m_uses_command || parameter.is(TypeKind::Command);
                }
            }
            // the defaults may hold colour text as well, which the include set must not miss (§11.3)
            for (const CheckedProperty& property : m_component.properties) {
                // a default is scanned only when one exists, which an empty default skips (§11.3)
                if (property.has_default)
                    scan_color(*property.default_value);
            }
            // a module-scoped value may hold colour text too, which the include set must not miss (§11.1)
            if (m_globals != nullptr)
                for (const CheckedGlobal& global : *m_globals) {
                    // a colour-typed value pulls the paint header, which its constructor call requires (§11.1)
                    m_uses_color = m_uses_color || global.type.is(TypeKind::Color);
                    // the initial value is walked, because a colour literal may sit anywhere inside it (§11.1)
                    scan_color(*global.value);
                }
            // the header is emitted first, which the implementation then includes (§14.1)
            emit_header();
            // the implementation follows, which defines everything the header declared (§14.1)
            emit_source();
            // the two files are ready, which the caller places under the output directory (§14.2)
            return true;
        }
    } // namespace

    std::string component_header_name(std::string_view component_name) {
        // the generated stem is the snake case class name, which is the file a component facade lives in (§14.1)
        return snake_case(component_name) + ".h";
    }

    CodeGenerator::CodeGenerator(DiagnosticList& diagnostics) :
        m_diagnostics(diagnostics) {}

    void CodeGenerator::set_catalog(const ElementCatalog* catalog) {
        // the catalog is stored as given, because a caller that registered none simply has no records (§11.2, AD-17)
        m_catalog = catalog;
    }

    void CodeGenerator::set_source_path(std::filesystem::path path) {
        // the source path is stored as written, because its parent resolves every relative asset (§6.4)
        m_source_path = std::move(path);
    }

    void CodeGenerator::set_tu_chunk_size(std::size_t size) {
        // a size of zero would leave no components in a chunk, so it is clamped back to the default (AD-03b)
        m_tu_chunk_size = size == 0 ? 1 : size;
    }

    std::vector<GeneratedFile> CodeGenerator::generate(const CheckedFile& file) {
        // the previous dependency list is dropped first, because a failed run must not leave stale paths (§14.2)
        m_asset_paths.clear();
        // a file the checker blocked produces nothing, because the generator cannot trust it (§11.3)
        if (m_diagnostics.has_errors())
            return {};
        // the shared table resolves every asset against the source file, which all components of it use (§6.4)
        AssetTable assets(m_source_path, m_diagnostics);
        // the files accumulate in declaration order, which matches the source (§11.3)
        std::vector<GeneratedFile> files;
        // the implementation units accumulate when chunking, which the merge below groups (AD-03b)
        std::vector<std::string> chunk_contents;
        // a file with an export emits only that component, because the build declares one pair per file (§11.1, §14.2)
        const bool exported_only = !file.exported_component.empty();
        for (const CheckedComponent& component : file.components) {
            // a same-file base is flattened into the export, so it carries no unit of its own (§11.1)
            if (exported_only && component.name != file.exported_component)
                continue;
            // the emitter is built per component, because the output files are per component (§14.1)
            ComponentEmitter emitter(component, m_diagnostics, m_catalog, file.imported_modules, &file.functions, &file.globals, &file.components, &file.imported_components, assets);
            // a component that was blocked empties the whole output, which the driver then treats as failed (§11.3)
            if (!emitter.emit())
                return {};
            // the header joins the files, which is what a translation unit includes (§14.2)
            files.push_back(emitter.take_header());
            // a single unit mode keeps one implementation per component, which is the default (AD-03b)
            if (m_tu_chunk_size <= 1)
                files.push_back(emitter.take_source());
            // a chunked mode collects the implementation, which the merge below groups (AD-03b)
            else
                chunk_contents.push_back(emitter.take_source().content);
        }
        if (m_tu_chunk_size > 1) {
            // the group counter names the chunk unit, which is what the build log shows (AD-03b)
            std::size_t chunk_index = 0;
            for (std::size_t begin = 0; begin < chunk_contents.size(); begin += m_tu_chunk_size) {
                // the chunk text opens with its provenance, which names the rule that produced it (AD-03b)
                std::string content = "// generated group of components, do not edit (§14.2, AD-03b)\n\n";
                // the group ends before the last whole chunk, which a remainder still forms its own unit (AD-03b)
                const std::size_t end = begin + m_tu_chunk_size < chunk_contents.size() ? begin + m_tu_chunk_size : chunk_contents.size();
                for (std::size_t index = begin; index < end; index++) {
                    // a blank separates the merged sources, which keeps each unit readable (AD-03b)
                    if (index != begin)
                        content += "\n";
                    content += chunk_contents[index];
                }
                // the chunk unit joins the files, which the driver writes under the output directory (AD-03b)
                files.push_back(GeneratedFile{.path = "facades_" + std::to_string(chunk_index) + ".cpp", .content = std::move(content)});
                chunk_index++;
            }
        }
        // a source path always emits the asset pair, because the build names both outputs (§14.2)
        if (assets.has_source()) {
            // the pair is appended after the component units, which keeps the file order stable (§14.2)
            std::vector<GeneratedFile> asset_files = assets.files();
            // each generated unit joins the output, header first (§14.2)
            for (GeneratedFile& asset_file : asset_files)
                files.push_back(std::move(asset_file));
        }
        // the dependency list is what the driver writes into its depfile, whether or not an asset exists (§14.2)
        m_asset_paths = assets.paths();
        // the generated files are handed out, which the driver writes under its output directory (§14.2)
        return files;
    }

    WriteResult write_if_changed(const std::filesystem::path& path, std::string_view content) {
        // a path that names no regular file is not compared, because reading a directory throws on libstdc++ (§14.2)
        std::error_code error;
        // a path the probe cannot inspect counts as no regular file, which the write below then judges (§14.2)
        if (std::filesystem::is_regular_file(path, error)) {
            // the previous bytes are read, which is the exact prior content (§14.2)
            std::ifstream existing(path, std::ios::binary);
            // the bytes are held as one string, which is what the comparison below reads (§14.2)
            const std::string previous((std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
            // a file that already matches is not rewritten, which is what keeps the build quiet (§14.2)
            if (previous == content)
                return WriteResult::Unchanged;
        }
        // a changed file is truncated and rewritten, which makes the output canonical (§14.2)
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        // the content is written whole, which is what the next run compares against (§14.2)
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        // the stream is closed before the state is judged, because the flush is the write (§14.2)
        out.close();
        // a failed flush is a lost write, which the caller must report rather than read as unchanged (§14.2)
        return out.good() ? WriteResult::Written : WriteResult::Failed;
    }
} // namespace albor::compiler
