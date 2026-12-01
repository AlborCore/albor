#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "albor/compiler/diagnostic.h"
#include "albor/manifest/icon_embed.h"

using namespace albor;
using namespace albor::manifest;

TEST(IconEmbedChecks, RecognizesThePngSignatureAndReadsTheExtent) {
    // arrange the carried png, a short stream and a foreign stream (§6.4)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    const std::vector<std::uint8_t> png(PNG_2X2, PNG_2X2 + sizeof PNG_2X2);
    const std::vector<std::uint8_t> short_stream = {0x89, 0x50};
    const std::vector<std::uint8_t> foreign = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
    // act
    const bool png_read = is_png(png);
    const bool short_read = is_png(short_stream);
    const bool foreign_read = is_png(foreign);
    const std::optional<IconExtent> extent = png_extent(png);
    const std::optional<IconExtent> short_extent = png_extent(short_stream);
    // assert
    EXPECT_TRUE(png_read);
    EXPECT_FALSE(short_read);
    EXPECT_FALSE(foreign_read);
    ASSERT_TRUE(extent.has_value());
    EXPECT_EQ(extent->width, 2u);
    EXPECT_EQ(extent->height, 2u);
    EXPECT_FALSE(short_extent.has_value());
}

TEST(IconEmbedChecks, AValidSetCarriesNoProblem) {
    // arrange a set with one png at its declared size (§5.1)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    EXPECT_EQ(diagnostics.count(), 0u);
}

TEST(IconEmbedChecks, AnEmptyIdentityOrSetIsRefused) {
    // arrange a set with no identity and no icon, which the generator cannot carry (§5.1, §5.3)
    IconAssetSet set;
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert both the identity and the empty set are reported (§5.1, §5.3)
    ASSERT_EQ(diagnostics.count(), 2u);
    EXPECT_EQ(diagnostics.diagnostics().at(0).code, "E0901");
    EXPECT_EQ(diagnostics.diagnostics().at(1).code, "E0903");
}

TEST(IconEmbedChecks, AZeroSizeAndADuplicateAreRefused) {
    // arrange a valid icon beside a zero size and a repeated size (§5.1)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    set.icons.push_back(IconAsset{.size = 0, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    ASSERT_EQ(diagnostics.count(), 2u);
    EXPECT_EQ(diagnostics.diagnostics().at(0).code, "E0904");
    EXPECT_EQ(diagnostics.diagnostics().at(1).code, "E0905");
}

TEST(IconEmbedChecks, ANonPngAndAMismatchedExtentAreRefused) {
    // arrange a valid icon beside a foreign stream and a png under the wrong size (§6.4)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    set.icons.push_back(IconAsset{.size = 3, .bytes = {0xDE, 0xAD, 0xBE, 0xEF}});
    set.icons.push_back(IconAsset{.size = 4, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    ASSERT_EQ(diagnostics.count(), 2u);
    EXPECT_EQ(diagnostics.diagnostics().at(0).code, "E0908");
    EXPECT_EQ(diagnostics.diagnostics().at(1).code, "E0909");
}

TEST(IconEmbedChecks, EmitsTheIdentityAndTheIconBytes) {
    // arrange a valid set, which the generator can carry (§5.1)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    // act
    const std::vector<compiler::GeneratedFile> files = emit_icon_assets(set);
    // assert
    ASSERT_EQ(files.size(), 2u);
    EXPECT_EQ(files[0].path, "albor_embedded_icons.h");
    EXPECT_NE(files[0].content.find("APPLICATION_ID"), std::string::npos);
    EXPECT_NE(files[0].content.find("org.albor.tests.icons"), std::string::npos);
    EXPECT_NE(files[0].content.find("application_icon"), std::string::npos);
    EXPECT_EQ(files[1].path, "albor_embedded_icons.cpp");
    EXPECT_NE(files[1].content.find("ICON_BYTES_0"), std::string::npos);
    EXPECT_NE(files[1].content.find("IconSet"), std::string::npos);
    EXPECT_NE(files[1].content.find("ImageRegistry::register_image"), std::string::npos);
}

TEST(IconEmbedChecks, TheCliWritesTheGeneratedPair) {
    // arrange a png file and the flags the build passes (§14.2)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "albor-icon-embed-cli-success";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory);
    const std::filesystem::path source = directory / "app-2.png";
    {
        // the fixture is written whole, because the tool reads the encoded bytes (§6.4)
        std::ofstream file(source, std::ios::binary);
        file.write(reinterpret_cast<const char*>(PNG_2X2), sizeof PNG_2X2);
    }
    const std::string output_text = (directory / "generated").string();
    const std::string id_text = "org.albor.tests.icons";
    const std::string file_text = source.string();
    const std::vector<std::string_view> arguments = {"--output", output_text, "--application-id", id_text, "--icon", "2", file_text};
    // act
    const int result = run_icon_embed(arguments);
    // assert
    EXPECT_EQ(result, 0);
    EXPECT_TRUE(std::filesystem::exists(directory / "generated" / "albor_embedded_icons.h"));
    EXPECT_TRUE(std::filesystem::exists(directory / "generated" / "albor_embedded_icons.cpp"));
    std::filesystem::remove_all(directory, ignored);
}

TEST(IconEmbedChecks, TheCliRefusesAMissingIcon) {
    // arrange a directory that names no icon file (§5.1)
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "albor-icon-embed-cli-missing";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory);
    const std::string output_text = (directory / "generated").string();
    const std::string id_text = "org.albor.tests.icons";
    const std::string file_text = (directory / "missing.png").string();
    const std::vector<std::string_view> arguments = {"--output", output_text, "--application-id", id_text, "--icon", "16", file_text};
    // act
    const int result = run_icon_embed(arguments);
    // assert the missing file stops the run before a unit lands (§5.1)
    EXPECT_EQ(result, 1);
    EXPECT_FALSE(std::filesystem::exists(directory / "generated" / "albor_embedded_icons.cpp"));
    std::filesystem::remove_all(directory, ignored);
}

TEST(IconEmbedChecks, AnApplicationIdWithAControlByteIsRefused) {
    // arrange a valid icon under an identity that carries a newline (§5.3)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    IconAssetSet set;
    set.application_id = "org.albor.tests\nicons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(PNG_2X2, PNG_2X2 + sizeof PNG_2X2)});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    ASSERT_EQ(diagnostics.count(), 1u);
    EXPECT_EQ(diagnostics.diagnostics().front().code, "E0902");
}

TEST(IconEmbedChecks, AnEmptyIconIsRefused) {
    // arrange a declared size that carries no bytes (§5.1)
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = {}});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    ASSERT_EQ(diagnostics.count(), 1u);
    EXPECT_EQ(diagnostics.diagnostics().front().code, "E0907");
}

