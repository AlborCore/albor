#include "albor/manifest/icon_embed.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "albor/core/file_bytes.h"

namespace albor::manifest
{
    namespace
    {
        // the eight bytes every png begins with, which the decoder reads (§6.4)
        constexpr std::uint8_t PNG_SIGNATURE[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};

        // report a problem at the file level, because a build input has no source span (§11.3)
        void report(compiler::DiagnosticList& diagnostics, compiler::Diagnostic::Severity severity, std::string code, std::string message) {
            // the diagnostic points at nothing in a ui file, because the input is a build asset (§11.3)
            diagnostics.add(severity, compiler::SourceSpan{}, std::move(code), std::move(message));
        }

        // escape a string for a C++ literal, which the application id may need (§5.3)
        std::string escape_string(std::string_view text) {
            // the escaped text accumulates, because one byte may become two (§5.3)
            std::string escaped;
            // every byte is copied or escaped, because the generated literal must reproduce the id (§5.3)
            for (char byte : text) {
                // a quote or a backslash needs a backslash, because either would end or alter the literal (§5.3)
                if (byte == '"' || byte == '\\') {
                    // the escape opens the pair, which the byte below closes (§5.3)
                    escaped.push_back('\\');
                    // the byte follows the escape, which is the whole of the written form (§5.3)
                    escaped.push_back(byte);
                    continue;
                }
                // every other byte is copied, because the validation refuses control bytes before this point (§5.3)
                escaped.push_back(byte);
            }
            // the escaped text is what the generated literal carries (§5.3)
            return escaped;
        }

        // report whether a name carries a control byte, which the generated source cannot carry safely (§5.3)
        bool has_control_byte(std::string_view text) {
            // every byte is checked, because a single control byte is enough to break the generated literal (§5.3)
            for (char character : text) {
                // the character is read unsigned, because a control byte is below the printable range (§5.3)
                const auto byte = static_cast<unsigned char>(character);
                // a control byte or the delete byte is refused, because an application id has no use for one (§5.3)
                if (byte < 0x20 || byte == 0x7F)
                    return true;
            }
            // the name is printable, which the generated source can carry (§5.3)
            return false;
        }

