#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "albor/compiler/codegen/codegen.h"
#include "albor/compiler/diagnostic.h"

namespace albor::manifest
{
    // one raster size a build declares, which is the square extent its file must carry (§5.1)
    struct IconAssetSpec
    {
        // the square extent the icon advertises, in pixels (§5.1)
        std::uint32_t size = 0;

        // the png file the build embeds (§6.4)
        std::filesystem::path path;
    };

    // one icon read into the build, which the generated unit registers (§5.1)
    struct IconAsset
    {
        // the square extent the icon advertises (§5.1)
        std::uint32_t size = 0;

        // the encoded png bytes the generated unit carries (§6.4)
        std::vector<std::uint8_t> bytes;
    };

    // the identity and the icon sizes a target carries (§5.1)
    struct IconAssetSet
    {
        // the reverse-DNS identity the composition root applies (§5.3)
        std::string application_id;

        // the icons the generated unit registers, in declaration order (§5.1)
        std::vector<IconAsset> icons;
    };

    // the extent a png header declares, which the build checks against the size it was given (§6.4)
    struct IconExtent
    {
        // the width the image header carries (§6.4)
        std::uint32_t width = 0;

        // the height the image header carries (§6.4)
        std::uint32_t height = 0;
    };

    // report whether the bytes begin like a png, which is what the registry decodes (§6.4)
    [[nodiscard]] bool is_png(std::span<const std::uint8_t> bytes);

    // read the extent from a png header, or nothing when the header is not one (§6.4)
    [[nodiscard]] std::optional<IconExtent> png_extent(std::span<const std::uint8_t> bytes);

    // read the declared icons and refuse what a generated unit cannot carry (§5.1)
    [[nodiscard]] IconAssetSet load_icon_assets(std::string application_id, const std::vector<IconAssetSpec>& specs, compiler::DiagnosticList& diagnostics);

    // report every problem a loaded set carries, before the generator emits anything (§5.1)
    void validate_icon_assets(const IconAssetSet& set, compiler::DiagnosticList& diagnostics);

    // emit the generated unit and its header, which the build writes if changed (§14.2)
    [[nodiscard]] std::vector<compiler::GeneratedFile> emit_icon_assets(const IconAssetSet& set);

    // run the embedding driver over its command line, which returns zero only when every file landed (§14.2)
    [[nodiscard]] int run_icon_embed(std::span<const std::string_view> arguments);
} // namespace albor::manifest