TEST(IconEmbedChecks, ASignatureWithoutAHeaderHasNoExtent) {
    // arrange the eight signature bytes alone, which no png header follows (§6.4)
    constexpr std::uint8_t SIGNATURE[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const std::vector<std::uint8_t> signature(SIGNATURE, SIGNATURE + sizeof SIGNATURE);
    // act
    const bool png = is_png(signature);
    const std::optional<IconExtent> extent = png_extent(signature);
    // assert
    EXPECT_TRUE(png);
    EXPECT_FALSE(extent.has_value());
}

TEST(IconEmbedChecks, AnIconWithASignatureButNoHeaderIsRefused) {
    // arrange a declared icon whose bytes stop after the signature (§6.4)
    constexpr std::uint8_t SIGNATURE[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    IconAssetSet set;
    set.application_id = "org.albor.tests.icons";
    set.icons.push_back(IconAsset{.size = 2, .bytes = std::vector<std::uint8_t>(SIGNATURE, SIGNATURE + sizeof SIGNATURE)});
    // act
    compiler::DiagnosticList diagnostics;
    validate_icon_assets(set, diagnostics);
    // assert
    ASSERT_EQ(diagnostics.count(), 1u);
    EXPECT_EQ(diagnostics.diagnostics().front().code, "E0908");
}

TEST(IconEmbedChecks, EmitRefusesASetWithoutAnIdentityOrBytes) {
    // arrange a set with no icons, one with no identity, and one with an empty icon (§5.1)
    IconAssetSet no_icons;
    no_icons.application_id = "org.albor.tests.icons";
    IconAssetSet no_identity;
    no_identity.icons.push_back(IconAsset{.size = 2, .bytes = {0x01}});
    IconAssetSet no_bytes;
    no_bytes.application_id = "org.albor.tests.icons";
    no_bytes.icons.push_back(IconAsset{.size = 2, .bytes = {}});
    // act
    const std::vector<compiler::GeneratedFile> empty_set = emit_icon_assets(no_icons);
    const std::vector<compiler::GeneratedFile> empty_identity = emit_icon_assets(no_identity);
    const std::vector<compiler::GeneratedFile> empty_bytes = emit_icon_assets(no_bytes);
    // assert
    EXPECT_TRUE(empty_set.empty());
    EXPECT_TRUE(empty_identity.empty());
    EXPECT_TRUE(empty_bytes.empty());
}

TEST(IconEmbedChecks, TheCliRefusesMissingValuesUnknownFlagsAndNoIcon) {
    // arrange the argument tails a broken build can pass (§5.1)
    const std::vector<std::string_view> nothing;
    const std::vector<std::string_view> output_only = {"--output"};
    const std::vector<std::string_view> identity_only = {"--application-id"};
    const std::vector<std::string_view> icon_without_file = {"--icon", "16"};
    const std::vector<std::string_view> unknown = {"--unknown"};
    const std::vector<std::string_view> no_icon = {"--output", "out", "--application-id", "org.albor.tests.icons"};
    // act, assert
    EXPECT_EQ(run_icon_embed(nothing), 2);
    EXPECT_EQ(run_icon_embed(output_only), 2);
    EXPECT_EQ(run_icon_embed(identity_only), 2);
    EXPECT_EQ(run_icon_embed(icon_without_file), 2);
    EXPECT_EQ(run_icon_embed(unknown), 2);
    EXPECT_EQ(run_icon_embed(no_icon), 2);
}

TEST(IconEmbedChecks, TheCliRefusesANonNumericIconSize) {
    // arrange a size a build script cannot have written as a number (§5.1)
    const std::vector<std::string_view> arguments = {"--output", "out", "--application-id", "org.albor.tests.icons", "--icon", "wide", "missing.png"};
    // act
    const int result = run_icon_embed(arguments);
    // assert the parse stops before the missing file is read (§5.1)
    EXPECT_EQ(result, 2);
}

TEST(IconEmbedChecks, TheCliRefusesAnOutputThatIsAFile) {
    // arrange a valid icon and an output path whose parent is already a file (§14.2)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "albor-icon-embed-cli-output-file";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory);
    const std::filesystem::path source = directory / "app-2.png";
    {
        std::ofstream file(source, std::ios::binary);
        file.write(reinterpret_cast<const char*>(PNG_2X2), sizeof PNG_2X2);
    }
    const std::filesystem::path blocked = directory / "blocked";
    {
        std::ofstream file(blocked);
        file << "not a directory";
    }
    const std::filesystem::path output = blocked / "generated";
    const std::string output_text = output.string();
    const std::string id_text = "org.albor.tests.icons";
    const std::string file_text = source.string();
    const std::vector<std::string_view> arguments = {"--output", output_text, "--application-id", id_text, "--icon", "2", file_text};
    // act
    const int result = run_icon_embed(arguments);
    // assert the directory failure stops the run (§14.2)
    EXPECT_EQ(result, 1);
    std::filesystem::remove_all(directory, ignored);
}

TEST(IconEmbedChecks, EmitsAnEscapedApplicationId) {
    // arrange an identity that carries a quote and a backslash (§5.3)
    IconAssetSet set;
    set.application_id = "org.albor.tests.\"icons\\";
    set.icons.push_back(IconAsset{.size = 2, .bytes = {0x01}});
    // act
    const std::vector<compiler::GeneratedFile> files = emit_icon_assets(set);
    // assert the generated literal carries both escapes (§5.3)
    ASSERT_EQ(files.size(), 2u);
    EXPECT_NE(files[0].content.find("org.albor.tests.\\\"icons\\\\"), std::string::npos);
}

TEST(IconEmbedChecks, APngHeaderThatIsNotIhdrHasNoExtent) {
    // arrange a signature followed by a chunk type that is not IHDR (§6.4)
    constexpr std::uint8_t NOT_IHDR[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 'I', 'D', 'A', 'T', 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02};
    const std::vector<std::uint8_t> bytes(NOT_IHDR, NOT_IHDR + sizeof NOT_IHDR);
    // act
    const bool png = is_png(bytes);
    const std::optional<IconExtent> extent = png_extent(bytes);
    // assert
    EXPECT_TRUE(png);
    EXPECT_FALSE(extent.has_value());
}

TEST(IconEmbedChecks, TheCliRefusesAWriteFailure) {
    // arrange a valid icon and a directory where the generated header belongs (§14.2)
    constexpr std::uint8_t PNG_2X2[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D, 0x24, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xDF, 0xE0, 0xD0, 0xC0, 0x00, 0x02, 0x5C, 0x22, 0x72, 0xFF, 0x81, 0x80, 0x11, 0x00, 0x33, 0x44, 0x06, 0x79, 0x51, 0x43, 0x97, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "albor-icon-embed-cli-write-failure";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory / "generated" / "albor_embedded_icons.h");
    const std::filesystem::path source = directory / "app-2.png";
    {
        std::ofstream file(source, std::ios::binary);
        file.write(reinterpret_cast<const char*>(PNG_2X2), sizeof PNG_2X2);
    }
    const std::string output_text = (directory / "generated").string();
    const std::string id_text = "org.albor.tests.icons";
    const std::string file_text = source.string();
    const std::vector<std::string_view> arguments = {"--output", output_text, "--application-id", id_text, "--icon", "2", file_text};
    // act
    const int result = run_icon_embed(arguments);
    // assert the failed write stops the run (§14.2)
    EXPECT_EQ(result, 1);
    std::filesystem::remove_all(directory, ignored);
}