        // read the big endian word the png header carries, because the format defines it in network order (§6.4)
        std::uint32_t read_word(std::span<const std::uint8_t> bytes, std::size_t offset) {
            // a header shorter than the field has no word, so it reads as zero (§6.4)
            if (bytes.size() < offset + 4)
                return 0;
            // the four bytes assemble into the word the format declares (§6.4)
            return (static_cast<std::uint32_t>(bytes[offset]) << 24) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) | (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) | static_cast<std::uint32_t>(bytes[offset + 3]);
        }
    } // namespace

    bool is_png(std::span<const std::uint8_t> bytes) {
        // a stream shorter than the signature is not a png (§6.4)
        if (bytes.size() < sizeof PNG_SIGNATURE)
            return false;
        // every signature byte must match, because the decoder reads that container only (§6.4)
        return std::equal(std::begin(PNG_SIGNATURE), std::end(PNG_SIGNATURE), bytes.begin());
    }

    std::optional<IconExtent> png_extent(std::span<const std::uint8_t> bytes) {
        // a png header is the signature, a length, the IHDR type and the extent (§6.4)
        if (!is_png(bytes) || bytes.size() < 24)
            return std::nullopt;
        // the first chunk must be IHDR, which every png carries before its pixels (§6.4)
        if (bytes[12] != 'I' || bytes[13] != 'H' || bytes[14] != 'D' || bytes[15] != 'R')
            return std::nullopt;
        // the extent is the two big endian words after the chunk type (§6.4)
        return IconExtent{.width = read_word(bytes, 16), .height = read_word(bytes, 20)};
    }

    IconAssetSet load_icon_assets(std::string application_id, const std::vector<IconAssetSpec>& specs, compiler::DiagnosticList& diagnostics) {
        // the set carries the identity the composition root applies (§5.3)
        IconAssetSet set;
        // the identity is stored before the icons, because a missing one is a set-level problem (§5.3)
        set.application_id = std::move(application_id);
        // every declared icon is read, because the generated unit carries all of them (§5.1)
        for (const IconAssetSpec& spec : specs) {
            // the bytes are read whole, because the registry decodes the png container (§6.4)
            std::optional<std::vector<std::uint8_t>> bytes = core::read_regular_file(spec.path);
            // a file that cannot be read is reported and skipped, because a partial asset is worse than none (§5.1)
            if (!bytes) {
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0906", "the icon file '" + spec.path.string() + "' cannot be read");
                continue;
            }
            // the icon joins the set even when its bytes are empty, because validation names the problem once (§5.1)
            set.icons.push_back(IconAsset{.size = spec.size, .bytes = std::move(*bytes)});
        }
        // the loaded set is validated before the caller emits anything (§5.1)
        validate_icon_assets(set, diagnostics);
        // the set is handed back even with problems, so a caller prints every one (§5.1)
        return set;
    }

    void validate_icon_assets(const IconAssetSet& set, compiler::DiagnosticList& diagnostics) {
        // an empty identity cannot name a desktop entry or a taskbar group, so it is refused (§5.3)
        if (set.application_id.empty())
            report(diagnostics, compiler::Diagnostic::Severity::Error, "E0901", "the icon set declares no application id");
        // an identity with a control byte cannot be written into C++ safely, so it is refused (§5.3)
        else if (has_control_byte(set.application_id))
            report(diagnostics, compiler::Diagnostic::Severity::Error, "E0902", "the application id '" + set.application_id + "' carries a control byte");
        // a set with no icon cannot register anything, which a target that asked for icons must not accept (§5.1)
        if (set.icons.empty()) {
            // the empty set is reported, because a generated unit with no icon is a build mistake (§5.1)
            report(diagnostics, compiler::Diagnostic::Severity::Error, "E0903", "no icon is declared for the target");
            return;
        }
        // the declared extents are tracked, because two icons of one size cannot both register (§5.1)
        std::set<std::uint32_t> declared;
        // every icon is checked against the form a generated unit can carry (§5.1)
        for (const IconAsset& icon : set.icons) {
            // a zero extent cannot be selected by a platform, so it is refused before the bytes are read (§5.1)
            if (icon.size == 0) {
                // the missing extent is reported against the icon that declared it (§5.1)
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0904", "an icon declares a zero size");
                continue;
            }
            // a size already declared is reported, because only one icon of a size can answer (§5.1)
            if (!declared.insert(icon.size).second) {
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0905", "the icon size " + std::to_string(icon.size) + " is declared twice");
                continue;
            }
            // an icon with no bytes cannot decode, so it is refused before generation (§6.4)
            if (icon.bytes.empty()) {
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0907", "the icon at size " + std::to_string(icon.size) + " carries no bytes");
                continue;
            }
            // an icon that is not a png cannot be decoded by the registry (§6.4)
            if (!is_png(icon.bytes)) {
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0908", "the icon at size " + std::to_string(icon.size) + " is not a png");
                continue;
            }
            // the declared size must match a square image, because a window icon is one extent (§5.1)
            const std::optional<IconExtent> extent = png_extent(icon.bytes);
            if (!extent) {
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0908", "the icon at size " + std::to_string(icon.size) + " carries no readable png header");
                continue;
            }
            if (extent->width != icon.size || extent->height != icon.size)
                report(diagnostics, compiler::Diagnostic::Severity::Error, "E0909", "the icon at size " + std::to_string(icon.size) + " is " + std::to_string(extent->width) + " by " + std::to_string(extent->height));
        }
    }

    std::vector<compiler::GeneratedFile> emit_icon_assets(const IconAssetSet& set) {
        // an empty or nameless set cannot register an icon, so nothing is emitted (§5.1)
        if (set.icons.empty() || set.application_id.empty())
            return {};
        // an icon with no bytes would emit an empty array, which is invalid C++, so nothing is emitted (§5.1)
        if (std::any_of(set.icons.begin(), set.icons.end(), [](const IconAsset& icon) { return icon.bytes.empty(); }))
            return {};
        // the header declares the identity and the accessor, which the composition root names (§5.3)
        std::ostringstream header;
        // the generated header is marked so a reader does not edit it (§14, AD-03a)
        header << "// generated by albor-icon-embed, do not edit (§14, AD-03a)\n";
        // the generated header is guarded by pragma once, which the tree uses (§14.1)
        header << "#pragma once\n\n";
        // the accessor hands out the image set through the owner pointer (§5.1)
        header << "#include <memory>\n";
        // the identity is what the composition root names (§5.3)
        header << "#include <string_view>\n\n";
        // the set type is what the accessor returns (§5.1)
        header << "#include \"albor/render/icon_set.h\"\n\n";
        // the generated namespace is separate from the framework, because its symbols are per target (§14.1)
        header << "namespace albor::generated\n{\n";
        // the identity is what the composition root applies to the application (§5.3)
        header << "    // the application identity the build declared, which the composition root applies (§5.3)\n";
        // the constant is inline, so every includer shares one definition (§14.1)
        header << "    inline constexpr std::string_view APPLICATION_ID = \"" << escape_string(set.application_id) << "\";\n\n";
        // the accessor is public, because the composition root calls it (§5.1)
        header << "    // hand out the icon set the build embedded, which is decoded once (§5.1, §6.4)\n";
        // the function takes nothing and answers the shared set (§5.1)
        header << "    [[nodiscard]] std::shared_ptr<const IconSet> application_icon();\n";
        // the namespace closes, which ends the generated header (§14.1)
        header << "} // namespace albor::generated\n";
        // the source includes the standard headers first, which the style guide orders that way (§14.1)
        std::ostringstream source;
        // the source is marked generated, so a reader does not edit it (§14, AD-03a)
        source << "// generated by albor-icon-embed, do not edit (§14, AD-03a)\n\n";
        // the byte arrays need the fixed width type (§6.4)
        source << "#include <cstdint>\n";
        // the accessor returns the shared owner (§5.1)
        source << "#include <memory>\n";
        // the vector is moved into the set (§5.1)
        source << "#include <utility>\n";
        // the vector is what the registry stores the bytes in (§6.4)
        source << "#include <vector>\n\n";
        // the accessor is declared in the generated header (§5.1)
        source << "#include \"albor_embedded_icons.h\"\n";
        // the set type is what the accessor returns (§5.1)
        source << "#include \"albor/render/icon_set.h\"\n";
        // the registry is what the accessor writes into (§6.4)
        source << "#include \"albor/resources/embedded_image.h\"\n\n";
        // the generated namespace matches the header, because the symbols are one library (§14.1)
        source << "namespace albor::generated\n{\n";
        // the arrays are private, because only the accessor names them (§14.1)
        source << "    namespace\n    {\n";
        // every icon gets one array, in the order the build declared it (§5.1)
        for (std::size_t index = 0; index < set.icons.size(); index++) {
            // the icon is named by its index, because only the accessor reads the array (§14.1)
            source << "        // the encoded bytes of icon " << index << ", which the registry decodes once (§5.1, §6.4)\n";
            // the array is written with the unique index, which keeps two arrays apart (§14.1)
            source << "        constexpr std::uint8_t ICON_BYTES_" << index << "[] = {";
            // sixteen bytes fill a line, which keeps the generated file readable (§14.1)
            for (std::size_t byte = 0; byte < set.icons[index].bytes.size(); byte++) {
                // a new line starts every sixteen bytes, because one line of bytes is unreadable (§14.1)
                if (byte % 16 == 0)
                    source << "\n            ";
                // a space separates adjacent bytes on a line, which keeps the initializer readable (§14.1)
                else
                    source << " ";
                // the byte is written in canonical two digit hexadecimal form (§14.1)
                char encoded[8];
                std::snprintf(encoded, sizeof(encoded), "0x%02x", static_cast<unsigned int>(set.icons[index].bytes[byte]));
                // the encoded byte joins the line, which the formatter already indented (§14.1)
                source << encoded;
                // a comma separates the byte from the next, which the initializer requires (§14.1)
                if (byte + 1 < set.icons[index].bytes.size())
                    source << ",";
            }
            // the array closes after a final newline, which the next declaration follows (§14.1)
            source << "\n        };\n";
        }
        // the private namespace closes before the public accessor (§14.1)
        source << "    } // namespace\n\n";
        // the accessor builds the set once, because every window shares the same handles (§5.1)
        source << "    std::shared_ptr<const IconSet> application_icon() {\n";
        // the guard is a function local static, which the language initializes once (§5.1)
        source << "        // the set is decoded once, because every window shares the same handles (§5.1)\n";
        // the lambda builds the set on first use (§5.1)
        source << "        static const std::shared_ptr<const IconSet> icons = [] {\n";
        // the sizes are collected before the set is built (§5.1)
        source << "            std::vector<std::shared_ptr<const ImageResource>> sizes;\n";
        // every icon is registered in the order the build declared it (§5.1)
        for (std::size_t index = 0; index < set.icons.size(); index++) {
            // the comment names the size, which a reader can locate (§5.1)
            source << "            // register icon " << index << " at size " << set.icons[index].size << ", which the platform selects by (§5.1)\n";
            // the registry decodes the encoded bytes, which the generated array carries (§6.4)
            source << "            sizes.push_back(resources::ImageRegistry::register_image(resources::EmbeddedImage{.bytes = std::vector<std::uint8_t>(ICON_BYTES_" << index << ", ICON_BYTES_" << index << " + sizeof ICON_BYTES_" << index << ")}));\n";
        }
        // the set takes the handles, which it owns for the process (§5.1)
        source << "            return std::make_shared<const IconSet>(std::move(sizes));\n";
        // the lambda closes, which is what the static guard initializes from (§5.1)
        source << "        }();\n";
        // the retained set is handed out, which every window inherits (§5.1)
        source << "        return icons;\n";
        // the accessor closes, which ends the public function (§14.1)
        source << "    }\n";
        // the namespace closes after the definition (§14.1)
        source << "} // namespace albor::generated\n";
        // the pair is returned in build order, header first (§14.2)
        return {compiler::GeneratedFile{.path = "albor_embedded_icons.h", .content = header.str()}, compiler::GeneratedFile{.path = "albor_embedded_icons.cpp", .content = source.str()}};
    }

    int run_icon_embed(std::span<const std::string_view> arguments) {
        // the generated files land in the target directory, which the build names (§14.2)
        std::filesystem::path output;
        // the identity is what a desktop entry and the taskbar group name (§5.3)
        std::string application_id;
        // every declared icon joins the set in the order the build wrote it (§5.1)
        std::vector<IconAssetSpec> specs;
        // the flags are consumed in order, because each names its following values (§5.1)
        for (std::size_t index = 0; index < arguments.size(); index++) {
            // the output flag takes the directory the generated files land in (§14.2)
            if (arguments[index] == "--output") {
                // a flag without its value is a misuse, which the build that wired it up got wrong (§14.2)
                if (index + 1 >= arguments.size()) {
                    // the missing value is named, because the build log should say what to fix (§14.2)
                    std::fprintf(stderr, "albor-icon-embed: --output needs a directory\n");
                    return 2;
                }
                // the directory is captured after the flag, which is the one the build named (§14.2)
                output = std::filesystem::path(std::string(arguments[++index]));
                continue;
            }
            // the identity flag names the id the composition root applies (§5.3)
            if (arguments[index] == "--application-id") {
                // a flag without its value is a misuse, which the build that wired it up got wrong (§14.2)
                if (index + 1 >= arguments.size()) {
                    // the missing value is named, because the build log should say what to fix (§14.2)
                    std::fprintf(stderr, "albor-icon-embed: --application-id needs an id\n");
                    return 2;
                }
                // the id is captured after the flag, which the composition root will name (§5.3)
                application_id = std::string(arguments[++index]);
                continue;
            }
            // the icon flag takes a size and a file, which is one declared icon (§5.1)
            if (arguments[index] == "--icon") {
                // an icon needs two values, and a shorter tail is a misuse (§5.1)
                if (index + 2 >= arguments.size()) {
                    // the missing values are named, because the build log should say what to fix (§5.1)
                    std::fprintf(stderr, "albor-icon-embed: --icon needs a size and a file\n");
                    return 2;
                }
                // the size is read first, because the file follows it (§5.1)
                const std::string size_text(arguments[++index]);
                std::uint32_t size = 0;
                // the extent is parsed without a locale, because the build writes ascii digits (§5.1)
                const std::from_chars_result parsed = std::from_chars(size_text.data(), size_text.data() + size_text.size(), size);
                // an unknown extent stops the run before anything is generated (§5.1)
                if (parsed.ec != std::errc{} || parsed.ptr != size_text.data() + size_text.size()) {
                    // the bad spelling is named, because the build log should say what to fix (§5.1)
                    std::fprintf(stderr, "albor-icon-embed: '%s' is not an icon size\n", size_text.c_str());
                    return 2;
                }
                // the file is the last value, which the icon is read from (§5.1)
                std::string file(arguments[++index]);
                // the icon joins the set, which the loader reads and validates (§5.1)
                specs.push_back(IconAssetSpec{.size = size, .path = std::move(file)});
                continue;
            }
            // an unknown flag is a misuse, which the build that wired it up got wrong (§5.1)
            std::fprintf(stderr, "albor-icon-embed: unknown flag '%.*s'\n", static_cast<int>(arguments[index].size()), arguments[index].data());
            return 2;
        }
        // an output, an identity and at least one icon are what the generator needs (§5.1)
        if (output.empty() || application_id.empty() || specs.empty()) {
            // the usage is printed, because the build omitted one of the required pieces (§5.1)
            std::fprintf(stderr, "albor-icon-embed: usage: albor-icon-embed --output <dir> --application-id <id> --icon <size> <file> [--icon ...]\n");
            return 2;
        }
        // the problems are collected in one list through the load and validation (§5.1)
        compiler::DiagnosticList diagnostics;
        // the icons are read and validated before anything is written (§5.1)
        const IconAssetSet set = load_icon_assets(application_id, specs, diagnostics);
        // a blocking problem stops the run, because a broken unit must not land in the build (§5.1)
        if (diagnostics.has_errors()) {
            // every problem is printed with its code, which is what a build log needs (§5.1)
            for (const compiler::Diagnostic& diagnostic : diagnostics.diagnostics())
                std::fprintf(stderr, "albor-icon-embed: %s: %s\n", diagnostic.code.c_str(), diagnostic.message.c_str());
            return 1;
        }
        // the generated files are emitted from the validated set, which always carries at least one icon (§14.2)
        const std::vector<compiler::GeneratedFile> files = emit_icon_assets(set);
        // the output directory must exist before a file lands in it (§14.2)
        std::error_code error;
        std::filesystem::create_directories(output, error);
        // a directory that cannot be created stops the run, because no file can land there (§14.2)
        if (error) {
            // the directory is named, which is what the build log needs to fix it (§14.2)
            std::fprintf(stderr, "albor-icon-embed: cannot create '%s'\n", output.string().c_str());
            return 1;
        }
        // each file is written only when its content changed, which keeps incremental builds quiet (§14.2)
        for (const compiler::GeneratedFile& file : files) {
            // the write happens under the output directory, which the build named (§14.2)
            const compiler::WriteResult result = compiler::write_if_changed(output / file.path, file.content);
            // a failed write stops the run, because a stale unit must not read as a success (§14.2)
            if (result == compiler::WriteResult::Failed) {
                // the file is named, which is what the build log needs to fix it (§14.2)
                std::fprintf(stderr, "albor-icon-embed: cannot write '%s'\n", (output / file.path).string().c_str());
                return 1;
            }
            // the outcome is reported per file, which is what the build log shows (§14.2)
            std::fprintf(stdout, "albor-icon-embed: %s %s\n", file.path.c_str(), result == compiler::WriteResult::Written ? "written" : "unchanged");
        }
        // every file landed, which is what the driver reports as success (§14.2)
        return 0;
    }
} // namespace albor::manifest
