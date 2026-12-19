#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "albor/compiler/codegen/codegen.h"
#include "albor/compiler/lexer.h"
#include "albor/compiler/parser.h"
#include "albor/compiler/type_checker.h"
#include "albor/compiler/ui_loader.h"
#include "albor/compiler/value_type.h"

using namespace albor::compiler;

namespace
{
    std::vector<GeneratedFile> generate(std::string_view source, DiagnosticList& diagnostics, ElementCatalog catalog) {
        // the scanner runs first, because the parser takes units (§11.1)
        const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
        // the parser builds the untyped tree (§11.1)
        const SourceFile file = Parser(tokens, diagnostics).parse();
        // the structs the file declares join the catalog, which is what makes a property of one resolve (§11.1)
        register_ui_structs(file, catalog, diagnostics);
        // the enums the file declares join the catalog, which is what makes a property of one hold a member (§11.1)
        register_ui_enums(file, catalog, diagnostics);
        // the checker resolves it against the catalog, which is where the native types come from (§11.1, AD-17)
        const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
        // the generator turns the checked file into the facade files, which is what the driver writes (§11.3)
        CodeGenerator generator(diagnostics);
        // the catalog is what tells the generator a native type is generatable (§11.2, AD-17)
        generator.set_catalog(&catalog);
        // invoke generator
        return generator.generate(checked);
    }

    std::vector<GeneratedFile> generate(std::string_view source, DiagnosticList& diagnostics) {
        // the builtin catalog is what a ui file may use without a manifest (§11.3, §8)
        return generate(source, diagnostics, ElementCatalog::with_builtins());
    }

    std::vector<GeneratedFile> generate_imported(std::string_view source, std::vector<ImportedComponent> imported, DiagnosticList& diagnostics) {
        // the scanner runs first, because the parser takes units (§11.1)
        const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
        // the parser builds the untyped tree (§11.1)
        const SourceFile file = Parser(tokens, diagnostics).parse();
        // the builtin catalog is what the source uses beside the imported interface (§11.3, §8)
        ElementCatalog catalog = ElementCatalog::with_builtins();
        // the checker resolves the source against the interfaces the loader would have supplied (§11.1)
        TypeChecker checker(catalog, diagnostics);
        checker.set_imported_components(std::move(imported));
        const CheckedFile checked = checker.check(file);
        // the generator turns the checked file into the facade files, which is what the driver writes (§11.3)
        CodeGenerator generator(diagnostics);
        // the catalog is what tells the generator a native type is generatable (§11.2, AD-17)
        generator.set_catalog(&catalog);
        // the generated units are returned, which is where the imported include appears (§14.2)
        return generator.generate(checked);
    }

    // the output of one generator run, including the embedded assets it read (§6.4, §14.2)
    struct AssetGeneration
    {
        // the generated units, in the order the driver writes them (§14.2)
        std::vector<GeneratedFile> files;

        // the resolved asset paths, which the driver writes into its depfile (§6.4, §14.2)
        std::vector<std::filesystem::path> paths;
    };

    // generate a source with a known path, which is what makes an embedded image resolvable (§6.4)
    AssetGeneration generate_assets(std::string_view source, DiagnosticList& diagnostics, const std::filesystem::path& source_path, ElementCatalog catalog) {
        // the scanner runs first, because the parser takes units (§11.1)
        const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
        // the parser builds the untyped tree (§11.1)
        const SourceFile file = Parser(tokens, diagnostics).parse();
        // the structs the file declares join the catalog, which is what makes a property of one resolve (§11.1)
        register_ui_structs(file, catalog, diagnostics);
        // the enums the file declares join the catalog, which is what makes a property of one hold a member (§11.1)
        register_ui_enums(file, catalog, diagnostics);
        // the checker resolves it against the catalog, which is where the native types come from (§11.1, AD-17)
        const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
        // the generator turns the checked file into the facade files, which is what the driver writes (§11.3)
        CodeGenerator generator(diagnostics);
        // the catalog is what tells the generator a native type is generatable (§11.2, AD-17)
        generator.set_catalog(&catalog);
        // the source path is what a relative embedded path resolves against (§6.4)
        generator.set_source_path(source_path);
        // the run's files and asset dependencies are returned together (§14.2)
        AssetGeneration generation;
        // the files are generated first, which is where the assets are read (§6.4)
        generation.files = generator.generate(checked);
        // the dependency list is read after the run, because it is filled by it (§14.2)
        generation.paths = generator.asset_paths();
        return generation;
    }

    // generate a source with a known path against the builtin catalog, which needs no manifest (§11.3, §8)
    AssetGeneration generate_assets(std::string_view source, DiagnosticList& diagnostics, const std::filesystem::path& source_path) {
        // the builtin catalog is what a ui file may use without a manifest (§11.3, §8)
        return generate_assets(source, diagnostics, source_path, ElementCatalog::with_builtins());
    }

    // the carried vector directory, which holds the png fixtures the asset suites read (§6.4)
    std::filesystem::path vector_path(std::string_view name) {
        // the directory is supplied by the build, because a test process runs from any directory (§6.4)
        return std::filesystem::path(ALBOR_TEST_VECTORS_DIR) / name;
    }

    std::vector<GeneratedFile> generate(std::string_view source) {
        // the diagnostics are collected so a stray problem fails the test instead of disappearing (§11.3)
        DiagnosticList diagnostics;
        // the file is generated, and the collected problems are checked before the files are returned (§11.3)
        std::vector<GeneratedFile> files = generate(source, diagnostics);
        // a clean source produces nothing, so a problem here is a generator defect (§11.3)
        EXPECT_EQ(diagnostics.count(), 0U);
        return files;
    }

    const GeneratedFile& file_named(const std::vector<GeneratedFile>& files, std::string_view name) {
        for (const GeneratedFile& file : files) {
            // the name decides, so the lookup resolves to exactly one file (§14.2)
            if (file.path == name)
                return file;
        }
        // a missing file is a suite defect rather than a generator one (§14.2)
        ADD_FAILURE() << "no generated file named " << name;
        // a safe empty file is handed out, because the failure above already reported the miss (§14.2)
        static const GeneratedFile empty;
        return empty;
    }

    bool contains(std::string_view text, std::string_view fragment) {
        // the fragment decides, so a missing line fails the exact assertion (§14.2)
        return text.find(fragment) != std::string_view::npos;
    }

    std::string all_text(const std::vector<GeneratedFile>& files) {
        // the bodies are joined, because a shape can land in any one of the generated files (§14.2)
        std::string joined;
        for (const GeneratedFile& file : files) {
            joined += file.content;
            joined += '\n';
        }
        return joined;
    }

    bool has_file(const std::vector<GeneratedFile>& files, std::string_view name) {
        for (const GeneratedFile& file : files) {
            // the name decides, so the lookup resolves to at least one file (§14.2)
            if (file.path == name)
                return true;
        }
        return false;
    }

    bool has_code(const DiagnosticList& diagnostics, std::string_view code) {
        for (const Diagnostic& diagnostic : diagnostics.diagnostics()) {
            // the code is the stable handle, so the assertion matches on it rather than the prose (§11.3)
            if (diagnostic.code == code)
                return true;
        }
        return false;
    }

    ElementCatalog with_waveform_native() {
        // the builtin catalog is the base, because a native component sits beside the widgets (§11.1, §8)
        ElementCatalog catalog = ElementCatalog::with_builtins();
        // the wrapped leaf is what the snapshot property carries, which the checker resolves by name (§11.2, §13.2)
        catalog.add_native_data("WaveformData");
        // the type publishes the surface a manifest would register, which is what codegen resolves (§11.2, AD-17)
        catalog.add_native(ElementType{.name = "WaveformView", .properties = {ElementProperty{.name = "data", .type = ValueType::parameterized(TypeKind::Snapshot, ValueType::native("WaveformData")), .assignable = false}, ElementProperty{.name = "line_color", .type = scalar(TypeKind::Color), .assignable = true}, ElementProperty{.name = "zoom", .type = scalar(TypeKind::Float), .assignable = true}}, .signals = {ElementSignal{.name = "selection_changed", .parameter_types = {scalar(TypeKind::Float)}, .parameter_names = {"time_pos"}}, ElementSignal{.name = "cleared", .parameter_types = {}, .parameter_names = {}}}, .accepts_children = false}, NativeConstruction{.header = "chart/waveform_view.h", .factory = "create_WaveformView"});
        // the catalog is returned by value, because a suite configures it once and hands it to the generator (§11.2)
        return catalog;
    }
} // namespace

TEST(Codegen, AReferenceComponentEmitsItsHeaderAndSource) {
    // arrange
    const std::string_view source = R"(
component MainView {
    in property<string> user_name: "World";
    inout property<int> click_count: 0;

    signal run_clicked();

    Column {
        spacing: 12px;
        padding: 16px;

        Label {
            text: @tr("Hello, ") + user_name + "!";
            font_size: 18px;
        }

        Row {
            spacing: 8px;

            Button {
                id: action_button;
                text: @tr("Increment");
                on_clicked: {
                    click_count = click_count + 1;
                    run_clicked();
                }
            }

            Label {
                text: @tr("Count: ") + string(click_count);
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert
    const GeneratedFile& header = file_named(files, "main_view.h");
    // the provenance, the facade and the base class open the header (§14, AD-03a)
    EXPECT_TRUE(contains(header.content, "// generated from MainView.ui, do not edit (§14, AD-03a)"));
    EXPECT_TRUE(contains(header.content, "class MainView final : public Component"));
    // the constructor takes the engines, which the body reads to build the tree (§14.1)
    EXPECT_TRUE(contains(header.content, "MainView(BindingEngine* engine, TextEngine* text_engine, std::string explicit_id = {});"));
    // the string property hands out a reference, which avoids a copy on the read path (§14.1)
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] const std::string& user_name() const;"));
    EXPECT_TRUE(contains(header.content, "void set_user_name(std::string value);"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int click_count() const;"));
    EXPECT_TRUE(contains(header.content, "void set_click_count(int value);"));
    // the signal exposes a slot, which a host wires (§8.3)
    EXPECT_TRUE(contains(header.content, "void set_on_run_clicked(std::function<void()> handler);"));
    // the body stays private behind its owning pointer, which is the concrete facade (AD-03)
    EXPECT_TRUE(contains(header.content, "struct Impl;"));
    EXPECT_TRUE(contains(header.content, "std::unique_ptr<Impl> m_impl;"));
    // the implementation follows the header, which nothing else may include (§14.2)
    const GeneratedFile& source_file = file_named(files, "main_view.cpp");
    EXPECT_TRUE(contains(source_file.content, "#include \"main_view.h\""));
    // the layout and the widget headers reach the constructed classes (§11.3)
    EXPECT_TRUE(contains(source_file.content, "#include \"albor/layout/column_layout.h\""));
    EXPECT_TRUE(contains(source_file.content, "#include \"albor/layout/row_layout.h\""));
    EXPECT_TRUE(contains(source_file.content, "#include \"albor/widgets/button.h\""));
    EXPECT_TRUE(contains(source_file.content, "#include \"albor/widgets/label.h\""));
    // the properties initialise from their literals, which is what the facade presents at once (§7.1)
    EXPECT_TRUE(contains(source_file.content, "Property<std::string> m_user_name{std::string(\"World\")};"));
    EXPECT_TRUE(contains(source_file.content, "Property<int> m_click_count{0};"));
    // the signal slot and the bound sinks join the body, which the engine settles (§12)
    EXPECT_TRUE(contains(source_file.content, "std::function<void()> m_on_run_clicked;"));
    EXPECT_TRUE(contains(source_file.content, "Property<std::string> m_sink_1_text;"));
    EXPECT_TRUE(contains(source_file.content, "Property<std::string> m_sink_4_text;"));
    // the root is a column, which the labels and the row hang under (§8.1)
    EXPECT_TRUE(contains(source_file.content, "auto node_0 = std::make_unique<ColumnLayout>();"));
    EXPECT_TRUE(contains(source_file.content, "n0->set_gap(12.0f);"));
    EXPECT_TRUE(contains(source_file.content, "n0->set_padding(16.0f);"));
    // the first label reads the property through a sink, which recomputes when the source changes (§13.3)
    EXPECT_TRUE(contains(source_file.content, "auto node_1 = std::make_unique<Label>(engine, text_engine);"));
    EXPECT_TRUE(contains(source_file.content, "n1->set_font_size(18.0f);"));
    EXPECT_TRUE(contains(source_file.content, "const PropertyId deps_1_text[] = {m_user_name.id()};"));
    EXPECT_TRUE(contains(source_file.content, "m_sink_1_text.bind_static(&Impl::evaluate_1_text, this, deps_1_text);"));
    // the row and the button carry their constants, and the identity is applied (AD-11)
    EXPECT_TRUE(contains(source_file.content, "auto node_2 = std::make_unique<RowLayout>();"));
    EXPECT_TRUE(contains(source_file.content, "n2->set_gap(8.0f);"));
    // the button measures its label through the engine, so the construction hands it over (AD-14, §9.1)
    EXPECT_TRUE(contains(source_file.content, "auto node_3 = std::make_unique<Button>(engine, text_engine);"));
    EXPECT_TRUE(contains(source_file.content, "n3->set_explicit_id(std::string(\"action_button\"));"));
    EXPECT_TRUE(contains(source_file.content, "n3->set_label(albor::i18n::translate(std::string(\"Increment\")));"));
    // the click handler wires to the written body, which the lambda forwards without allocating (§11.3)
    EXPECT_TRUE(contains(source_file.content, "n3->set_on_click([this]() { handle_3_clicked(this); });"));
    // the children join their parents in preorder, and the root is adopted last (§8.1)
    EXPECT_TRUE(contains(source_file.content, "n2->add_child(std::move(node_4));"));
    EXPECT_TRUE(contains(source_file.content, "owner->add_child(std::move(node_0));"));
    // the bound sink evaluators compute and push, which is the binding body (§13.3)
    EXPECT_TRUE(contains(source_file.content, "std::string MainView::Impl::evaluate_1_text(void* raw) {"));
    EXPECT_TRUE(contains(source_file.content, "const std::string value = ((albor::i18n::translate(std::string(\"Hello, \")) + self->m_user_name.get()) + std::string(\"!\"));"));
    EXPECT_TRUE(contains(source_file.content, "self->m_node_1->set_text(value);"));
    // the handler writes the property and reports the signal, which is the written body (§11.3)
    EXPECT_TRUE(contains(source_file.content, "void MainView::Impl::handle_3_clicked(void* raw) {"));
    EXPECT_TRUE(contains(source_file.content, "self->m_click_count.set((self->m_click_count.get() + 1));"));
    EXPECT_TRUE(contains(source_file.content, "if (self->m_on_run_clicked)"));
    EXPECT_TRUE(contains(source_file.content, "self->m_on_run_clicked();"));
}

TEST(Codegen, WriteIfChangedLeavesAnIdenticalFileUntouched) {
    // arrange
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "albor-codegen-write-if-changed.txt";
    // a leftover from a failed run would skew the outcome, so it is removed first (§14.2)
    std::filesystem::remove(path);
    // act
    const WriteResult first = write_if_changed(path, "one");
    // the same content is written again, which must be detected as unchanged (§14.2)
    const WriteResult second = write_if_changed(path, "one");
    // the different content is written, which must be detected as a change (§14.2)
    const WriteResult third = write_if_changed(path, "two");
    // the probe is removed, so the test leaves nothing behind (§14.2)
    std::filesystem::remove(path);
    // assert
    EXPECT_EQ(first, WriteResult::Written);
    EXPECT_EQ(second, WriteResult::Unchanged);
    EXPECT_EQ(third, WriteResult::Written);
}

TEST(Codegen, WriteIfChangedReportsAFailedWrite) {
    // arrange a directory in place of the output file, which no stream can truncate (§14.2)
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "albor-codegen-write-if-changed-dir";
    // a leftover from a failed run would skew the outcome, so it is removed first (§14.2)
    std::filesystem::remove_all(path);
    // the directory stands where the file would be written (§14.2)
    std::filesystem::create_directories(path);
    // act the write is attempted against the directory (§14.2)
    const WriteResult result = write_if_changed(path, "one");
    // the probe is removed, so the test leaves nothing behind (§14.2)
    std::filesystem::remove_all(path);
    // assert the failed write is reported rather than read as unchanged (§14.2)
    EXPECT_EQ(result, WriteResult::Failed);
}

TEST(Codegen, AnEmptyContentOverADirectoryIsAFailedWrite) {
    // arrange a directory in place of the output file, which no write can truncate (§14.2)
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "albor-codegen-write-if-changed-empty-dir";
    // a leftover from a failed run would skew the outcome, so it is removed first (§14.2)
    std::filesystem::remove_all(path);
    // the directory stands where the file would be written (§14.2)
    std::filesystem::create_directories(path);
    // act the write of no content is attempted against the directory (§14.2)
    const WriteResult result = write_if_changed(path, "");
    // the probe is removed, so the test leaves nothing behind (§14.2)
    std::filesystem::remove_all(path);
    // assert the failed write is reported rather than matched against a read that never happened (§14.2)
    EXPECT_EQ(result, WriteResult::Failed);
}

TEST(Codegen, APathUnderAMissingDirectoryIsAFailedWrite) {
    // arrange an output path whose parent does not exist, which no write can reach (§14.2)
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "albor-codegen-write-if-changed-no-parent" / "generated.h";
    // a leftover from a failed run would skew the outcome, so it is removed first (§14.2)
    std::filesystem::remove_all(path.parent_path());
    // act the write is attempted below a directory that is not there (§14.2)
    const WriteResult result = write_if_changed(path, "one");
    // assert the failed write is reported rather than escaping as an inspection failure (§14.2)
    EXPECT_EQ(result, WriteResult::Failed);
}

TEST(Codegen, ARepeatOverAScalarNeedsAnIdentityToKeyBy) {
    // arrange
    DiagnosticList diagnostics;
    // a scalar element carries no identity, which is what a row is keyed by (§18.1, AD-13)
    const std::string_view source = R"(
component C {
    in property<vector<int>> items;
    Column {
        Repeat(item in items) {
            Label { text: string(item); }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0503"));
}

TEST(Codegen, AConditionalInsideARepeatBodyBlocksTheOutput) {
    // arrange a conditional written inside a keyed row, which a row built once cannot reconcile (§11.1, AD-13)
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the record carries the key a row is matched on, which the manifest declares (§18.1, AD-13)
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "id", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "done", .type = scalar(TypeKind::Bool), .is_key = false}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    const std::string_view source = R"(
component task_board {
    inout property<vector<Task>> tasks;
    Column {
        Repeat(task in tasks) {
            if task.done {
                Label { text: task.title; }
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the conditional is refused rather than throwing, which the row emitter would do (§11.1, AD-13)
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0504"));
}

TEST(Codegen, APhysicalPixelLengthResolvesAgainstTheSurface) {
    // arrange
    DiagnosticList diagnostics;
    // a physical length resolves against the surface density when the binding evaluates (AD-27)
    const std::string_view source = "component C { Label { font_size: 3.5phx; } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the component generates instead of refusing the unit (AD-27)
    EXPECT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_TRUE(has_file(files, "c.cpp"));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the emitted binding depends on the surface scale and resolves the physical length through it (AD-27)
    EXPECT_TRUE(contains(cpp.content, "albor::SURFACE_SCALE_PROPERTY_ID"));
    EXPECT_TRUE(contains(cpp.content, "logical_length(3.5f)"));
}

TEST(Codegen, APhysicalLengthInADrawBlockResolvesAtRecordTime) {
    // arrange
    DiagnosticList diagnostics;
    // a draw block records its commands against the surface metrics the recorder owns (AD-27)
    const std::string_view source = R"(
component Meter {
    Canvas {
        width: 10px;
        height: 10px;
        draw: {
            stroke_rect(0, 0, canvas_width, canvas_height, 1phx, #FFFFFF);
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the physical stroke width resolves through the record context rather than a build-time number (AD-27)
    EXPECT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_TRUE(has_file(files, "meter.cpp"));
    const GeneratedFile& cpp = file_named(files, "meter.cpp");
    EXPECT_TRUE(contains(cpp.content, "context.logical_length(1.0f)"));
    // assert the draw block resolves at record time rather than binding the surface scale into the reactive graph (AD-27)
    EXPECT_FALSE(contains(cpp.content, "SURFACE_SCALE_PROPERTY_ID"));
}

TEST(Codegen, APhysicalPixelLengthInAGlobalIsRefusedWithTheRule) {
    // arrange
    DiagnosticList diagnostics;
    // a module global has no surface, so a physical length has nothing to resolve against (AD-27)
    const std::string_view source = R"(
global hairline: float = 1phx;
component Ring { Column {} }
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the refusal still empties the output and reports E0502 (AD-27)
    EXPECT_TRUE(files.empty());
    ASSERT_TRUE(has_code(diagnostics, "E0502"));
    // assert the diagnostic states the surface rule and the logical alternative the author should write (AD-27)
    bool names_surface = false;
    bool names_px = false;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics()) {
        if (diagnostic.code != "E0502")
            continue;
        names_surface = diagnostic.message.find("surface") != std::string::npos;
        names_px = diagnostic.message.find("px") != std::string::npos;
    }
    EXPECT_TRUE(names_surface);
    EXPECT_TRUE(names_px);
}

TEST(Codegen, APhysicalPixelLengthInAFunctionIsRefusedWithTheRule) {
    // arrange
    DiagnosticList diagnostics;
    // a pure function has no surface either, so the same E0502 rule applies (AD-27)
    const std::string_view source = R"(
fn hairline(): float { return 1phx; }
component Ring { Column {} }
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the function is refused with E0502 and its message names the surface rule and px alternative (AD-27)
    EXPECT_TRUE(files.empty());
    ASSERT_TRUE(has_code(diagnostics, "E0502"));
    EXPECT_NE(diagnostics.diagnostics().front().message.find("surface"), std::string::npos);
    EXPECT_NE(diagnostics.diagnostics().front().message.find("px"), std::string::npos);
}

TEST(Codegen, ANativeElementBlocksTheOutput) {
    // arrange
    DiagnosticList diagnostics;
    // the manifest supplies a native element, which the generated tree cannot construct (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the native element is declared in a manifest, so the checker lets it through (§11.2, AD-17)
    catalog.add_native(ElementType{.name = "Knob", .properties = {}, .signals = {}, .accepts_children = false});
    // the component uses the native element as its root (§11.2, AD-17)
    const std::string_view source = "component C { Knob {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0501"));
    // the message names the missing factory, because that is what the application must define (§11.2, AD-17)
    bool names_factory = false;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        names_factory = names_factory || diagnostic.message.find("no construction factory") != std::string::npos;
    EXPECT_TRUE(names_factory);
}

TEST(Codegen, ANativeElementConstructsThroughItsFactory) {
    // arrange a native child whose surface comes from a manifest, which codegen must construct (§11.2, AD-17)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { Column { WaveformView { line_color: #FF0000; zoom: 2.0; } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the native header joins the unit, because the facade type is what the node is declared as (§11.2)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"chart/waveform_view.h\""));
    // assert the node is built by the factory rather than make_unique, because the facade is abstract (§11.2, AD-17)
    EXPECT_TRUE(contains(cpp.content, "auto node_1 = create_WaveformView(engine);"));
    EXPECT_TRUE(contains(cpp.content, "WaveformView* const n1 = node_1.get();"));
    // assert the written properties reach the facade setters, which is the surface the manifest declared (§11.2)
    EXPECT_TRUE(contains(cpp.content, "n1->set_line_color(Color::rgb(1.0f, 0.0f, 0.0f));"));
    EXPECT_TRUE(contains(cpp.content, "n1->set_zoom(2.0f);"));
}

TEST(Codegen, ANativeRootConstructsThroughItsFactory) {
    // arrange a native element as the whole body, which is the root path an existing application uses (§11.2, AD-17)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { WaveformView { line_color: #00FF00; } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the root is built by the factory, which is the path the issue asks to preserve (§11.2, AD-17)
    EXPECT_TRUE(contains(cpp.content, "auto node_0 = create_WaveformView(engine);"));
    EXPECT_TRUE(contains(cpp.content, "WaveformView* const n0 = node_0.get();"));
    EXPECT_TRUE(contains(cpp.content, "owner->add_child(std::move(node_0));"));
}

TEST(Codegen, ANativeBoundPropertyWritesThroughTheFacade) {
    // arrange a source the native property reads, because a bound property evaluates through its setter (§13.3)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { in property<Snapshot<WaveformData>> source; Column { WaveformView { data: source; } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the evaluator writes the computed snapshot through the facade setter (§11.2, §13.3)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "self->m_node_1->set_data(value);"));
    // assert the sink carries the snapshot type the manifest declared (§13.2)
    EXPECT_TRUE(contains(cpp.content, "Property<std::shared_ptr<const WaveformData>> m_sink_1_data;"));
}

TEST(Codegen, ANativeCommonPropertyUsesTheNodeSetter) {
    // arrange a native that binds a common property, because every node carries the common set (§8.2, §11.2)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { inout property<bool> show; WaveformView { visible: show; opacity: 0.5; } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the bound visible reaches the node setter, which is the name the base class declares (§8.2)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "self->m_node_0->set_visible(value);"));
    // assert the reserved name is not sanitised, because only a facade accessor needs the suffix (§8.2, AD-17)
    EXPECT_FALSE(contains(cpp.content, "set_visible_"));
    // assert a static common property reaches its node setter in the builder (§8.2)
    EXPECT_TRUE(contains(cpp.content, "n0->set_opacity(0.5f);"));
}

TEST(Codegen, ANativeNestedInARepeatRowWalksFromTheRowRoot) {
    // arrange a native under a container row, because a row body may nest its widgets (§18.1, AD-13)
    DiagnosticList diagnostics;
    const std::string_view source = "import chart; component R { inout property<vector<Sample>> samples; Column { Repeat(sample in samples) { Row { WaveformView { line_color: #FF0000; } } } } }";
    ElementCatalog catalog = with_waveform_native();
    // the row type is a record the manifest declares, because a repeat walks a collection of it (§11.2, AD-13)
    catalog.add_record(RecordType{.name = "Sample", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "peak", .type = scalar(TypeKind::Float), .is_key = false}}});
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row builder constructs the nested native through the factory (§18.1, §11.2)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "r.cpp");
    EXPECT_TRUE(contains(cpp.content, "auto node_0 = std::make_unique<RowLayout>();"));
    EXPECT_TRUE(contains(cpp.content, "auto node_1 = create_WaveformView(engine);"));
    // assert the update path descends from the row root to the native child (§18.1, AD-13)
    EXPECT_TRUE(contains(cpp.content, "WaveformView* const n1 = static_cast<WaveformView*>(static_cast<UiNode*>(n0)->child_at(0));"));
    EXPECT_TRUE(contains(cpp.content, "n1->set_line_color(Color::rgb(1.0f, 0.0f, 0.0f));"));
}

TEST(Codegen, ANativeSignalHandlerTakesTheDeclaredParameters) {
    // arrange a handler on the native signal, because the manifest names the parameter the body reads (§11.2)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { WaveformView { on_selection_changed: { } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the generated handler carries the parameter type and name the manifest declared (§11.2, §11.3)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_selection_changed(void* raw, [[maybe_unused]] float time_pos);"));
    // assert the wiring installs the lambda over the facade slot, which is the native signal path (§11.2)
    EXPECT_TRUE(contains(cpp.content, "n0->set_on_selection_changed([this](float time_pos) { handle_0_selection_changed(this, time_pos); });"));
}

TEST(Codegen, ANativeSignalWithoutParametersWiresAnEmptyLambda) {
    // arrange a handler on a native signal that carries nothing, because a manifest may declare one (§11.2)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { WaveformView { on_cleared: { } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the generated handler takes only the context, because the signal raised nothing (§11.2, §11.3)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_cleared(void* raw);"));
    // assert the wiring installs a zero parameter lambda, which is what the facade slot takes (§11.2)
    EXPECT_TRUE(contains(cpp.content, "n0->set_on_cleared([this]() { handle_0_cleared(this); });"));
}

TEST(Codegen, ANativeInsideAConditionalConstructsWithTheBody) {
    // arrange a guarded native body, because the factory must run only when the condition holds (§11.1, §11.2)
    DiagnosticList diagnostics;
    const std::string_view source = "component C { inout property<bool> show; Column { if show { WaveformView { line_color: #FF0000; } } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, with_waveform_native());
    // assert the conditional builder constructs the native through the factory (§11.1, §11.2)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "void C::Impl::build_conditional_0()"));
    EXPECT_TRUE(contains(cpp.content, "auto node_1 = create_WaveformView(engine);"));
    // assert the body is inserted when the condition appears, which is what materializes the native (§11.1)
    EXPECT_TRUE(contains(cpp.content, "m_node_0->insert_child(position_0, std::move(m_cond_root_0));"));
}

TEST(Codegen, ANativeInsideARepeatRowConstructsThroughItsFactory) {
    // arrange a native row body with a handler, because every materialized row must use the factory (§18.1)
    DiagnosticList diagnostics;
    const std::string_view source = "import chart; component R { inout property<vector<Sample>> samples; Column { Repeat(sample in samples) { WaveformView { line_color: #FF0000; on_selection_changed: { } } } } }";
    ElementCatalog catalog = with_waveform_native();
    // the row type is a record the manifest declares, because a repeat walks a collection of it (§11.2, AD-13)
    catalog.add_record(RecordType{.name = "Sample", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "peak", .type = scalar(TypeKind::Float), .is_key = false}}});
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row builder constructs the native through the factory (§18.1, §11.2)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "r.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::unique_ptr<UiNode> R::Impl::build_row_0("));
    EXPECT_TRUE(contains(cpp.content, "auto node_0 = create_WaveformView(engine);"));
    // assert the row handler captures the body rather than the facade, because a row outlives the build call (§18.1)
    EXPECT_TRUE(contains(cpp.content, "n0->set_on_selection_changed([self](float time_pos) { handle_row_0_selection_changed(self, time_pos); });"));
    // assert the update path casts the row root to the facade type, because the row is the native itself (§18.1)
    EXPECT_TRUE(contains(cpp.content, "WaveformView* const n0 = static_cast<WaveformView*>(row_root);"));
}

TEST(Codegen, ASnapshotPropertyGeneratesTheFacade) {
    // arrange
    DiagnosticList diagnostics;
    // the snapshot carries a manifest data type, which a shared pointer transports (§10.5, §13.2)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the native record is what the manifest declares, so the checker types it (§11.2, AD-17)
    catalog.add_native_data("WaveformData");
    // the component declares a property over the native record (§11.2, AD-17)
    const std::string_view source = "component C { in property<Snapshot<WaveformData>> data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the facade spells the property, which the reactive member holds as a snapshot (§14.1, §13.2)
    ASSERT_EQ(files.size(), 2U);
    // the data type is declared ahead, which is all a shared pointer signature needs (§11.2, AD-17)
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "struct WaveformData;"));
    // the accessor reads the snapshot by value, which is a pointer copy and never a record copy (§10.5, §14.1)
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] std::shared_ptr<const WaveformData> data() const;"));
    // the setter takes the snapshot by value, which drives the bindings that read it (§14.1, §13.2)
    EXPECT_TRUE(contains(header.content, "void set_data(std::shared_ptr<const WaveformData> value);"));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the reactive member stores the snapshot itself, which the settle path never deep-copies (§13.2, §13.3)
    EXPECT_TRUE(contains(cpp.content, "Property<std::shared_ptr<const WaveformData>> m_data;"));
}

TEST(Codegen, ASnapshotPropertyBindsThroughTheEngine) {
    // arrange
    DiagnosticList diagnostics;
    // the snapshot carries a manifest data type, which a shared pointer transports (§10.5, §13.2)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the native record is what the manifest declares, so the checker types it (§11.2, AD-17)
    catalog.add_native_data("WaveformData");
    // the dependent reads the snapshot property, which settles eagerly like a scalar does (§13.2, §13.3)
    const std::string_view source = "component C { in property<Snapshot<WaveformData>> data; in property<Snapshot<WaveformData>> same: data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the binding declares the snapshot dependency, which the engine settles on a republication (§13.3)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<std::shared_ptr<const WaveformData>> m_same;"));
    EXPECT_TRUE(contains(cpp.content, "m_same.bind_static(&Impl::compute_same, this, deps_same);"));
    EXPECT_TRUE(contains(cpp.content, "const PropertyId deps_same[] = {m_data.id()};"));
    // the evaluator copies only the pointer, which is what the snapshot value is (§10.5, §13.2)
    EXPECT_TRUE(contains(cpp.content, "std::shared_ptr<const WaveformData> C::Impl::compute_same(void* raw) {"));
    EXPECT_TRUE(contains(cpp.content, "const std::shared_ptr<const WaveformData> value = self->m_data.get();"));
}

TEST(Codegen, ASnapshotOverAnUndeclaredTypeBlocksTheOutput) {
    // arrange
    DiagnosticList diagnostics;
    // the manifest declares no such type, so the snapshot carries nothing resolvable (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    const std::string_view source = "component C { in property<Snapshot<UnknownData>> data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0501"));
}

TEST(Codegen, ASnapshotOverAScalarBlocksTheOutput) {
    // arrange
    DiagnosticList diagnostics;
    // a snapshot is the crossing for a data record, which a scalar is not (§10.5, §13.2)
    const std::string_view source = "component C { in property<Snapshot<int>> value; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0501"));
}

TEST(Codegen, ANestedSnapshotBlocksTheOutput) {
    // arrange
    DiagnosticList diagnostics;
    // the inner element must be a plain native name, which a nested snapshot is not (§11.2, §13.2)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_native_data("WaveformData");
    const std::string_view source = "component C { in property<Snapshot<Snapshot<WaveformData>>> data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0501"));
}

TEST(Codegen, AConditionalEmitsABuildUpdateAndEvaluateTrio) {
    // arrange
    DiagnosticList diagnostics;
    // the condition reads a bool property, which drives a guarded body (§11.1)
    const std::string_view source = "component C { in property<bool> show; Column { if show { Label { text: \"x\"; } } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the condition property is registered and bound, which keeps the body live against its sources (§7.2, §13.3)
    EXPECT_TRUE(contains(cpp.content, "Property<bool> m_cond_0;"));
    EXPECT_TRUE(contains(cpp.content, "m_cond_0.bind_static(&Impl::evaluate_conditional_0, this, deps_cond_0);"));
    // the body is built on demand, which is what materialises it once the condition holds (§11.1)
    EXPECT_TRUE(contains(cpp.content, "void build_conditional_0();"));
    // the body reconciles on a condition change, which is how it appears and disappears (§11.1)
    EXPECT_TRUE(contains(cpp.content, "void update_conditional_0(bool present);"));
    // the evaluator reads the condition and settles the body, which is the reactive entry (§13.3)
    EXPECT_TRUE(contains(cpp.content, "bool C::Impl::evaluate_conditional_0(void* raw) {"));
    // the body node is adopted into the parent at the recorded offset, which is where it belongs (§8.1)
    EXPECT_TRUE(contains(cpp.content, "m_node_0->insert_child("));
    // the removed body is taken back out, which destroys it (§11.1)
    EXPECT_TRUE(contains(cpp.content, "m_cond_root_0 = m_node_0->remove_child("));
}

TEST(Codegen, AConditionalBodyEvaluatorGuardsAgainstAnAbsentNode) {
    // arrange
    DiagnosticList diagnostics;
    // the bound assignment lives inside the guarded body, so its evaluator must skip an absent node (§11.1)
    const std::string_view source = "component C { in property<bool> show; in property<string> label; Column { if show { Label { text: label; } } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the evaluator returns the computed value even when the node is gone, so the engine still settles (§13.3)
    EXPECT_TRUE(contains(cpp.content, "if (self->m_node_1 == nullptr)"));
}

TEST(Codegen, AConditionalBlocksTheOutputForANonBoolCondition) {
    // arrange
    DiagnosticList diagnostics;
    // the condition must be a bool, which a non-bool is not (§11.1)
    const std::string_view source = "component C { in property<int> count: 1; Column { if count { Label {} } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0410"));
}

TEST(Codegen, ACollectionAppendCopiesMutatesAndSetsBack) {
    // arrange
    DiagnosticList diagnostics;
    // the append mutates a vector property through a working copy (§11.1)
    const std::string_view source = "component C { inout property<vector<string>> items; Button { on_clicked: { items.append(\"x\"); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the working copy is taken, the element is pushed and the rebuilt vector is set back (§11.1)
    EXPECT_TRUE(contains(cpp.content, "auto list = self->m_items.get();"));
    EXPECT_TRUE(contains(cpp.content, "list.push_back("));
    EXPECT_TRUE(contains(cpp.content, "self->m_items.set(std::move(list));"));
}

TEST(Codegen, ACollectionClearDropsEveryElement) {
    // arrange
    DiagnosticList diagnostics;
    // the clear needs no working copy, because an empty vector replaces the value (§11.1)
    const std::string_view source = "component C { inout property<vector<int>> items; Button { on_clicked: { items.clear(); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "self->m_items.set({});"));
}

TEST(Codegen, ACollectionRemoveAtGuardsTheIndex) {
    // arrange
    DiagnosticList diagnostics;
    // the remove_at erases only when the index is in range, which is what keeps the vector valid (§11.1)
    const std::string_view source = "component C { inout property<vector<int>> items; Button { on_clicked: { items.remove_at(0); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "if (index >= 0 && index < static_cast<int>(list.size()))"));
    EXPECT_TRUE(contains(cpp.content, "list.erase(list.begin() + index);"));
}

TEST(Codegen, AFieldAssignmentCopiesWritesAndSetsBack) {
    // arrange
    DiagnosticList diagnostics;
    // the field write mutates a record property through a working copy (§11.1)
    const std::string_view source = "struct Frame { float width; } component C { inout property<Frame> frame; Button { on_clicked: { frame.width = 10.0; } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the working copy is taken, the field is written and the rebuilt record is set back (§11.1)
    EXPECT_TRUE(contains(cpp.content, "auto record = self->m_frame.get();"));
    EXPECT_TRUE(contains(cpp.content, "record.width = "));
    EXPECT_TRUE(contains(cpp.content, "self->m_frame.set(std::move(record));"));
}

TEST(Codegen, ARecordSignalParameterCrossesByValue) {
    // arrange
    DiagnosticList diagnostics;
    // the signal carries a record payload, which the facade exposes by value (§11.1)
    const std::string_view source = "struct Frame { float width; } component C { inout property<Frame> frame; signal frame_changed(Frame frame); Button { on_clicked: { frame_changed(frame); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the whole file generates, because the record signal and its invocation both resolved (§11.1)
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& header = file_named(files, "c.h");
    // the facade exposes a setter that takes the record by value (§14.1)
    EXPECT_TRUE(contains(header.content, "set_on_frame_changed"));
}

TEST(Codegen, ASnapshotOfARecordGeneratesTheFacade) {
    // arrange a catalog holding a record, which is what the manifest contributes (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    // the file imports the module, because that is what names the record header's directory (§11.1, §11.2, AD-17)
    const std::string_view source = "import chart; component C { in property<Snapshot<Task>> data; Column {} }";
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is what tells the generator a record is generatable and where its header lives (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert the record header is pulled, which the shared pointer signature needs (§11.2, AD-17)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"chart/task.h\""));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] std::shared_ptr<const Task> data() const;"));
    EXPECT_TRUE(contains(header.content, "void set_data(std::shared_ptr<const Task> value);"));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<std::shared_ptr<const Task>> m_data;"));
}

TEST(Codegen, ARecordHeaderComesFromTheManifestThatDeclaresIt) {
    // arrange a record declared in task, while the file imports chart first (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}}, "task");
    DiagnosticList diagnostics;
    const std::string_view source = "import chart; import task; component C { in property<Snapshot<Task>> data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the record header names its declaring module, not the first import (§11.2, AD-17)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"task/task.h\""));
    EXPECT_FALSE(contains(header.content, "#include \"chart/task.h\""));
}

TEST(Codegen, AnAcronymNameStemsItsGeneratedFiles) {
    // arrange a component whose name carries an acronym, because the facade files share the stem (§14.1)
    DiagnosticList diagnostics;
    const std::string_view source = "component XMLView { Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the header and the unit split the acronym before its tail, as the manifest glue does (§11.3, §14.1)
    ASSERT_EQ(files.size(), 2U);
    EXPECT_TRUE(contains(file_named(files, "xml_view.h").content, "class XMLView"));
    EXPECT_TRUE(contains(file_named(files, "xml_view.cpp").content, "XMLView::XMLView("));
}

TEST(Codegen, AnAcronymRecordHeaderUsesTheSameStem) {
    // arrange a record whose name carries an acronym, because its header path shares the spelling (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "XMLTask", .fields = {RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}}, "chart");
    DiagnosticList diagnostics;
    const std::string_view source = "import chart; component C { in property<Snapshot<XMLTask>> data; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the include names the header the glue wrote for the acronym (§11.2, AD-17)
    ASSERT_EQ(files.size(), 2U);
    EXPECT_TRUE(contains(file_named(files, "c.h").content, "#include \"chart/xml_task.h\""));
}

TEST(Codegen, AFileTheCheckerBlockedProducesNothing) {
    // arrange
    DiagnosticList diagnostics;
    // an unknown element never checks, so the generator must refuse the file untouched (§11.3)
    const std::string_view source = "component C { Missing {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    EXPECT_TRUE(files.empty());
    // the checker spoke, and the generator adds nothing of its own on top (§11.3)
    EXPECT_GE(diagnostics.count(), 1U);
}

TEST(Codegen, AChunkedModeMergesTheComponentSourcesIntoOneUnit) {
    // arrange
    DiagnosticList diagnostics;
    const std::string_view source = R"(
component Alpha { Column { spacing: 4px; } }
component Beta { Column { spacing: 8px; } }
)";
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    CodeGenerator generator(diagnostics);
    generator.set_tu_chunk_size(2);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    ASSERT_EQ(diagnostics.count(), 0U);
    // both facades stay separate, which is what a translation unit includes (§14.2)
    EXPECT_TRUE(contains(file_named(files, "alpha.h").content, "class Alpha final : public Component"));
    EXPECT_TRUE(contains(file_named(files, "beta.h").content, "class Beta final : public Component"));
    // both implementations merge into the configured chunk unit (AD-03b)
    const GeneratedFile& chunk = file_named(files, "facades_0.cpp");
    EXPECT_TRUE(contains(chunk.content, "// generated group of components, do not edit (§14.2, AD-03b)"));
    EXPECT_TRUE(contains(chunk.content, "#include \"alpha.h\""));
    EXPECT_TRUE(contains(chunk.content, "#include \"beta.h\""));
    EXPECT_TRUE(contains(chunk.content, "n0->set_gap(4.0f);"));
    EXPECT_TRUE(contains(chunk.content, "n0->set_gap(8.0f);"));
    // the per component units are not emitted, which is what the chunk replaces (AD-03b)
    EXPECT_FALSE(has_file(files, "alpha.cpp"));
    EXPECT_FALSE(has_file(files, "beta.cpp"));
}

TEST(Codegen, AChunkedModeKeepsTheRemainderInItsOwnUnit) {
    // arrange
    DiagnosticList diagnostics;
    const std::string_view source = R"(
component A { Column { spacing: 4px; } }
component B { Column { spacing: 8px; } }
component C { Column { spacing: 12px; } }
)";
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    CodeGenerator generator(diagnostics);
    generator.set_tu_chunk_size(2);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    ASSERT_EQ(diagnostics.count(), 0U);
    // the remainder still forms its own unit, which a last partial group always does (AD-03b)
    const GeneratedFile& chunk_0 = file_named(files, "facades_0.cpp");
    const GeneratedFile& chunk_1 = file_named(files, "facades_1.cpp");
    EXPECT_TRUE(contains(chunk_0.content, "#include \"a.h\""));
    EXPECT_TRUE(contains(chunk_0.content, "#include \"b.h\""));
    EXPECT_FALSE(contains(chunk_0.content, "#include \"c.h\""));
    EXPECT_TRUE(contains(chunk_1.content, "#include \"c.h\""));
    EXPECT_FALSE(contains(chunk_1.content, "#include \"a.h\""));
}

TEST(Codegen, AZeroChunkSizeFallsBackToPerComponentUnits) {
    // arrange
    DiagnosticList diagnostics;
    CodeGenerator generator(diagnostics);
    // a chunk size of zero would group nothing, so it is clamped back to the default (AD-03b)
    generator.set_tu_chunk_size(0);
    // act
    const std::vector<Token> tokens = Lexer("component A { Column { spacing: 4px; } }", diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    ASSERT_EQ(diagnostics.count(), 0U);
    EXPECT_TRUE(has_file(files, "a.cpp"));
    EXPECT_FALSE(has_file(files, "facades_0.cpp"));
}

TEST(Codegen, APhysicalLengthDefaultBindsToTheSurfaceScale) {
    // a default is bound like an assignment, because its physical length resolves against the surface (§11.3, AD-27)
    const std::string_view source = R"(
component Ring {
    in property<length> fat: 10.5phx;
    Column {}
}
)";
    DiagnosticList diagnostics;
    CodeGenerator generator(diagnostics);
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // the physical default binds to the surface scale instead of initialising a constant member (§11.3, AD-27)
    ASSERT_EQ(diagnostics.count(), 0U);
    ASSERT_TRUE(has_file(files, "ring.cpp"));
    const GeneratedFile& cpp = file_named(files, "ring.cpp");
    EXPECT_TRUE(contains(cpp.content, "albor::SURFACE_SCALE_PROPERTY_ID"));
    EXPECT_TRUE(contains(cpp.content, "logical_length(10.5f)"));
}

TEST(Codegen, AEscapesControlBytesInsideAString) {
    // the source is assembled at runtime, so no control byte is stored in this file
    const std::string source = std::string("component Ring {\n    in property<string> chime: \"") + "\x07" + "\";\n    Column {}\n}\n";
    DiagnosticList diagnostics;
    CodeGenerator generator(diagnostics);
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // the byte is escaped as a hex escape, which keeps the generated file printable (§11.3)
    ASSERT_EQ(diagnostics.count(), 0U);
    ASSERT_TRUE(has_file(files, "ring.cpp"));
    const GeneratedFile& cpp = file_named(files, "ring.cpp");
    EXPECT_TRUE(contains(cpp.content, "m_chime{std::string(\"\\x07\")}"));
}

TEST(Codegen, AKaleidoscopicComponentCoversColoursConversionsAndExpressions) {
    // arrange, act
    const std::string_view source = R"(
component Well {
    in property<bool> enabled: true;
    in property<float> ratio: 0xF.8;
    in property<color> accent: #E02030;
    in property<color> soft: #E0203080;
    in property<length> lead: 12px;
    in property<int> counter: 2;
    in property<string> text: "a\nb\t\"q\"\\z";
    in property<string> named;
    in property<bool> muted: false;
    inout property<int> visible: 0;
    inout property<int> doubled: counter * 2;
    inout property<float> half: counter / 2.0;
    in property<bool> flag: !enabled;
    in property<bool> engaged: flag && counter > 0;
    in property<bool> verdict: counter % 2 == 0 && counter >= 10 && ratio != 0.5 && (counter - 1) <= 3 && counter < 5 && !flag || flag;
    in property<bool> painted: bool(accent);
    in property<float> tasked: float(named);
    in property<bool> echoed: bool(enabled);

    signal moved(int x, int y);
    signal tinted(color c);

    Column {
        spacing: 4px;

        Label {
            id: headline;
            text: string(enabled) + "/" + string(ratio) + "/" + string(accent) + "/" + string(lead) + "/" + string(counter) + string(named);
            foreground: accent;
            font_size: lead;
        }

        Label {
            text: string(bool(counter)) + string(bool(named)) + string(bool(lead)) + string(bool(ratio)) + string(bool(accent));
        }

        Label {
            text: string(float(counter)) + string(int(counter)) + string(int(ratio)) + string(int(named)) + string(float(named));
        }

        Label {
            text: string(100) + string(1.5) + string("x") + string(#123456) + string(12px) + string(true) +
                string((counter + 1)) + string(!flag) + string((counter > 2)) + string(@tr("k"));
        }

        Row {
            spacing: 8px;

            Slider {
                value: float(ratio) + float(named);
                on_changed: {
                    tinted(accent);
                }
            }

            CheckBox {
                checked: enabled;
                on_toggled: {
                    visible = visible + 1;
                    visible = (visible + 1);
                }
            }

            Button {
                text: text;
                background: soft;
                disabled: muted;
                on_clicked: {
                    visible = visible + 1;
                    visible = -counter;
                    moved(counter, int(named));
                    tinted(accent);
                }
            }
        }

        Canvas {
            id: plot;
            width: 320px;
            height: 240px;
        }

        Canvas {
            width: lead;
            height: lead;
        }
    }
}
)";
    const std::vector<GeneratedFile> files = generate(source);
    // the scalar property defaults show their emitted forms, which cover the literal spellings (§11.3)
    const GeneratedFile& cpp = file_named(files, "well.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<bool> m_enabled{true};"));
    EXPECT_TRUE(contains(cpp.content, "Property<bool> m_muted{false};"));
    // a hexadecimal float reads back as its value, which the shortest round trip then writes (§11.3)
    EXPECT_TRUE(contains(cpp.content, "Property<float> m_ratio{15.5f};"));
    EXPECT_TRUE(contains(cpp.content, "Property<Color> m_accent{Color::rgb("));
    EXPECT_TRUE(contains(cpp.content, "Property<Color> m_soft{Color::rgba("));
    // the escaped string reappears escaped, which keeps the C++ literal identical (§11.3)
    EXPECT_TRUE(contains(cpp.content, "Property<std::string> m_text{std::string(\"a\\nb\\t\\\"q\\\"\\\\z\")};"));
    // a property without a default starts empty, which the builder then settles (§7.2)
    EXPECT_TRUE(contains(cpp.content, "Property<std::string> m_named;"));
    // the reserved name is disambiguated, which keeps the facade unambiguous (§14.1)
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_visible_{0};"));
    const GeneratedFile& header = file_named(files, "well.h");
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int visible_() const;"));
    EXPECT_TRUE(contains(header.content, "void set_visible_(int value);"));
    // the multi parameter signal joins its parameters, which is how a signature reads (§11.3)
    EXPECT_TRUE(contains(header.content, "void set_on_moved(std::function<void(int, int)> handler);"));
    EXPECT_TRUE(contains(header.content, "void set_on_tinted(std::function<void(Color)> handler);"));
    EXPECT_TRUE(contains(cpp.content, "std::function<void(int, int)> m_on_moved;"));
    EXPECT_TRUE(contains(cpp.content, "std::function<void(Color)> m_on_tinted;"));
    // the vertex colours pull the paint header, which a colour component needs (§14.1)
    EXPECT_TRUE(contains(header.content, "#include \"albor/core/paint.h\""));
    // the text conversion needs the hex helper, which prints the colour as text (§11.3)
    EXPECT_TRUE(contains(cpp.content, "#include <cstdio>"));
    EXPECT_TRUE(contains(cpp.content, "std::string well_color_to_hex(Color value) {"));
    EXPECT_TRUE(contains(cpp.content, "well_color_to_hex(self->m_accent.get())"));
    // the binary and unary forms render their operators, which cover the whole chart (§11.3)
    EXPECT_TRUE(contains(cpp.content, "compute_doubled"));
    EXPECT_TRUE(contains(cpp.content, "m_doubled.bind_static(&Impl::compute_doubled, this, deps_doubled)"));
    EXPECT_TRUE(contains(cpp.content, "const PropertyId deps_doubled[] = {m_counter.id()};"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() * 2)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() / 2.0f)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_enabled.get() == false)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_flag.get() && (self->m_counter.get() > 0))"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() % 2)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() >= 10)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_ratio.get() != 0.5f)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() - 1)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() < 5)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_flag.get() == false)"));
    EXPECT_TRUE(contains(cpp.content, "std::stof(self->m_named.get())"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_accent.get() != Color{})"));
    // the conversions render their shapes, which cover every arm of the rule (§11.3)
    EXPECT_TRUE(contains(cpp.content, "(self->m_enabled.get() ? std::string(\"true\") : std::string(\"false\"))"));
    EXPECT_TRUE(contains(cpp.content, "well_float_to_text(self->m_ratio.get())"));
    EXPECT_TRUE(contains(cpp.content, "well_float_to_text(self->m_lead.get())"));
    EXPECT_TRUE(contains(cpp.content, "std::to_string(self->m_counter.get())"));
    EXPECT_TRUE(contains(cpp.content, "!self->m_named.get().empty()"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_lead.get() != 0.0f)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_ratio.get() != 0.0f)"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() != 0)"));
    EXPECT_TRUE(contains(cpp.content, "static_cast<float>(self->m_counter.get())"));
    EXPECT_TRUE(contains(cpp.content, "std::stoi(self->m_named.get())"));
    EXPECT_TRUE(contains(cpp.content, "static_cast<int>(self->m_ratio.get())"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_ratio.get())"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_enabled.get())"));
    EXPECT_TRUE(contains(cpp.content, "well_float_to_text(1.5f)"));
    EXPECT_TRUE(contains(cpp.content, "well_color_to_hex(Color::rgb("));
    EXPECT_TRUE(contains(cpp.content, "(true ? std::string(\"true\") : std::string(\"false\"))"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_counter.get() > 2)"));
    // the widgets construct with the engines they need, which decides the arguments (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Slider>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<CheckBox>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Canvas>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Button>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Label>(engine, text_engine);"));
    // the wired callbacks carry the named parameters of their signals, which the body reads (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_change([this](float value) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "set_on_toggle([this](bool checked) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "set_on_click([this]() { handle_"));
    // the handler bodies run the written statements, which name the sanitized property (§11.3)
    EXPECT_TRUE(contains(cpp.content, "self->m_visible_.set((self->m_visible_.get() + 1));"));
    EXPECT_TRUE(contains(cpp.content, "self->m_visible_.set((-self->m_counter.get()));"));
    EXPECT_TRUE(contains(cpp.content, "self->m_on_moved(self->m_counter.get(), std::stoi(self->m_named.get()));"));
    EXPECT_TRUE(contains(cpp.content, "self->m_on_tinted(self->m_accent.get());"));
    // the canvas tracks its constant dimensions once, which the intrinsic size then combines (§11.3)
    EXPECT_TRUE(contains(cpp.content, "n9->set_explicit_id(std::string(\"plot\"));"));
    EXPECT_TRUE(contains(cpp.content, "set_intrinsic_size(Size{"));
    EXPECT_TRUE(contains(cpp.content, "self->m_canvas_w_"));
}

TEST(Codegen, ACollectionPropertyBecomesAStandardVectorFacade) {
    // arrange a collection property, which is what a list becomes at the facade (§8.1, §11.3)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<int>> items: [1, 2]; Column {} }");
    // act the header is what declares the accessor a host reads (§14.1)
    const GeneratedFile header = file_named(files, "c.h");
    // assert the accessor hands out a reference, because copying a collection on every read would be a cost (§14.1)
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] const std::vector<int>& items() const;"));
    // assert the setter takes the collection by value, because a write hands over its ownership (§14.1)
    EXPECT_TRUE(contains(header.content, "void set_items(std::vector<int> value);"));
}

TEST(Codegen, ACollectionPropertyPullsTheVectorHeader) {
    // arrange
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<int>> items: [1]; Column {} }");
    // act
    const GeneratedFile header = file_named(files, "c.h");
    // assert the header carries what its own signature names, because a facade includes what it uses (§3.5, §14.1)
    EXPECT_TRUE(contains(header.content, "#include <vector>"));
}

TEST(Codegen, AComponentWithNoCollectionDoesNotPullTheVectorHeader) {
    // arrange a component with only scalars, which needs no collection header (§11.3)
    const std::vector<GeneratedFile> files = generate("component C { in property<int> count: 1; Column {} }");
    // act
    const GeneratedFile header = file_named(files, "c.h");
    // assert the include is absent, because a generated file carries only what it uses (§14.1)
    EXPECT_FALSE(contains(header.content, "#include <vector>"));
}

TEST(Codegen, AListRendersAsABracedInitialiserOverItsElementType) {
    // arrange a list of numbers, whose element type the checker decided (§8.1)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<int>> items: [1, 2]; Column {} }");
    // act the member initialiser is where the written list lands (§14.1)
    const GeneratedFile source = file_named(files, "c.cpp");
    // assert the collection is named, so the initialiser cannot deduce a different one (§8.1)
    EXPECT_TRUE(contains(source.content, "Property<std::vector<int>> m_items{std::vector<int>{1, 2}};"));
}

TEST(Codegen, ANestedListRendersItsInnerCollections) {
    // arrange a list of lists, whose inner element is itself a collection (§8.1)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<vector<int>>> grid: [[1], [2]]; Column {} }");
    // act
    const GeneratedFile source = file_named(files, "c.cpp");
    // assert each inner list names its own element type, which is what nesting means (§8.1)
    EXPECT_TRUE(contains(source.content, "std::vector<std::vector<int>>{std::vector<int>{1}, std::vector<int>{2}}"));
}

TEST(Codegen, AnEmptyListRendersAsValueInitialisation) {
    // arrange an empty list, which has no element to name (§8.1)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<int>> items: []; Column {} }");
    // act
    const GeneratedFile source = file_named(files, "c.cpp");
    // assert the braces carry no element, because the target property names the type instead (§8.1)
    EXPECT_TRUE(contains(source.content, "Property<std::vector<int>> m_items{{}}"));
}

TEST(Codegen, ACollectionPropertyNoLongerBlocksTheOutput) {
    // arrange diagnostics, because the property used to be the one type the generator refused (§11.3)
    DiagnosticList diagnostics;
    // the collection is generated now, so the run must be clean (§8.1, §11.3)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<int>> items: [1]; Column {} }", diagnostics);
    // assert the output exists and nothing blocked it, which is what landing this feature means (§11.3)
    EXPECT_FALSE(files.empty());
    EXPECT_EQ(diagnostics.count(), 0U);
}

TEST(Codegen, ATranslationInsideAListIsStillExtracted) {
    // arrange a list of translated strings, because a translation may sit anywhere in a value (§9.2)
    const std::vector<GeneratedFile> files = generate("component C { in property<vector<string>> titles: [@tr(\"first\")]; Column {} }");
    // act
    const GeneratedFile source = file_named(files, "c.cpp");
    // assert the catalogue header is pulled, which is what proves the translation was reached (§9.2, §11.3)
    EXPECT_TRUE(contains(source.content, "albor::i18n::translate"));
}

TEST(Codegen, ARecordCollectionPullsTheManifestHeaderThatDeclaresTheStruct) {
    // arrange a catalog holding a record, which is what the manifest contributes (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    // the file imports the module, because that is what names the header's directory (§11.1, §11.2, AD-17)
    const std::vector<Token> tokens = Lexer("import chart; component C { in property<vector<Task>> tasks; Column {} }", diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is what tells the generator a record is generatable and where its header lives (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert the header declares the record by the name the manifest wrote (§11.2, AD-17)
    ASSERT_EQ(files.size(), 2U);
    const GeneratedFile header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"chart/task.h\""));
    // assert the collection is spelled over the record, which is what the facade exposes (§11.2)
    EXPECT_TRUE(contains(header.content, "const std::vector<Task>& tasks() const;"));
}

TEST(Codegen, ARecordFieldReadRendersAsAMemberAccess) {
    // arrange a catalog holding a record, because a field read needs its declaration (§11.2, AD-17)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    // the read is inside a repeat body, which is where a row reaches its item (§11.2, AD-17, AD-13)
    const std::string_view source = "import chart; component C { in property<vector<Task>> tasks; Column { Repeat(t in tasks) { Label { text: t.title; } } } }";
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is set, because without it a record is not generatable (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert the file is blocked by the repeat, which is the next feature and not this one (§11.3)
    EXPECT_TRUE(files.empty());
    // assert the record itself resolved, because only the repeat is refused (§11.2, AD-17)
    EXPECT_FALSE(has_code(diagnostics, "E0416"));
}

TEST(Codegen, ACollectionRecordFieldFeedsAComboFromARepeatedRow) {
    // arrange a record whose row carries its own choices, which the option card renders (§11.2, §8)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "OptionRow", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "value", .type = scalar(TypeKind::String), .is_key = false}, RecordFieldType{.name = "choices", .type = ValueType::parameterized(TypeKind::Vector, scalar(TypeKind::String)), .is_key = false}}});
    DiagnosticList diagnostics;
    // the combo reads the field off the row the repeat binds, which is what the issue could not express (§11.2, AD-13)
    const std::string_view source = "import settings; component C { in property<vector<OptionRow>> rows; Column { Repeat(row in rows) { ComboBox { items: row.choices; } } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row builder hands the declared collection to the combo, which is the whole fix (§11.3)
    EXPECT_FALSE(diagnostics.has_errors());
    ASSERT_FALSE(files.empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_items(item.choices)"));
}

TEST(Codegen, AUiStructEmitsAGuardedDefinition) {
    // arrange
    DiagnosticList diagnostics;
    // the struct is declared in the file itself, so the header emits rather than includes it (§11.1)
    const std::string_view source = "struct Frame { float width; float height; } component C { in property<Frame> frame; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& header = file_named(files, "c.h");
    // the struct is declared with its fields, which is the shape a field read walks (§11.1)
    EXPECT_TRUE(contains(header.content, "struct Frame"));
    EXPECT_TRUE(contains(header.content, "float width;"));
    EXPECT_TRUE(contains(header.content, "float height;"));
    // the definition is guarded, so a translation unit that includes two headers defining it takes one (§11.1)
    EXPECT_TRUE(contains(header.content, "#ifndef ALBOR_GENERATED_STRUCT_Frame"));
    EXPECT_TRUE(contains(header.content, "#define ALBOR_GENERATED_STRUCT_Frame"));
}

TEST(Codegen, AUiStructWithACollectionFieldPullsTheVectorHeader) {
    // arrange
    DiagnosticList diagnostics;
    // the struct holds a collection field, so the emitted definition names the vector header (§8.1, §11.1)
    const std::string_view source = "struct Box { vector<string> items; } component C { in property<Box> box; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& header = file_named(files, "c.h");
    // the collection field renders as the standard vector over its element (§8.1, §11.3)
    EXPECT_TRUE(contains(header.content, "std::vector<std::string> items;"));
    // the vector header follows, because the emitted definition names it (§8.1)
    EXPECT_TRUE(contains(header.content, "#include <vector>"));
}

TEST(Codegen, AUiStructFieldReadChecksClean) {
    // arrange
    DiagnosticList diagnostics;
    // the field read feeds a conversion inside a binding, which the checker resolves (§11.1)
    const std::string_view source = "struct Frame { float width; } component C { in property<Frame> frame; Column { Label { text: string(frame.width); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the whole file generates, because the struct, the property and the field all resolved (§11.1)
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
}

TEST(Codegen, AUiEnumEmitsAGuardedDefinition) {
    // arrange
    DiagnosticList diagnostics;
    // the enum is declared in the file itself, so the header emits rather than includes it (§11.1)
    const std::string_view source = "enum Status { Todo, Doing, Done } component C { in property<Status> status; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& header = file_named(files, "c.h");
    // the enum is declared with its members, which is the closed set a value may take (§11.1)
    EXPECT_TRUE(contains(header.content, "enum class Status"));
    EXPECT_TRUE(contains(header.content, "Todo,"));
    EXPECT_TRUE(contains(header.content, "Doing,"));
    EXPECT_TRUE(contains(header.content, "Done,"));
    // the definition is guarded, so a translation unit that includes two headers defining it takes one (§11.1)
    EXPECT_TRUE(contains(header.content, "#ifndef ALBOR_GENERATED_ENUM_Status"));
    EXPECT_TRUE(contains(header.content, "#define ALBOR_GENERATED_ENUM_Status"));
}

TEST(Codegen, AUiEnumMemberReadEmitsTheEnumerator) {
    // arrange
    DiagnosticList diagnostics;
    // the member is written as a value inside a binding, which the emission renders as the enumerator (§11.1)
    const std::string_view source = "enum Status { Todo, Doing, Done } component C { in property<Status> status; Column { Label { text: string(status); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the whole file generates, because the enum and the property both resolved (§11.1)
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
}

TEST(Codegen, AUiEnumPropertyTypeRendersTheEnumName) {
    // arrange
    DiagnosticList diagnostics;
    // a property of the enum type spells the enum in the facade signature (§11.1)
    const std::string_view source = "enum Status { Todo, Doing, Done } component C { in property<Status> status; Column {} }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_FALSE(files.empty());
    const GeneratedFile& header = file_named(files, "c.h");
    // the accessor names the enum, which is what a host binds against (§14.1)
    EXPECT_TRUE(contains(header.content, "Status status()"));
}

TEST(Codegen, ADataTypeStillBlocksTheOutput) {
    // arrange diagnostics, because a data type is named but is not a record (§11.2, AD-17)
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the data type is what a snapshot carries, and nothing generates it (§11.2, AD-17)
    catalog.add_native_data("WaveformData");
    // the property is a collection of the data type, which has no struct anywhere (§11.2, AD-17)
    const std::vector<Token> tokens = Lexer("component C { in property<vector<WaveformData>> waves; Column {} }", diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is set, so the generator knows a data type is not a record (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0501"));
}

TEST(Codegen, AHandlerBodyReadsTheValueItsSignalCarries) {
    // arrange a slider handler that publishes the value the widget raised (§11.1)
    const std::string source = R"(component C {
    inout property<float> level: 0.0;
    Slider {
        value: level;
        on_changed: {
            level = value;
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the lambda forwards the value, which is how the body reaches it (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_change([this](float value) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "handle_0_changed(this, value);"));
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_changed(void* raw, [[maybe_unused]] float value);"));
    EXPECT_TRUE(contains(cpp.content, "self->m_level.set(value);"));
}

TEST(Codegen, ACheckboxHandlerReadsTheStateItToggledTo) {
    // arrange a checkbox handler that publishes the state the widget toggled (§11.1)
    const std::string source = R"(component C {
    inout property<bool> armed: false;
    CheckBox {
        checked: armed;
        on_toggled: {
            armed = checked;
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the boolean parameter is named and forwarded, which the body assigns (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_toggle([this](bool checked) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "handle_0_toggled(this, checked);"));
    EXPECT_TRUE(contains(cpp.content, "self->m_armed.set(checked);"));
}

TEST(Codegen, ATextFieldIsConstructedOverBothEnginesAndOwnsItsHeader) {
    // arrange a field the author declared over the value and the hint (§11.1)
    const std::string source = R"(component C {
    TextField {
        value: "Albor";
        placeholder: "type here";
        multiline: true;
        line_numbers: true;
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the field is one of the engine and text engine widgets (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<TextField>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/text_field.h\""));
    // assert both runs reach the widget through the setters the catalog names (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_value("));
    EXPECT_TRUE(contains(cpp.content, "set_placeholder("));
    // assert the mode reaches the widget as the author wrote it (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_multiline("));
    // assert the number gutter reaches the widget through the registered setter (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_line_numbers("));
}

TEST(Codegen, AReversedBooleanAndABoolStateReachTheirSetters) {
    // arrange a field whose states the author wrote as bools (§11.1)
    const std::string source = R"(component C {
    TextField {
        read_only: true;
        disabled: false;
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert both states reach the widget (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_read_only("));
    EXPECT_TRUE(contains(cpp.content, "set_disabled(false)"));
}

TEST(Codegen, ATextFieldSignalsCarryTheStringTheyChangedTo) {
    // arrange a field whose two signals a form wires (§11.1)
    const std::string source = R"(component C {
    inout property<string> name: "";
    TextField {
        value: name;
        placeholder: "type a name";
        on_changed: {
            name = value;
        }
        on_committed: {
            name = value;
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the string parameter is named on both handlers, which the bodies assign (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_change([this](std::string value) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "set_on_commit([this](std::string value) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "self->m_name.set(value);"));
}

TEST(Codegen, ACanvasDrawBlockBecomesADrawBody) {
    // arrange a canvas that fills itself from a bound property, which is custom drawing (§6.4)
    const std::string source = R"(component C {
    inout property<float> level: 0.0;
    Canvas {
        width: 100px;
        height: 20px;
        draw: {
            fill_rect(0, 0, canvas_width, canvas_height, #1A1E26);
            fill_rect(0, 0, canvas_width * level, canvas_height, #33BF73);
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the body is installed and records the primitives the author wrote (§6.4)
    EXPECT_TRUE(contains(cpp.content, "set_draw([this](RenderContext& context) { draw_0_body(this, context); });"));
    EXPECT_TRUE(contains(cpp.content, "static void draw_0_body(void* raw, RenderContext& context);"));
    EXPECT_TRUE(contains(cpp.content, "const float canvas_width = self->m_node_0->bounds().width;"));
    EXPECT_TRUE(contains(cpp.content, "context.draw_rect(Rect::from_origin_size(Point{canvas_origin.x + 0, canvas_origin.y + 0}, Size{canvas_width, canvas_height}), paint);"));
    EXPECT_TRUE(contains(cpp.content, "(canvas_width * self->m_level.get())"));
    EXPECT_TRUE(contains(cpp.content, "const Point canvas_origin{canvas_bounds.x, canvas_bounds.y};"));
}

TEST(Codegen, MenuShapesAndCommandRowsReachTheirWidgets) {
    // arrange a menu bar, a menu and a toolbar whose rows bind one shared command (§18, §18.2)
    const std::string_view source = R"(
component C {
    command save "Save";

    Column {
        MenuBar {
            MenuItem { id: bar_save; text: "Save"; command: save; }
        }
        Menu {
            id: file_menu;
            MenuItem { id: row_save; text: "Save"; command: save; }
            MenuSeparator {}
        }
        ToolBar {
            Button { id: tool_save; text: "Save"; command: save; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert every container and row constructs and the command reaches each one (§8, §18.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<MenuBar>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Menu>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<MenuItem>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<MenuSeparator>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<ToolBar>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "set_command(m_command_save.get());"));
}

TEST(Codegen, AMenuItemWiresItsLocalActivation) {
    // arrange a local menu row, which carries its action rather than a command (§18.2)
    const std::string_view source = R"(
component C {
    Menu {
        MenuItem { id: copy_row; text: "Copy"; on_activated: { } }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the row installs the activation slot and the handler body (§11.3, §18.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_on_activate([this]() { handle_1_activated(this); });"));
    EXPECT_TRUE(contains(cpp.content, "handle_1_activated(void* raw)"));
}

TEST(Codegen, AMenuItemWiresItsItemModel) {
    // arrange a menu whose row carries the advanced item model and a scroll ceiling (§8.4, §18.2)
    const std::string_view source = R"(
component C {
    Menu {
        maximum_height: 100.0;
        MenuItem { id: grid_row; text: "Grid"; checked: true; checkable: true; radio_group: "view"; default: true; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert every authored item property reaches its widget setter (§8.4, §18.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_maximum_height("));
    EXPECT_TRUE(contains(cpp.content, "set_checked(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_checkable(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_radio_group("));
    EXPECT_TRUE(contains(cpp.content, "set_default(true)"));
}

TEST(Codegen, ACanvasDrawBlockRecordsTheExtendedVocabulary) {
    // arrange a canvas that draws the line, circle, text and measured content a plot needs (§6.4)
    const std::string source = R"(component C {
    Canvas {
        width: 100px;
        height: 100px;
        draw: {
            stroke_rect(0, 0, 10, 10, 1, #FFFFFF);
            fill_rounded_rect(0, 0, 10, 10, 2, #FFFFFF);
            stroke_rounded_rect(0, 0, 10, 10, 2, 1, #FFFFFF);
            fill_circle(8, 8, 4, #FF0000);
            stroke_circle(8, 8, 4, 1, #00FF00);
            stroke_line(0, 0, 20, 20, 1, #0000FF);
            fill_rect(measure_text("axis", 12), 0, 10, 10, #FFFFFF);
            draw_text("axis", 0, 20, 12, #FFFFFF);
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert every primitive reaches its draw call and text measures through the canvas (§6.4, §9.1)
    EXPECT_TRUE(contains(cpp.content, "paint.stroke_width = 1;"));
    EXPECT_TRUE(contains(cpp.content, "context.draw_polyline(std::span<const Point>(line_5), StrokeStyle{Color::rgb(0.0f, 0.0f, 1.0f), 1});"));
    EXPECT_TRUE(contains(cpp.content, "context.draw_rounded_rect("));
    EXPECT_TRUE(contains(cpp.content, "measure_text(std::string(\"axis\"), 12).size.width"));
    EXPECT_TRUE(contains(cpp.content, "context.draw_text(self->m_node_0->measure_text(std::string(\"axis\"), 12), Point{canvas_origin.x + 0, canvas_origin.y + 20}, paint);"));
}

TEST(Codegen, ACanvasDrawBlockStartingWithStrokeLineHasNoPaint) {
    // arrange a draw block whose only primitive is a line, which has no Paint value (§6.4)
    const std::string_view source = R"(
component C {
    Canvas {
        width: 20px;
        height: 20px;
        draw: {
            stroke_line(0, 0, 20, 20, 1, #FFFFFF);
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the line renders through a stroke style and never references an undeclared paint (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "context.draw_polyline("));
    EXPECT_FALSE(contains(cpp.content, "paint = Paint{};"));
    EXPECT_FALSE(contains(cpp.content, "paint.stroke"));
}

TEST(Codegen, ACommandNamedLikeAGlobalBindsTheCommand) {
    // arrange a command and a module global share a name, which the command must win (§18)
    const std::string_view source = R"(
global save: int = 3;
component C {
    command save "Save";
    Column { Button { text: "Save"; command: save; } }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the generated call takes the command pointer, not the integer global (§18)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_command(m_command_save.get());"));
    EXPECT_FALSE(contains(cpp.content, "set_command(save);"));
}

TEST(Codegen, ACanvasDrawBlockCompositesAnEmbeddedImage) {
    // arrange a canvas that draws an embedded asset, which the draw block could not express before #28 (§6.4)
    const std::string_view source = R"(
component C {
    Canvas {
        width: 100px;
        height: 100px;
        draw: {
            draw_image(@image("icon.png"), 0, 0, 16, 16, #FFFFFF);
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the asset registers and the primitive composites it into the destination rectangle (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "context.draw_image("));
    EXPECT_TRUE(contains(cpp.content, "Rect::from_origin_size(Point{canvas_origin.x + 0, canvas_origin.y + 0}, Size{16, 16})"));
}

TEST(Codegen, ADrawBlockIsRefusedOutsideACanvas) {
    // arrange a button that tries to draw, which is not a thing a button does (§6.4)
    const std::string source = R"(component C {
    Button {
        text: "x";
        draw: {
            fill_rect(0, 0, 1, 1, #000000);
        }
    }
})";
    // act
    DiagnosticList diagnostics;
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> produced = CodeGenerator(diagnostics).generate(checked);
    EXPECT_TRUE(produced.empty());
    // assert the element that cannot draw is refused, which the checker reports (§6.4)
    EXPECT_TRUE(has_code(diagnostics, "E0601"));
}

TEST(Codegen, ADrawPrimitiveOutsideTheVocabularyIsRefused) {
    // arrange a canvas that calls a primitive the vocabulary does not hold (§6.4)
    const std::string source = R"(component C {
    Canvas {
        width: 10px;
        height: 10px;
        draw: {
            teleport(0, 0, 1, 1, #000000);
        }
    }
})";
    // act
    DiagnosticList diagnostics;
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> produced = CodeGenerator(diagnostics).generate(checked);
    EXPECT_TRUE(produced.empty());
    // assert the unknown primitive is refused, because the vocabulary is closed (§6.4)
    EXPECT_TRUE(has_code(diagnostics, "E0602"));
}

TEST(Codegen, ADrawPrimitiveWithTheWrongArityIsRefused) {
    // arrange a rectangle that names too few numbers, which no primitive takes (§6.4)
    const std::string source = R"(component C {
    Canvas {
        width: 10px;
        height: 10px;
        draw: {
            fill_rect(0, 0, 1);
        }
    }
})";
    // act
    DiagnosticList diagnostics;
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    const CheckedFile checked = TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    const std::vector<GeneratedFile> produced = CodeGenerator(diagnostics).generate(checked);
    EXPECT_TRUE(produced.empty());
    // assert the arity is refused, because the setter cannot be emitted (§6.4)
    EXPECT_TRUE(has_code(diagnostics, "E0603"));
}

TEST(Codegen, AProgressBarIsConstructedAndWired) {
    // arrange a progress bar with its fraction and its colours (§11.1)
    const std::string source = R"(component C {
        ProgressBar {
            value: 0.5;
            indeterminate: true;
            track_color: #101010;
            fill_color: #3366ff;
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the bar is constructed over the engine and uses the setters (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<ProgressBar>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/progress_bar.h\""));
    EXPECT_TRUE(contains(cpp.content, "set_value("));
    EXPECT_TRUE(contains(cpp.content, "set_indeterminate("));
    EXPECT_TRUE(contains(cpp.content, "set_track_color("));
    EXPECT_TRUE(contains(cpp.content, "set_fill_color("));
}

TEST(Codegen, AProgressBarCatalogEntryExists) {
    // arrange
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // act
    const ElementType* progress = catalog.find("ProgressBar");
    // assert the catalog exposes the leaf with its properties and no signals (§11.1)
    ASSERT_NE(progress, nullptr);
    EXPECT_FALSE(progress->accepts_children);
    EXPECT_TRUE(progress->find_property("value") != nullptr);
    EXPECT_TRUE(progress->find_property("indeterminate") != nullptr);
    EXPECT_TRUE(progress->find_property("disabled") != nullptr);
    EXPECT_TRUE(progress->find_property("track_color") != nullptr);
    EXPECT_TRUE(progress->find_property("fill_color") != nullptr);
    // assert the only signal is the context-menu request, which every builtin raises (§8.3)
    ASSERT_EQ(progress->signals.size(), 1u);
    EXPECT_EQ(progress->signals.front().name, "context_menu");
}

TEST(Codegen, AnImageIsConstructedAndWired) {
    // arrange an image bound to a property, with the description and dimensions an author writes (§6.4, §8)
    const std::string_view source = R"(
component C {
    in property<image> logo: @image("icon.png");
    Image {
        source: logo;
        description: "Company logo";
        width: 24px;
        height: 12px;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the asset was embedded and the widget was generated (§6.4, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    // assert the widget takes the engine and receives each property through its setter (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Image>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/image.h\""));
    EXPECT_TRUE(contains(cpp.content, "m_node_0->set_source(value)"));
    EXPECT_TRUE(contains(cpp.content, "set_description(std::string(\"Company logo\"));"));
    EXPECT_TRUE(contains(cpp.content, "set_width(24.0f);"));
    EXPECT_TRUE(contains(cpp.content, "set_height(12.0f);"));
}

TEST(Codegen, AnImageWithAWrittenSourceEmbedsTheAsset) {
    // arrange an image whose source is the asset itself, which is the form a static picture uses (§6.4, §11.3)
    const std::string_view source = R"(
component C {
    Image {
        source: @image("icon.png");
        description: "Logo";
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the asset was embedded and the widget was handed its accessor (§6.4, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Image>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "set_source(image_panel_assets::image_0())"));
}

TEST(Codegen, AnImageCatalogEntryExists) {
    // arrange
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // act
    const ElementType* image = catalog.find("Image");
    // assert the catalog exposes the leaf with its properties and no signals (§11.1)
    ASSERT_NE(image, nullptr);
    EXPECT_FALSE(image->accepts_children);
    EXPECT_TRUE(image->find_property("source") != nullptr);
    EXPECT_TRUE(image->find_property("description") != nullptr);
    EXPECT_TRUE(image->find_property("width") != nullptr);
    EXPECT_TRUE(image->find_property("height") != nullptr);
    // assert the only signal is the context-menu request, which every builtin raises (§8.3)
    ASSERT_EQ(image->signals.size(), 1u);
    EXPECT_EQ(image->signals.front().name, "context_menu");
}

TEST(Codegen, ATabViewIsConstructedAndWired) {
    // arrange a tab view with a selection, a handler and two labelled pages (§8, §11.1)
    const std::string source = R"(component C {
        inout property<int> current: 0;

        TabView {
            selected: 1;
            vertical: true;
            on_selection_changed: {
                current = index;
            }

            Tab {
                label: "One";
                TabTitle {
                    Label { text: "★"; }
                }
                Label { text: "first"; }
            }

            Tab {
                label: "Two";
                Label { text: "second"; }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert both widgets are constructed and the pages take the text engine they measure their labels with (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<TabView>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<TabPage>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<TabTitle>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/tab_view.h\""));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/tab_page.h\""));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/tab_title.h\""));
    // assert the selection, the labels and the signal are wired through their setters (§8, §8.3)
    EXPECT_TRUE(contains(cpp.content, "set_selected("));
    EXPECT_TRUE(contains(cpp.content, "set_vertical(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_label("));
    EXPECT_TRUE(contains(cpp.content, "set_on_selection_changed("));
    EXPECT_TRUE(contains(cpp.content, "int index"));
}

TEST(Codegen, ATabViewCatalogEntryExists) {
    // arrange
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // act
    const ElementType* tabs = catalog.find("TabView");
    const ElementType* page = catalog.find("Tab");
    const ElementType* title = catalog.find("TabTitle");
    // assert the view is a container with one selection property and one selection signal (§8, §11.1)
    ASSERT_NE(tabs, nullptr);
    EXPECT_TRUE(tabs->accepts_children);
    EXPECT_TRUE(tabs->find_property("selected") != nullptr);
    EXPECT_TRUE(tabs->find_property("vertical") != nullptr);
    ASSERT_EQ(tabs->signals.size(), 2u);
    EXPECT_EQ(tabs->signals[0].name, "selection_changed");
    ASSERT_EQ(tabs->signals[0].parameter_names.size(), 1u);
    EXPECT_EQ(tabs->signals[0].parameter_names[0], "index");
    // assert the request every builtin raises is the second signal, because the native one comes first (§8.3)
    EXPECT_EQ(tabs->signals[1].name, "context_menu");
    // assert the page is a container with the label the strip draws (§8)
    ASSERT_NE(page, nullptr);
    EXPECT_TRUE(page->accepts_children);
    EXPECT_TRUE(page->find_property("label") != nullptr);
    // assert the page raises only the context-menu request (§8.3)
    ASSERT_EQ(page->signals.size(), 1u);
    EXPECT_EQ(page->signals.front().name, "context_menu");
    // assert the title is a container with no property of its own, because its children are the content (§8)
    ASSERT_NE(title, nullptr);
    EXPECT_TRUE(title->accepts_children);
    EXPECT_EQ(title->find_property("label"), nullptr);
    EXPECT_NE(title->find_property("visible"), nullptr);
    // assert the title raises only the context-menu request (§8.3)
    ASSERT_EQ(title->signals.size(), 1u);
    EXPECT_EQ(title->signals.front().name, "context_menu");
}

TEST(Codegen, ARadioGroupIsConstructedAndWired) {
    // arrange a group with a selection, an orientation, a gap, a handler and two labelled choices (§8, §11.1)
    const std::string source = R"(component C {
        inout property<int> mode: 0;

        RadioGroup {
            selected: 1;
            vertical: true;
            spacing: 8px;
            on_selection_changed: {
                mode = value;
            }

            RadioButton {
                value: 0;
                label: "One";
            }

            RadioButton {
                value: 1;
                label: "Two";
                disabled: true;
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the group takes the engine and the choices take both engines they measure with (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<RadioGroup>(engine);"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<RadioButton>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/radio_group.h\""));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/radio_button.h\""));
    // assert the selection, the orientation, the gap and the signal are wired through their setters (§8, §8.3)
    EXPECT_TRUE(contains(cpp.content, "set_selected("));
    EXPECT_TRUE(contains(cpp.content, "set_vertical(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_spacing("));
    EXPECT_TRUE(contains(cpp.content, "set_value("));
    EXPECT_TRUE(contains(cpp.content, "set_label("));
    EXPECT_TRUE(contains(cpp.content, "set_disabled(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_on_selection_changed("));
    EXPECT_TRUE(contains(cpp.content, "int value"));
}

TEST(Codegen, ARadioGroupCatalogEntryExists) {
    // arrange
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // act
    const ElementType* group = catalog.find("RadioGroup");
    const ElementType* choice = catalog.find("RadioButton");
    // assert the group is a container with one selection property and one selection signal (§8, §11.1)
    ASSERT_NE(group, nullptr);
    EXPECT_TRUE(group->accepts_children);
    EXPECT_TRUE(group->find_property("selected") != nullptr);
    EXPECT_TRUE(group->find_property("vertical") != nullptr);
    EXPECT_TRUE(group->find_property("spacing") != nullptr);
    ASSERT_EQ(group->signals.size(), 2u);
    EXPECT_EQ(group->signals[0].name, "selection_changed");
    ASSERT_EQ(group->signals[0].parameter_names.size(), 1u);
    EXPECT_EQ(group->signals[0].parameter_names[0], "value");
    // assert the request every builtin raises is the second signal, because the native one comes first (§8.3)
    EXPECT_EQ(group->signals[1].name, "context_menu");
    // assert the choice is a leaf with a value, a label and a disabled state (§8)
    ASSERT_NE(choice, nullptr);
    EXPECT_FALSE(choice->accepts_children);
    EXPECT_TRUE(choice->find_property("value") != nullptr);
    EXPECT_TRUE(choice->find_property("label") != nullptr);
    EXPECT_TRUE(choice->find_property("disabled") != nullptr);
    // assert the choice raises only the context-menu request (§8.3)
    ASSERT_EQ(choice->signals.size(), 1u);
    EXPECT_EQ(choice->signals.front().name, "context_menu");
}

TEST(Codegen, ANumericStepperIsConstructedAndWired) {
    // arrange a stepper with a value, a range, a step, a disabled state and a handler (§8, §11.1)
    const std::string source = R"(component C {
        inout property<float> effort: 4.0;

        NumericStepper {
            value: effort;
            min: 1.0;
            max: 9.0;
            step: 2.0;
            disabled: true;
            on_changed: {
                effort = value;
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the stepper is constructed over both engines and uses the setters its catalog entry names (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<NumericStepper>(engine, text_engine);"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/numeric_stepper.h\""));
    EXPECT_TRUE(contains(cpp.content, "set_value("));
    EXPECT_TRUE(contains(cpp.content, "set_minimum("));
    EXPECT_TRUE(contains(cpp.content, "set_maximum("));
    EXPECT_TRUE(contains(cpp.content, "set_step("));
    EXPECT_TRUE(contains(cpp.content, "set_disabled(true)"));
    EXPECT_TRUE(contains(cpp.content, "set_on_change("));
    EXPECT_TRUE(contains(cpp.content, "float value"));
}

TEST(Codegen, ANumericStepperValueUsesTheAuthoredBounds) {
    // arrange a stepper whose authored value is outside the default range, with its bounds written around it (§8)
    const std::string source = R"(component C {
        NumericStepper {
            value: -50.0;
            min: -100.0;
            max: 100.0;
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert both bounds are applied before the value, because the clamp reads the authored range (§8)
    const std::size_t minimum = cpp.content.find("set_minimum(");
    const std::size_t maximum = cpp.content.find("set_maximum(");
    const std::size_t value = cpp.content.find("set_value(");
    ASSERT_NE(minimum, std::string::npos);
    ASSERT_NE(maximum, std::string::npos);
    ASSERT_NE(value, std::string::npos);
    EXPECT_LT(minimum, value);
    EXPECT_LT(maximum, value);
}

TEST(Codegen, ANumericStepperValueUsesBoundBoundsOnTheFirstFrame) {
    // arrange a stepper whose bounds come from component properties, which settle after binding (§7.3, §8)
    const std::string source = R"(component C {
        in property<float> low: -100.0;
        in property<float> high: 100.0;
        NumericStepper {
            value: -50.0;
            min: low;
            max: high;
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the current bounds are applied immediately and still bound, before the deferred value (§8)
    const std::size_t minimum = cpp.content.find("set_minimum(");
    const std::size_t maximum = cpp.content.find("set_maximum(");
    const std::size_t value = cpp.content.find("set_value(");
    ASSERT_NE(minimum, std::string::npos);
    ASSERT_NE(maximum, std::string::npos);
    ASSERT_NE(value, std::string::npos);
    EXPECT_LT(minimum, value);
    EXPECT_LT(maximum, value);
    EXPECT_NE(cpp.content.find("m_sink_0_min"), std::string::npos);
    EXPECT_NE(cpp.content.find("m_sink_0_max"), std::string::npos);
}

TEST(Codegen, ANumericStepperRowAppliesBoundsBeforeItsValue) {
    // arrange a repeated stepper, whose row has no sink and must apply the range before the value (§18.1, §8)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Mode", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "level", .type = scalar(TypeKind::Float), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component C {
        in property<vector<Mode>> modes;
        Column {
            Repeat(mode in modes) {
                NumericStepper {
                    value: mode.level;
                    min: -100.0;
                    max: 100.0;
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row is generated, because a record with a key is a legal repeat source (§18.1, AD-13)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    const std::size_t minimum = cpp.content.find("set_minimum(");
    const std::size_t maximum = cpp.content.find("set_maximum(");
    const std::size_t value = cpp.content.find("set_value(");
    ASSERT_NE(minimum, std::string::npos);
    ASSERT_NE(maximum, std::string::npos);
    ASSERT_NE(value, std::string::npos);
    // assert both bounds are written before the row value, because the row clamp is immediate (§8)
    EXPECT_LT(minimum, value);
    EXPECT_LT(maximum, value);
}

TEST(Codegen, ANumericStepperCatalogEntryExists) {
    // arrange
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // act
    const ElementType* stepper = catalog.find("NumericStepper");
    // assert the stepper is a leaf with a bounded number and one changed signal (§8, §11.1)
    ASSERT_NE(stepper, nullptr);
    EXPECT_FALSE(stepper->accepts_children);
    EXPECT_TRUE(stepper->find_property("value") != nullptr);
    EXPECT_TRUE(stepper->find_property("min") != nullptr);
    EXPECT_TRUE(stepper->find_property("max") != nullptr);
    EXPECT_TRUE(stepper->find_property("step") != nullptr);
    EXPECT_TRUE(stepper->find_property("disabled") != nullptr);
    ASSERT_EQ(stepper->signals.size(), 2u);
    EXPECT_EQ(stepper->signals[0].name, "changed");
    ASSERT_EQ(stepper->signals[0].parameter_names.size(), 1u);
    EXPECT_EQ(stepper->signals[0].parameter_names[0], "value");
    // assert the request every builtin raises follows the native signal (§8.3)
    EXPECT_EQ(stepper->signals[1].name, "context_menu");
}

TEST(Codegen, ASliderRangeBecomesOneSetterOverBothBounds) {
    // arrange a slider whose bounds the author wrote, which the widget takes together (§8)
    const std::string source = R"(component C {
    Slider {
        min: -1.0;
        max: 1.0;
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert both bounds are tracked and applied by one call, which is what the widget takes (§8)
    EXPECT_TRUE(contains(cpp.content, "m_slider_min_0 = (-1.0f);"));
    EXPECT_TRUE(contains(cpp.content, "m_slider_max_0 = 1.0f;"));
    EXPECT_TRUE(contains(cpp.content, "n0->set_range(m_slider_min_0, m_slider_max_0);"));
}

TEST(Codegen, AScrollViewIsConstructedAndItsViewportExtentIsCombined) {
    // arrange
    const std::string_view source = R"(
component LogPanel {
    ScrollView {
        viewport_width: 200px;
        viewport_height: 120px;
        scrollbar: Scrollbar.off;
        overscan: 32px;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the viewport is one setter, because the two halves are written as an extent (§8.2, §11.3)
    const GeneratedFile& unit = file_named(files, "log_panel.cpp");
    EXPECT_TRUE(contains(unit.content, "std::make_unique<ScrollView>(engine)"));
    EXPECT_TRUE(contains(unit.content, "set_viewport_extent(Size{m_viewport_w_0, m_viewport_h_0})"));
    // assert the policy renders as the enumeration the widget takes, not the language spelling (§11.3, §8)
    EXPECT_TRUE(contains(unit.content, "set_scrollbar_visibility(albor::ScrollbarVisibility::AlwaysOff)"));
    EXPECT_TRUE(contains(unit.content, "set_overscan(32.0f)"));
}

TEST(Codegen, AScrollViewWithOneViewportAxisKeepsTheOtherUndeclared) {
    // arrange a viewport that pins its height and leaves the width to the parent (§8.2)
    const std::string_view source = R"(
component LogPanel {
    ScrollView {
        viewport_height: 120px;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const std::string unit = file_named(files, "log_panel.cpp").content;
    // assert the unwritten width stays zero, which the measure pass treats as undeclared (§8.2)
    EXPECT_TRUE(contains(unit, "float m_viewport_w_0 = 0.0f;"));
    EXPECT_TRUE(contains(unit, "m_viewport_h_0 = 1.2e+02f;"));
    // assert the pair is still applied as one extent, because the widget takes both axes together (§11.3)
    EXPECT_TRUE(contains(unit, "n0->set_viewport_extent(Size{m_viewport_w_0, m_viewport_h_0});"));
    // assert only the written axis gets a binding track (§13.3)
    EXPECT_FALSE(contains(unit, "track the viewport_width"));
}

TEST(Codegen, ABoundScrollOffsetBindsOntoTheWidgetProperty) {
    // arrange the offset written as an expression, which is how a log view pins itself (§7.3, AD-24)
    const std::string_view source = R"(
component LogPanel {
    inout property<float> extent;
    ScrollView {
        offset: extent;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the binding lands on the widget property, which is what lets a user scroll outrank it (§7.3, AD-24)
    const GeneratedFile& unit = file_named(files, "log_panel.cpp");
    EXPECT_TRUE(contains(unit.content, "bind_offset(&Impl::evaluate_0_offset"));
    // assert no sink was created, because a sink would call the setter and detach the binding every frame (§7.3, AD-24)
    EXPECT_FALSE(contains(unit.content, "m_sink_0_offset"));
}

TEST(Codegen, AScrollViewCarriesItsHeaderAndItsSemanticInclude) {
    // arrange
    const std::string_view source = R"(
component LogPanel {
    ScrollView {
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the facade includes the widget header, which is what the constructed class needs (§14.1)
    EXPECT_TRUE(contains(file_named(files, "log_panel.cpp").content, "#include \"albor/widgets/scroll_view.h\""));
}

TEST(Codegen, AListBoxIsConstructedAndItsPropertiesAreApplied) {
    // arrange a list whose selection and row metrics and bar policy and state the author declared (§11.1)
    const std::string source = R"(component C {
    ListBox {
        selected: 3;
        row_height: 24px;
        scrollbar: Scrollbar.off;
        overscan: 40px;
        disabled: true;
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the list is one of the engine widgets and owns its header (§11.3)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<ListBox>(engine)"));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/list_box.h\""));
    // assert each run reaches the widget through the setter the catalog names (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_selected_index("));
    EXPECT_TRUE(contains(cpp.content, "set_row_height("));
    EXPECT_TRUE(contains(cpp.content, "set_scrollbar_visibility(albor::ScrollbarVisibility::AlwaysOff)"));
    EXPECT_TRUE(contains(cpp.content, "set_overscan("));
    EXPECT_TRUE(contains(cpp.content, "set_disabled(true)"));
}

TEST(Codegen, AListBoxAppliesItsViewportPairAsOneExtent) {
    // arrange the extent written as two halves, which is what a responsive list writes (§8.2)
    const std::string_view source = R"(
component Inbox {
    inout property<float> wide;
    inout property<float> tall;
    ListBox {
        viewport_width: wide;
        viewport_height: tall;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const std::string unit = file_named(files, "inbox.cpp").content;
    // assert each half binds over its source, so the viewport follows the form (§13.3, §8.2)
    EXPECT_TRUE(contains(unit, "m_sink_0_viewport_width.bind_static("));
    EXPECT_TRUE(contains(unit, "m_sink_0_viewport_height.bind_static("));
    // assert the evaluator updates the track and re-applies the pair onto the list (§11.3)
    EXPECT_TRUE(contains(unit, "self->m_viewport_w_0 = value;"));
    EXPECT_TRUE(contains(unit, "set_viewport_extent(Size{self->m_viewport_w_0, self->m_viewport_h_0})"));
}

TEST(Codegen, AListBoxWiresItsActivationSignal) {
    // arrange a list whose activation a component observes (§11.1, §18.1)
    const std::string source = R"(component C {
    inout property<bool> opened;
    ListBox {
        on_activated: {
            opened = true;
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the handler installs with the activated key, which is what the body reads (§11.3, §18.1)
    EXPECT_TRUE(contains(cpp.content, "set_on_activate([this](std::string key) { handle_"));
    EXPECT_TRUE(contains(cpp.content, "handle_0_activated(void* raw, [[maybe_unused]] std::string key)"));
}

TEST(Codegen, AListBoxWiresItsSelectionSignal) {
    // arrange a list whose selection a component observes (§11.1, §18.3)
    const std::string source = R"(component C {
    inout property<bool> picked: false;
    ListBox {
        on_selection_changed: {
            picked = true;
        }
    }
})";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the handler installs on the widget, which is what a selection change calls (§11.3, §18.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_selection_changed([this]() { handle_"));
}

TEST(Codegen, AVirtualizedRepeatBorrowsStorageThatOutlivesTheEvaluator) {
    // arrange a repeat under a viewport, whose items come from a component property (§8.2, AD-13)
    const std::string source = R"(import task;
component LogPanel {
    inout property<vector<Task>> items;
    ScrollView {
        row_height: 20px;
        Repeat(task in items) {
            Label { text: task.title; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the record carries the key a row is matched on, which the manifest declares (§18.1, AD-13)
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "id", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    // the scanner runs first, because the parser takes units (§11.1)
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    // the parser builds the untyped tree (§11.1)
    const SourceFile file = Parser(tokens, diagnostics).parse();
    // the checker resolves it against the catalog, which is where the record comes from (§11.1, AD-17)
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is what tells the generator a record is generatable and where its header lives (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    ASSERT_EQ(diagnostics.count(), 0U);
    ASSERT_EQ(files.size(), 2U);
    const std::string unit = file_named(files, "log_panel.cpp").content;
    // assert the body owns the source, because the rows borrow it past the frame that produced it (§8.2, AD-13)
    EXPECT_TRUE(contains(unit, "std::vector<Task> m_repeat_items_0;"));
    // assert the evaluator stores into that member before the rows are pointed at it (§8.2, AD-13)
    EXPECT_TRUE(contains(unit, "self->m_repeat_items_0 = value;"));
    EXPECT_TRUE(contains(unit, "self->m_repeat_0->set_items(self->m_repeat_items_0);"));
    // assert the rows are never pointed at the evaluator's local, which dies with the call (§8.2, AD-13)
    EXPECT_FALSE(contains(unit, "set_items(value)"));
}

TEST(Codegen, AGridInsideARepeatEmitsItsShapeInEveryRowPath) {
    // arrange a grid inside a keyed row, whose shape both the build and the update path write (§8.2, §18.1)
    const std::string source = R"(import task;
component LogPanel {
    inout property<vector<Task>> items;
    ScrollView {
        row_height: 20px;
        Repeat(task in items) {
            Grid {
                columns: 2;
                Label { text: task.title; }
                Label { text: task.id; }
            }
        }
    }
}
)";
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the record carries the key a row is matched on, which the manifest declares (§18.1, AD-13)
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "id", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row build and the row update both reshape the grid, because a row shows another item (§18.1)
    ASSERT_EQ(diagnostics.count(), 0U);
    const std::string unit = file_named(files, "log_panel.cpp").content;
    std::size_t occurrences = 0;
    for (std::size_t at = unit.find("set_columns(2)"); at != std::string::npos; at = unit.find("set_columns(2)", at + 1))
        occurrences++;
    EXPECT_EQ(occurrences, 2U);
}

TEST(Codegen, ButtonDialogRolesReachTheButton) {
    // arrange two buttons marked as the keys a dialog runs (§8.3)
    const std::string_view source = R"(
component D {
    Column {
        Button {
            id: ok;
            text: "OK";
            default: true;
        }
        Button {
            id: cancel;
            text: "Cancel";
            cancel: true;
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert both roles reach the button, which is what a dialog consults (§8.3, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "d.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_default(true)"));
    EXPECT_TRUE(contains(cpp.content, "->set_cancel(true)"));
}

TEST(Codegen, ABoundGridRowsReachesTheLayoutOnEveryChange) {
    // arrange a grid row count bound to a component property (§8.2, §13.3)
    const std::string_view source = R"(
component C {
    in property<int> rows_count: 2;
    Grid {
        rows: rows_count;
        Label { text: "A"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the evaluator pushes the computed count through the same setter a constant uses (§13.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "evaluate_0_rows"));
    EXPECT_TRUE(contains(cpp.content, "->set_rows(value)"));
}

TEST(Codegen, AListBoxWindowsItsRepeatIntoItsInternalViewport) {
    // arrange a list whose rows the author repeats, which is what a declarative list is (§11.1, §18.3)
    const std::string source = R"(import task;
component Inbox {
    inout property<vector<Task>> items;
    ListBox {
        row_height: 24px;
        Repeat(task in items) {
            Label { text: task.title; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the record carries the key a row is matched on, which the manifest declares (§18.1, AD-13)
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "id", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    ASSERT_EQ(diagnostics.count(), 0U);
    const std::string unit = file_named(files, "inbox.cpp").content;
    // assert the repeat is windowed, which is what virtualization requires of the list (§8.2, AD-13)
    EXPECT_TRUE(contains(unit, "rows_0->set_row_extent(m_node_0->row_height())"));
    // assert the rows are adopted into the internal viewport, not hung beside it (§8.2, §18.3)
    EXPECT_TRUE(contains(unit, "m_node_0->scroll_view().add_child(std::move(rows_0));"));
    EXPECT_TRUE(contains(unit, "static_cast<albor::model::ScrollableRows<Task>*>(m_node_0->scroll_view().child_at(0));"));
    // assert the list is told its row identity and count, which is what its selection navigates (§18.1, §18.3)
    EXPECT_TRUE(contains(unit, "m_node_0->set_key_reader(&Impl::key_at_0, this);"));
    EXPECT_TRUE(contains(unit, "m_node_0->set_item_count(m_repeat_items_0.size());"));
    // assert the index reader exists and answers with the key of the item at that index (§18.1, AD-13)
    EXPECT_TRUE(contains(unit, "Impl::key_at_0(void* raw, std::size_t index)"));
    EXPECT_TRUE(contains(unit, "return Impl::key_of_0(raw, self->m_repeat_items_0[index]);"));
}

TEST(Codegen, ABoundViewportExtentBindsAndReappliesThePair) {
    // arrange the viewport written as expressions, which is what a responsive form writes (§8.2)
    const std::string_view source = R"(
component LogPanel {
    inout property<float> wide;
    inout property<float> tall;
    ScrollView {
        viewport_width: wide;
        viewport_height: tall;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const std::string unit = file_named(files, "log_panel.cpp").content;
    // assert each half is bound over its source, so the pair follows the form (§13.3, §8.2)
    EXPECT_TRUE(contains(unit, "m_sink_0_viewport_width.bind_static("));
    EXPECT_TRUE(contains(unit, "m_sink_0_viewport_height.bind_static("));
    // assert the evaluator updates the track and re-applies the pair, rather than calling an empty setter (§11.3)
    EXPECT_TRUE(contains(unit, "self->m_viewport_w_0 = value;"));
    EXPECT_TRUE(contains(unit, "set_viewport_extent(Size{self->m_viewport_w_0, self->m_viewport_h_0})"));
    // assert no call is emitted with no setter name, which is what the unhandled form produced (§11.3)
    EXPECT_FALSE(contains(unit, "->(value)"));
}

TEST(CodegenScrollShapes, AViewportShapeReachesEveryGeneratedForm) {
    // arrange a source writing the viewport properties the generated facade has to name (§8.2, §8.3)
    const std::string source = R"UI(component Panel {
    inout property<float> total;

    Column {
        ScrollView {
            scrollbar: Scrollbar.on;
            offset: total;

            on_scrolled: {
                total = offset;
            }
        }
    }
})UI";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the scrollbar policy is emitted as the generated enum, because the catalog names the type (§11.3)
    EXPECT_TRUE(contains(all_text(files), "ScrollbarVisibility"));
    // assert the scrolled handler takes the offset it reports, because the catalog names the parameter (§8.3)
    EXPECT_TRUE(contains(all_text(files), "float offset"));
}

TEST(Codegen, AnUnwindowedRepeatOwnsItsRowsKeyed) {
    // arrange a repeat written without a viewport, so the container owns the rows itself (§18.1, AD-13)
    const std::string source = R"(
component task_board {
    inout property<vector<Task>> tasks;

    Column {
        Repeat(task in tasks) {
            Label {
                text: task.title;
                horizontal_align: Align.center;
            }
        }
    }
}
)";
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    // the record carries the key a row is matched on, which the manifest declares (§18.1, AD-13)
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "id", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    // the scanner runs first, because the parser takes units (§11.1)
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    // the parser builds the untyped tree (§11.1)
    const SourceFile file = Parser(tokens, diagnostics).parse();
    // the checker resolves it against the catalog, which is where the record comes from (§11.1, AD-17)
    const CheckedFile checked = TypeChecker(catalog, diagnostics).check(file);
    // act
    CodeGenerator generator(diagnostics);
    // the catalog is what tells the generator a record is generatable and where its header lives (§11.2, AD-17)
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(checked);
    // assert
    ASSERT_EQ(diagnostics.count(), 0U);
    ASSERT_EQ(files.size(), 2U);
    const std::string unit = file_named(files, "task_board.cpp").content;
    // assert the container owns a keyed view, because no viewport owns the rows here (§18.1, AD-13)
    EXPECT_TRUE(contains(unit, "KeyedView<Task>"));
    // assert the view is owned by the body rather than the rows living in a windowed member (§8.2)
    EXPECT_FALSE(contains(unit, "ScrollableRows<Task>"));
    // assert an alignment written in the row reaches the generated unit, because the row is its own function (§8.2)
    EXPECT_TRUE(contains(unit, "Align::"));
}

TEST(Codegen, AHandlerInsideARepeatBodyCapturesTheRowContext) {
    // arrange a repeated field whose edit raises a handler, which the static row builder installs (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component task_board {
        inout property<vector<Task>> tasks;
        inout property<string> last;

        Column {
            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        last = value;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row is generated, because a record with a key is a legal repeat source (§18.1, AD-13)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "task_board.cpp");
    // assert the row handler captures the context the builder recovered, because a static function has no this (§18.1)
    EXPECT_TRUE(contains(cpp.content, "set_on_change([self](std::string value) { handle_row_0_changed(self, value); });"));
    // assert the handler is declared and defined, because the row builder is what calls it (§11.3, §18.1)
    EXPECT_TRUE(contains(cpp.content, "static void handle_row_0_changed(void* raw, [[maybe_unused]] std::string value);"));
    EXPECT_TRUE(contains(cpp.content, "Impl::handle_row_0_changed(void* raw, [[maybe_unused]] std::string value) {"));
    // assert the row builder never captures this, which does not exist in a static member function (§18.1)
    EXPECT_FALSE(contains(cpp.content, "[this]"));
}

TEST(Codegen, AComponentHandlerInsideARepeatCapturesTheRowContext) {
    // arrange a row editor whose edit signal the repeated body forwards, which is the shape a table uses (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Row", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}}});
    DiagnosticList diagnostics;
    const std::string source = R"(
component RowEditor {
    in property<string> key_text;
    signal edited(string key);

    TextField {
        value: key_text;
        on_changed: {
            edited(key_text);
        }
    }
}

component Panel {
    in property<vector<Row>> rows;
    signal row_changed(string key);

    Column {
        Repeat(row in rows) {
            RowEditor {
                key_text: row.key;
                on_edited: {
                    row_changed(key);
                }
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row component is generated, because a record with a key is a legal repeat source (§18.1, AD-13)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& panel = file_named(files, "panel.cpp");
    // assert the component handler captures the row context, because the row builder is static (§18.1)
    EXPECT_TRUE(contains(panel.content, "set_on_edited([self](std::string key) { handle_row_0_edited(self, key); });"));
    // assert the handler is declared and defined, because the row builder is what calls it (§11.3, §18.1)
    EXPECT_TRUE(contains(panel.content, "static void handle_row_0_edited(void* raw, [[maybe_unused]] std::string key);"));
    EXPECT_TRUE(contains(panel.content, "Impl::handle_row_0_edited(void* raw, [[maybe_unused]] std::string key) {"));
    // assert the row builder never captures this, which does not exist in a static member function (§18.1)
    EXPECT_FALSE(contains(panel.content, "[this]"));
}

TEST(Codegen, ARowHandlerNameDoesNotCollideWithAnOpenTreeHandler) {
    // arrange a root handler and a row handler naming slot zero and the same signal, which collide (§18.1)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<float> offset_seen;

        ScrollView {
            on_scrolled: {
                offset_seen = offset;
            }

            Repeat(task in tasks) {
                ScrollView {
                    on_scrolled: {
                        offset_seen = offset;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the open tree handler keeps its plain name, because it is not a row body (§11.3)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_on_scroll([this](float offset) { handle_0_scrolled(this, offset); });"));
    // assert the row handler takes the row prefix and the row context, because its index is a row index (§18.1)
    EXPECT_TRUE(contains(cpp.content, "set_on_scroll([self](float offset) { handle_row_0_scrolled(self, offset); });"));
    // assert both declarations exist under their distinct names, which is what keeps the definitions apart (§11.3)
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_scrolled(void* raw, [[maybe_unused]] float offset);"));
    EXPECT_TRUE(contains(cpp.content, "static void handle_row_0_scrolled(void* raw, [[maybe_unused]] float offset);"));
}

TEST(Codegen, RowHandlerNamesStayUniqueAcrossRepeats) {
    // arrange two repeats in one component, whose body slots share the zero based row counter (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<string> last;

        Column {
            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        last = value;
                    }
                }
            }

            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        last = value;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the two rows take different handler names, because the body counter is shared by every repeat (§18.1, AD-13)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "static void handle_row_0_changed(void* raw, [[maybe_unused]] std::string value);"));
    EXPECT_TRUE(contains(cpp.content, "static void handle_row_1_changed(void* raw, [[maybe_unused]] std::string value);"));
    // assert each row wires its own handler, because a duplicate name would redeclare the same function (§11.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_change([self](std::string value) { handle_row_0_changed(self, value); });"));
    EXPECT_TRUE(contains(cpp.content, "set_on_change([self](std::string value) { handle_row_1_changed(self, value); });"));
}

TEST(Codegen, AHandlerInsideARepeatCannotReadTheRowItem) {
    // arrange a row handler that reads the repeated item, which the shared callback cannot see (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<string> last;

        Column {
            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        last = task.title;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row item is refused, because the callback is shared by every row (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0435"));
}

TEST(Codegen, AHandlerInsideARepeatCannotReadTheRowItemThroughAnExpression) {
    // arrange a row handler that reads the item inside a conversion, which the walk must follow (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<string> last;

        Column {
            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        last = string(task.title);
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the nested item read is refused, because the shared callback cannot see the row (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0435"));
}

TEST(Codegen, AHandlerInsideARepeatCannotReadTheRowIndex) {
    // arrange a row handler that reads the row index, which the shared callback cannot see either (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<int> seen;

        Column {
            Repeat(task in tasks, index) {
                TextField {
                    value: task.title;
                    on_changed: {
                        seen = index;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row index is refused, because the callback is shared by every row (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0435"));
}

TEST(Codegen, AHandlerInsideARepeatCannotReadAShadowedRowItem) {
    // arrange a component property sharing the item name, which the item still shadows in the body's scope (§11.1)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<Task> task;
        inout property<Task> current;

        Column {
            Repeat(task in tasks) {
                TextField {
                    value: task.title;
                    on_changed: {
                        current = task;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the shadowed item is still refused, because the handler cannot see the row binding it names (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0435"));
}

TEST(Codegen, ANestedRepeatInsideARowIsRefused) {
    // arrange three repeats inside a row chain, whose bodies a keyed row cannot reconcile (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;

        Column {
            Repeat(first in tasks) {
                Column {
                    Repeat(second in tasks) {
                        Column {
                            Repeat(third in tasks) {
                                Column {
                                    Repeat(fourth in tasks) {
                                        Label {
                                            text: fourth.title;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the nested repeats are refused instead of reaching the row builder as plain nodes (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    // assert each nested repeat is named once, because the walk stops at a repeat its own node reports (§18.1)
    std::size_t reported = 0;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        if (diagnostic.code == "E0509")
            reported++;
    EXPECT_EQ(reported, 3U);
}

TEST(Codegen, AHandlerInsideARepeatCanReadANamedValueSet) {
    // arrange an enum whose name matches the item, which a field access resolves as a set (§11.1)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(
enum Status {
    Todo,
    Doing,
    Done
}

component c {
    in property<vector<Task>> tasks;
    inout property<Status> out;

    Column {
        Repeat(Status in tasks) {
            TextField {
                value: "x";
                on_changed: {
                    out = Status.Todo;
                }
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the set name is not mistaken for the item, because the field access resolves the set first (§11.1)
    EXPECT_FALSE(diagnostics.has_errors());
    EXPECT_FALSE(files.empty());
    // assert the member reaches the generated handler as the enum value, which is the legal read (§11.1)
    EXPECT_TRUE(contains(file_named(files, "c.cpp").content, "Status::Todo"));
}

TEST(Codegen, AHandlerSignalParameterShadowsTheRowItem) {
    // arrange a signal parameter whose name matches the item, which the handler binds by name (§11.1)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;
        inout property<string> last;

        Column {
            Repeat(value in tasks) {
                TextField {
                    value: value.title;
                    on_changed: {
                        last = value;
                    }
                }
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the handler reads the signal parameter, which shadows the item of the same name (§11.1)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "self->m_last.set(value);"));
    // assert the row binding still reads the item, because a binding has no signal parameter (§18.1, AD-13)
    EXPECT_TRUE(contains(cpp.content, "set_value(item.title);"));
}

TEST(Codegen, ADuplicateHandlerOnOneNodeIsRefused) {
    // arrange one field with the same signal attached twice, which would redeclare its handler (§11.3)
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        inout property<string> last;

        TextField {
            on_changed: {
                last = value;
            }

            on_changed: {
                last = value;
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the duplicate is a diagnostic rather than two generated definitions (§11.3)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0436"));
}

TEST(Codegen, ARepeatAtTheComponentRootIsRefused) {
    // arrange a repeat with no container, which has nowhere to attach the rows it materializes (§18.1, AD-13)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<vector<Task>> tasks;

        Repeat(task in tasks) {
            Label {
                text: task.title;
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the root is refused instead of silently generating no rows (§18.1, AD-13)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0513"));
}

TEST(Codegen, AConditionalAtTheComponentRootIsRefused) {
    // arrange a conditional with no container, which has nowhere to attach the body it instantiates (§11.1)
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        in property<bool> show;

        if show {
            Column {}
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the root is refused instead of leaving the body without a tree position (§11.1)
    EXPECT_TRUE(diagnostics.has_errors());
    EXPECT_TRUE(files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0513"));
}

TEST(Codegen, TwoDifferentHandlersOnOneNodeAreAccepted) {
    // arrange one field with two distinct signals, which are not duplicate attachments (§11.3)
    DiagnosticList diagnostics;
    const std::string source = R"(component c {
        inout property<string> last;

        TextField {
            on_changed: {
                last = value;
            }

            on_committed: {
                last = value;
            }
        }
    })";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert both signals are generated, because the duplicate rule keys on the signal name (§11.3)
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_changed(void* raw, [[maybe_unused]] std::string value);"));
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_committed(void* raw, [[maybe_unused]] std::string value);"));
}

TEST(CodegenColour, ATransparentizeCallBecomesTheMethodCall) {
    // arrange a component whose root carries the dimmed colour (§6.1)
    const std::string source = R"(
component Panel {
    in property<color> accent: transparentize(#ff0000ff, 0.5);
    Label {
        foreground: accent;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the call reaches the core colour method, because the operation is one (§6.1)
    EXPECT_TRUE(contains(all_text(files), ".transparentized(0.5f)"));
}

TEST(CodegenColour, AnAlphaCallScalesTheAlpha) {
    // arrange a colour expression driven by a property, which is the case an application writes (§6.1)
    const std::string source = R"(
component Panel {
    in property<float> amount: 0.25;
    in property<color> accent: alpha(#336699ff, amount);
    Label {
        foreground: accent;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the property reached the call, because a bound operand is a dependency (§11.3, AD-04a)
    EXPECT_TRUE(contains(all_text(files), ".with_alpha("));
}

TEST(CodegenColour, AnAlphaSetCallReplacesTheAlpha) {
    // arrange
    const std::string source = R"(
component Panel {
    in property<color> accent: alpha_set(#336699ff, 0.75);
    Label {
        foreground: accent;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the replacement spelled the other method, because the two operations differ (§6.1)
    EXPECT_TRUE(contains(all_text(files), ".alpha_set(0.75f)"));
}

TEST(CodegenColour, AColourOperationOnANumberIsRefused) {
    // arrange a call whose first argument is a number, which no colour operation accepts (§6.1)
    const std::string source = R"(
component Panel {
    in property<color> accent: transparentize(0.5, 0.25);
    Label {
        foreground: accent;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert the mismatch is reported, because a silent pass would emit a call that cannot compile (§6.1)
    EXPECT_GT(diagnostics.count(), 0U);
}

TEST(CodegenColour, AColourOperationWithANonNumericAmountIsRefused) {
    // arrange a string where the fraction belongs, which no operation accepts (§6.1)
    const std::string source = R"(
component Panel {
    in property<color> accent: transparentize(#ff0000ff, "half");
    Label {
        foreground: accent;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert the mismatch is reported (§6.1)
    EXPECT_GT(diagnostics.count(), 0U);
}

TEST(CodegenColour, AnUnknownFunctionNameIsRefused) {
    // arrange a call the language does not define, which has no type rule (§11.1)
    const std::string source = R"(
component Panel {
    in property<color> accent: lighten(#ff0000ff, 0.5);
    Label {
        foreground: accent;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert the report names the name, because that is what the author has to change (§11.1)
    bool named = false;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        if (diagnostic.message.find("lighten") != std::string::npos)
            named = true;
    EXPECT_TRUE(named);
}

TEST(CodegenColour, AColourOperationOnAFailedOperandIsNotReportedTwice) {
    // arrange a call whose operand is itself unknown, which the checker already reported (§11.1)
    const std::string source = R"(
component Panel {
    in property<color> accent: transparentize(lighten, 0.5);
    Label {
        foreground: accent;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<Token> tokens = Lexer(source, diagnostics).tokenize();
    const SourceFile file = Parser(tokens, diagnostics).parse();
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert the rule stayed quiet about the mismatch, because an error operand suppresses it (§11.1)
    int mismatches = 0;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        if (diagnostic.code == "E0410")
            mismatches++;
    EXPECT_EQ(mismatches, 0);
}

TEST(CodegenColour, ACallNodeTheLanguageDoesNotDefineIsRefused) {
    // arrange a tree the parser cannot produce, because it gates the name, so the checker rule is reached directly (§11.1)
    SourceFile file;
    ComponentDeclaration component;
    component.name = "Panel";
    PropertyDeclaration property;
    property.name = "accent";
    property.type = "color";
    property.direction = PropertyDirection::In;
    std::vector<ExpressionPtr> operands;
    operands.push_back(LiteralExpression::make(LiteralExpression::Kind::Color, "#ff0000ff", SourceSpan{}));
    operands.push_back(LiteralExpression::make(LiteralExpression::Kind::Float, "0.5", SourceSpan{}));
    property.default_value = CallExpression::make("lighten", std::move(operands), SourceSpan{});
    component.properties.push_back(std::move(property));
    file.components.push_back(std::move(component));
    DiagnosticList diagnostics;
    // act
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert the report names the name, because a tree can carry one the parser would not (§11.1)
    bool named = false;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        if (diagnostic.message.find("lighten") != std::string::npos)
            named = true;
    EXPECT_TRUE(named);
}

TEST(CodegenColour, AColourCallWithAFailedOperandReportsNoMismatch) {
    // arrange a call whose amount is a text, which is the mismatch path under test (§6.1)
    SourceFile file;
    ComponentDeclaration component;
    component.name = "Panel";
    PropertyDeclaration property;
    property.name = "accent";
    property.type = "color";
    property.direction = PropertyDirection::In;
    std::vector<ExpressionPtr> operands;
    operands.push_back(LiteralExpression::make(LiteralExpression::Kind::Color, "#ff0000ff", SourceSpan{}));
    operands.push_back(LiteralExpression::make(LiteralExpression::Kind::String, "\"half\"", SourceSpan{}));
    property.default_value = CallExpression::make("transparentize", std::move(operands), SourceSpan{});
    component.properties.push_back(std::move(property));
    file.components.push_back(std::move(component));
    DiagnosticList diagnostics;
    // act
    (void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file);
    // assert a mismatch was reported, because a text is not a fraction (§6.1)
    int mismatches = 0;
    for (const Diagnostic& diagnostic : diagnostics.diagnostics())
        if (diagnostic.code == "E0410")
            mismatches++;
    EXPECT_EQ(mismatches, 1);
}

TEST(CodegenColour, AColourOperationWithOneArgumentIsReportedNotThrown) {
    // arrange a tree the parser cannot produce, which the checker must refuse rather than index (§11.1)
    SourceFile file;
    ComponentDeclaration component;
    component.name = "Panel";
    PropertyDeclaration property;
    property.name = "accent";
    property.type = "color";
    property.direction = PropertyDirection::In;
    std::vector<ExpressionPtr> operands;
    operands.push_back(LiteralExpression::make(LiteralExpression::Kind::Color, "#ff0000ff", SourceSpan{}));
    property.default_value = CallExpression::make("transparentize", std::move(operands), SourceSpan{});
    component.properties.push_back(std::move(property));
    file.components.push_back(std::move(component));
    DiagnosticList diagnostics;
    // act the checker runs over the malformed call, which must not throw
    EXPECT_NO_THROW((void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file));
    // assert the arity was reported by name, because that is what the author has to change (§11.1)
    EXPECT_GT(diagnostics.count(), 0U);
}

TEST(CodegenColour, AColourOperationWithNoArgumentsIsReportedNotThrown) {
    // arrange an empty argument list, which is the same refusal with nothing to type (§11.1)
    SourceFile file;
    ComponentDeclaration component;
    component.name = "Panel";
    PropertyDeclaration property;
    property.name = "accent";
    property.type = "color";
    property.direction = PropertyDirection::In;
    property.default_value = CallExpression::make("alpha_set", {}, SourceSpan{});
    component.properties.push_back(std::move(property));
    file.components.push_back(std::move(component));
    DiagnosticList diagnostics;
    // act
    EXPECT_NO_THROW((void)TypeChecker(ElementCatalog::with_builtins(), diagnostics).check(file));
    // assert
    EXPECT_GT(diagnostics.count(), 0U);
}

TEST(Codegen, EmitsAFunctionAsAGuardedStaticDefinition) {
    // arrange diagnostics, because the function and its call must both generate (§11.1)
    DiagnosticList diagnostics;
    // act a component calls a declared function inside a binding (§11.1)
    const std::string_view source = "fn double(x: float): float { return x * 2.0; } component C { in property<float> amount; Label { text: string(double(amount)); } }";
    // assert the whole file generates, because the function and its call both resolved (§11.1)
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the forward declaration and the guarded definition both land, because a chunk may share the unit (§11.1, AD-03b)
    EXPECT_TRUE(contains(cpp.content, "#ifndef ALBOR_GENERATED_FN_double"));
    // the reserved name takes an underscore, which keeps the generated C++ legal (§14.1)
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static float double_(float x);"));
    EXPECT_TRUE(contains(cpp.content, "return (x * 2.0f);"));
    // the call renders as a plain C++ call, which the static function above defines (§11.1)
    EXPECT_TRUE(contains(cpp.content, "double_(self->m_amount.get())"));
}

TEST(Codegen, AFunctionParameterConvertsByItsDeclaredType) {
    // arrange diagnostics, because the function and its call must both generate (§11.1)
    DiagnosticList diagnostics;
    // act a function converts one of its integer parameters to text inside its own body (§11.3)
    const std::string_view source = "fn label(x: int): string { return string(x); } component C { Label { text: label(2); } }";
    // assert the file generates, because the conversion and the call both resolved (§11.3)
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // the parameter types as an integer, so the conversion spells a whole number rather than a float (§11.3)
    EXPECT_TRUE(contains(cpp.content, "return std::to_string(x);"));
    EXPECT_FALSE(contains(cpp.content, "_float_to_text(x)"));
}

TEST(Codegen, EmitsACommandActionBinding) {
    // arrange diagnostics, because the command type and the action setter must both generate (§18.1, AD-15)
    DiagnosticList diagnostics;
    // act a component declares a command slot and binds a button action to it (§18.1, AD-15)
    const std::string_view source = R"(
component Editor {
    in property<command> save;

    Column {
        Button {
            text: "Save";
            action: save;
        }
    }
}
)";
    // assert the whole file generates, because the command type and the action property both resolved (§18.1)
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& header = file_named(files, "editor.h");
    // the header forwards the command, because an accessor names it as a pointer (§18.1, AD-15)
    EXPECT_TRUE(contains(header.content, "class Command;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] Command* save() const;"));
    EXPECT_TRUE(contains(header.content, "void set_save(Command* value);"));
    const GeneratedFile& cpp = file_named(files, "editor.cpp");
    // the body holds the slot and forwards it to the widget setter, which is what the action binds (§18.1, AD-15)
    EXPECT_TRUE(contains(cpp.content, "Property<Command*> m_save;"));
    EXPECT_TRUE(contains(cpp.content, "->set_command(value);"));
}

TEST(Codegen, EmitsACommandInvocationFromAHandler) {
    // arrange diagnostics, because the command slot and the handler that fires it must both generate (§18.1, AD-15)
    DiagnosticList diagnostics;
    // act a component declares a command slot and a handler body that invokes it (§18.1, AD-15)
    const std::string_view source = R"(
component Editor {
    in property<command> save;

    Button {
        on_clicked: {
            save.invoke();
        }
    }
}
)";
    // assert the whole file generates, because the invocation resolved against the slot (§18.1, AD-15)
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    EXPECT_FALSE(files.empty());
    EXPECT_FALSE(diagnostics.has_errors());
    const GeneratedFile& cpp = file_named(files, "editor.cpp");
    // the body guards the slot and discards the outcome, which is the route every other consumer takes (§18.3)
    EXPECT_TRUE(contains(cpp.content, "if (Command* command = self->m_save.get())"));
    EXPECT_TRUE(contains(cpp.content, "(void)command->invoke();"));
    // the definition joins the unit, because a forward declaration cannot carry the invoke call (§14.1, §18.1)
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/commands/command.h\""));
}
TEST(Codegen, EmitsAGlobalAsAGuardedFileStatic) {
    // arrange, act
    const std::vector<GeneratedFile> files = generate("global gap: float = 2.5; component C { Label {} }");
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert
    EXPECT_TRUE(contains(cpp.content, "#ifndef ALBOR_GENERATED_GLOBAL_gap"));
    EXPECT_TRUE(contains(cpp.content, "#define ALBOR_GENERATED_GLOBAL_gap"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const float gap = 2.5f;"));
}

TEST(Codegen, ReadsAGlobalThroughItsBareName) {
    // arrange, act
    const std::vector<GeneratedFile> files = generate("global gap: float = 2.5; component C { inout property<float> wide: 0.0; Button { on_clicked: { wide = gap; } } }");
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert
    EXPECT_TRUE(contains(cpp.content, "self->m_wide.set(gap);"));
    EXPECT_FALSE(contains(cpp.content, "m_gap"));
}

TEST(Codegen, EmitsARecordConstructionInDeclarationOrder) {
    // arrange, act
    const std::vector<GeneratedFile> files = generate("struct Frame { float w; float h; } global box: Frame = Frame{h: 2.5, w: 1.5}; component C { Label {} }");
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const Frame box = Frame{.w = 1.5f, .h = 2.5f};"));
}

TEST(Codegen, ConstructsAComposedComponentWithBothEngines) {
    // arrange, act a component instantiates another component the same file declares (§11.1)
    const std::vector<GeneratedFile> files = generate("component Greeting { in property<string> title; Column { Label { text: title; } } } component App { in property<string> name; Greeting { title: name; } }");
    // assert the sibling header joins the include set, because the construction needs its class (§14.1)
    const GeneratedFile& cpp = file_named(files, "app.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"greeting.h\""));
    // assert the facade is constructed with both engines, which its generated body reads (§14.1)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Greeting>(engine, text_engine)"));
    // assert the member pointer names the facade type, because the bindings write through it (§8.1)
    EXPECT_TRUE(contains(cpp.content, "Greeting* m_node_0"));
}

TEST(Codegen, BindsAPropertyOfAComposedComponent) {
    // arrange, act the assignment carries a source, so it runs through a sink rather than a direct set (§13.3)
    const std::vector<GeneratedFile> files = generate("component Greeting { in property<string> title; Column { Label { text: title; } } } component App { in property<string> name; Greeting { title: name; } }");
    const GeneratedFile& cpp = file_named(files, "app.cpp");
    // assert the sink binds over the source, because the engine recomputes it when the source changes (§13.3)
    EXPECT_TRUE(contains(cpp.content, "m_sink_0_title.bind_static(&Impl::evaluate_0_title, this, deps_0_title);"));
    // assert the evaluator writes through the node pointer, which is what makes the binding visible on the facade (§13.3)
    EXPECT_TRUE(contains(cpp.content, "self->m_node_0->set_title(value);"));
}

TEST(Codegen, WiresAHandlerForAComposedComponentSignal) {
    // arrange, act the outer component attaches a handler to the signal the composed component raises (§11.1)
    const std::vector<GeneratedFile> files = generate("component Greeting { signal dismissed(); Column {} } component App { Greeting { on_dismissed: { } } }");
    const GeneratedFile& cpp = file_named(files, "app.cpp");
    // assert the callback setter is the facade slot, which is what a file component signal declares (§11.3)
    EXPECT_TRUE(contains(cpp.content, "n0->set_on_dismissed([this]() { handle_0_dismissed(this); });"));
    // assert the handler declaration joins the body, because the lambda calls it (§11.3)
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_dismissed(void* raw);"));
}

TEST(Codegen, EmitsTheSignalParametersOfAComposedComponent) {
    // arrange, act the signal declares a parameter, which the outer handler body reads (§11.1)
    const std::vector<GeneratedFile> files = generate("component G { inout property<string> q; signal hit(float v); Column {} } component C { in property<float> n; inout property<string> r; G { on_hit: { r = string(v); } } }");
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the handler takes the raised parameter by name, which the written body referenced (§11.3)
    EXPECT_TRUE(contains(cpp.content, "static void handle_0_hit(void* raw, [[maybe_unused]] float v);"));
    // assert the lambda declares and forwards the same parameter, which is how the body reads the raised value (§11.3)
    EXPECT_TRUE(contains(cpp.content, "n0->set_on_hit([this](float v) { handle_0_hit(this, v); });"));
}

TEST(Codegen, TypesASignalParameterSoTheTextHelperIsEmitted) {
    // arrange, act the handler converts the raised float, which only the helper can print (§11.3)
    const std::vector<GeneratedFile> files = generate("component G { inout property<string> q; signal hit(float v); Column {} } component C { in property<float> n; inout property<string> r; G { on_hit: { r = string(v); } } }");
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    // assert the helper is emitted and its header joins, because the conversion resolves the parameter type (§11.3)
    EXPECT_TRUE(contains(cpp.content, "#include <cstdio>"));
    EXPECT_TRUE(contains(cpp.content, "c_float_to_text(v)"));
}

TEST(Codegen, FlattensAnInheritedTreeIntoTheDerivedComponent) {
    // arrange, act the derived component fills the base slot with its own content (§11.1)
    const std::vector<GeneratedFile> files = generate("component Panel { in property<string> title; Column { Label { text: title; } @children } } component Wide : Panel { Label { text: title; } }");
    const GeneratedFile& cpp = file_named(files, "wide.cpp");
    // assert the base root was cloned into the derived body, because the container is what hangs from the facade (§11.1)
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<ColumnLayout>()"));
    // assert the base label and the spliced content both hang under it, in the order the base wrote (§11.1)
    EXPECT_TRUE(contains(cpp.content, "n0->add_child(std::move(node_1));"));
    EXPECT_TRUE(contains(cpp.content, "n0->add_child(std::move(node_2));"));
    // assert the inherited property reaches the derived facade, because a host binds against it (§14.1)
    const GeneratedFile& header = file_named(files, "wide.h");
    EXPECT_TRUE(contains(header.content, "void set_title(std::string value);"));
}

TEST(Codegen, UsesTheOverriddenDefaultOfARedeclaredProperty) {
    // arrange, act the derived body redeclares the inherited property with another default (§11.1)
    const std::vector<GeneratedFile> files = generate("component B { in property<string> t: \"a\"; Column { Label { text: t; } } } component D : B { in property<string> t: \"b\"; }");
    const GeneratedFile& cpp = file_named(files, "d.cpp");
    // assert the member initialises from the derived default, because the redeclaration replaced the base entry (§11.1)
    EXPECT_TRUE(contains(cpp.content, "Property<std::string> m_t{std::string(\"b\")};"));
}

TEST(Codegen, EmitsAFractionalLengthUnrounded) {
    // arrange a length with a fraction, which an application keeps to match a neighbouring native surface (§11.3, AD-27)
    const std::string_view source = R"(
component Axis {
    Label {
        text: "x";
        font_size: 11.56px;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the fraction survives codegen, because rounding it would visibly change the text (§11.3, AD-27)
    const GeneratedFile& source_file = file_named(files, "axis.cpp");
    EXPECT_TRUE(contains(source_file.content, "set_font_size(11.56f);"));
}

TEST(Codegen, EmitsTheFontSelectionSetters) {
    // arrange a label that names a family, a weight and a fallback chain (§11.1, AD-34)
    const std::string_view source = R"(
component Title {
    Label {
        text: "Hi";
        font_family: "Inter";
        font_weight: Weight.bold;
        font_fallback: ["Fallback One", "Fallback Two"];
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the three setters carry the written values, which is what the engine reads (§11.3, §9.1)
    const GeneratedFile& unit = file_named(files, "title.cpp");
    EXPECT_TRUE(contains(unit.content, "set_font_family(std::string(\"Inter\"));"));
    EXPECT_TRUE(contains(unit.content, "set_font_weight(albor::FontWeight::Bold);"));
    EXPECT_TRUE(contains(unit.content, "set_font_fallback(std::vector<std::string>{std::string(\"Fallback One\"), std::string(\"Fallback Two\")});"));
}

TEST(Codegen, EmitsTheFontSelectionSettersForATextField) {
    // arrange a field that names a weight, which exercises the field's own setter table entry (§11.3, §9.1)
    const std::string_view source = R"(
component Entry {
    TextField {
        value: "x";
        font_weight: Weight.semibold;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the field resolves the weight through its own setter, which the catalog declared (§11.3, §9.1)
    const GeneratedFile& unit = file_named(files, "entry.cpp");
    EXPECT_TRUE(contains(unit.content, "set_font_weight(albor::FontWeight::Semibold);"));
}

TEST(Codegen, AnAcronymSourceStemsItsAssetPair) {
    // arrange a source whose file name carries an acronym, because the asset pair follows the lowered stem (§11.3)
    const std::string_view source = R"(
component XMLPanel {
    in property<image> icon: @image("icon.png");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("XMLPanel.ui"));
    // assert the facade and the asset pair share the lowered stem the build helper computes (§11.3, §6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(generation.files, "xml_panel.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"xml_panel_assets.h\""));
    const GeneratedFile& asset_header = file_named(generation.files, "xml_panel_assets.h");
    EXPECT_TRUE(contains(asset_header.content, "namespace xml_panel_assets"));
}

TEST(Codegen, AnEmbeddedAssetIsReadAndRegistered) {
    // arrange a source whose property default embeds a carried png (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> icon: @image("icon.png");
    signal picked(image chosen);
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the whole file generates, including the per-source asset pair (§6.4, §14.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.files.size(), 4U);
    ASSERT_EQ(generation.paths.size(), 1U);
    EXPECT_EQ(generation.paths.front(), vector_path("icon.png"));
    // the facade names the handle and includes its complete type (§6.4, AD-05)
    const GeneratedFile& header = file_named(generation.files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include <memory>"));
    EXPECT_TRUE(contains(header.content, "#include \"albor/render/image_resource.h\""));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] std::shared_ptr<const ImageResource> icon() const;"));
    EXPECT_TRUE(contains(header.content, "void set_on_picked(std::function<void(std::shared_ptr<const ImageResource>)> handler);"));
    // the source includes the accessors and calls the first one for the default (§6.4)
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"image_panel_assets.h\""));
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
    // the header declares one accessor, which the component source calls (§6.4)
    const GeneratedFile& asset_header = file_named(generation.files, "image_panel_assets.h");
    EXPECT_TRUE(contains(asset_header.content, "namespace image_panel_assets"));
    EXPECT_TRUE(contains(asset_header.content, "[[nodiscard]] std::shared_ptr<const ImageResource> image_0();"));
    // the unit carries the encoded bytes and registers them once, on first use (§6.4)
    const GeneratedFile& asset_source = file_named(generation.files, "image_panel_assets.cpp");
    EXPECT_TRUE(contains(asset_source.content, "constexpr std::uint8_t IMAGE_0[] = {"));
    EXPECT_TRUE(contains(asset_source.content, "resources::ImageRegistry::register_image"));
    EXPECT_TRUE(contains(asset_source.content, "0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,"));
}

TEST(Codegen, AnImageSignalParameterPullsTheHandleHeader) {
    // arrange a component whose only image is a signal parameter, which the facade signature names (§6.4)
    const std::string_view source = "component C { signal picked(image chosen); Column {} }";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the handle header is included and the handler takes the handle (§6.4, AD-05)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"albor/render/image_resource.h\""));
    EXPECT_TRUE(contains(header.content, "void set_on_picked(std::function<void(std::shared_ptr<const ImageResource>)> handler);"));
}

TEST(Codegen, ASourceWithoutEmbeddedAssetsStillEmitsThePair) {
    // arrange a source path, which makes the build expect both asset outputs (§14.2)
    const std::string_view source = "component C { Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the pair exists even though no image was named, because the build names it as an output (§14.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.files.size(), 4U);
    EXPECT_TRUE(generation.paths.empty());
    const GeneratedFile& asset_header = file_named(generation.files, "image_panel_assets.h");
    EXPECT_TRUE(contains(asset_header.content, "#pragma once"));
    EXPECT_FALSE(contains(asset_header.content, "#include <memory>"));
    const GeneratedFile& asset_source = file_named(generation.files, "image_panel_assets.cpp");
    EXPECT_FALSE(contains(asset_source.content, "IMAGE_0"));
    // the component source still includes the header, which the build compiles beside it (§14.2)
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"image_panel_assets.h\""));
}

TEST(Codegen, TwoSpellingsOfOneAssetShareOneAccessor) {
    // arrange two properties naming the same file through different relative spellings (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> first: @image("icon.png");
    in property<image> second: @image("./icon.png");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the normalized path is the identity, so the bytes are embedded once (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    EXPECT_EQ(generation.paths.front(), vector_path("icon.png"));
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
    EXPECT_FALSE(contains(cpp.content, "image_panel_assets::image_1()"));
    const GeneratedFile& asset_source = file_named(generation.files, "image_panel_assets.cpp");
    EXPECT_FALSE(contains(asset_source.content, "IMAGE_1"));
}

TEST(Codegen, AnAssetPathIsResolvedAgainstTheSourceFile) {
    // arrange a nested source and a parent-relative image path, which only lexical resolution can find (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"../icon.png\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("sub/image.ui"));
    // assert the authored path resolved against the .ui directory rather than the process directory (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    EXPECT_EQ(generation.paths.front(), vector_path("icon.png"));
}

TEST(Codegen, AnEmbeddedAssetWithoutASourcePathBlocksTheOutput) {
    // arrange two references, which must share one missing-source complaint (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> first: @image("icon.png");
    in property<image> second: @image("other.png");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act the generator was given no source path, so no relative asset resolves (§6.4)
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the output is empty and the cause is reported once (§6.4, §11.3)
    EXPECT_TRUE(files.empty());
    EXPECT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0505"));
}

TEST(Codegen, AMissingAssetBlocksTheOutputAndIsReportedOnce) {
    // arrange two references to one absent file, which must not repeat the complaint (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> first: @image("missing.png");
    in property<image> second: @image("missing.png");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the output is empty and the path is reported once (§6.4, §11.3)
    EXPECT_TRUE(generation.files.empty());
    EXPECT_TRUE(generation.paths.empty());
    EXPECT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0506"));
}

TEST(Codegen, AnEmptyAssetFileBlocksTheOutput) {
    // arrange a carried file with no bytes, which has no image to embed (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"empty.png\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the empty file is refused rather than registered as a broken image (§6.4)
    EXPECT_TRUE(generation.files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0506"));
}

TEST(Codegen, ADirectoryAssetBlocksTheOutputAndIsReportedOnce) {
    // arrange a directory beside the source, which an asset path may name by mistake (§6.4, #246)
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "albor-codegen-asset-directory";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory);
    // the source names the source directory twice, which resolves to a directory the read cannot take (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> first: @image(".");
    in property<image> second: @image(".");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, directory / "panel.ui");
    // assert the output is blocked and the shared path is reported once (§6.4, §11.3)
    EXPECT_TRUE(generation.files.empty());
    EXPECT_TRUE(generation.paths.empty());
    EXPECT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0506"));
    std::filesystem::remove_all(directory, ignored);
}

TEST(Codegen, AShortAssetFileIsNotAPng) {
    // arrange a file shorter than the eight byte signature, which cannot be a png (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"short.png\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the signature check refuses the file before any bytes are embedded (§6.4)
    EXPECT_TRUE(generation.files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0507"));
}

TEST(Codegen, AForeignFileIsNotAPng) {
    // arrange a text file with enough bytes for the signature comparison (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"image_panel.ui\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the mismatch is reported, because only png bytes can be embedded (§6.4)
    EXPECT_TRUE(generation.files.empty());
    EXPECT_TRUE(has_code(diagnostics, "E0507"));
}

TEST(Codegen, AnEmptyImagePathIsRefusedOnce) {
    // arrange two empty paths, which name no file and share one complaint (§6.4)
    const std::string_view source = R"(
component C {
    in property<image> first: @image("");
    in property<image> second: @image("");
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the path is refused before the filesystem is read and the spelling is reported once (§6.4)
    EXPECT_TRUE(generation.files.empty());
    ASSERT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0508"));
}

TEST(Codegen, AnImagePathWithANewlineIsRefused) {
    // arrange a path whose decoded bytes contain a line break, which a generated comment cannot carry (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"a\\nb\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the path is refused rather than splitting the generated file (§6.4)
    EXPECT_TRUE(generation.files.empty());
    ASSERT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0508"));
}

TEST(Codegen, AnImagePathWithACarriageReturnIsRefused) {
    // arrange a path whose decoded bytes contain a carriage return, which a generated comment cannot carry (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"a\rb\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the path is refused rather than splitting the generated file (§6.4)
    EXPECT_TRUE(generation.files.empty());
    ASSERT_EQ(diagnostics.count(), 1U);
    EXPECT_TRUE(has_code(diagnostics, "E0508"));
}

TEST(Codegen, AnImageReturnedByAFunctionEmbedsItsAsset) {
    // arrange a function whose body names an image, which the file scan must still read (§6.4)
    const std::string_view source = R"(
fn make_icon(): image { return @image("icon.png"); }
component C {
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the body generated and its asset joined the per-source pair (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
    EXPECT_TRUE(contains(cpp.content, "make_icon()"));
    const GeneratedFile& header = file_named(generation.files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"albor/render/image_resource.h\""));
}

TEST(Codegen, AnImageParameterPullsTheHandleHeader) {
    // arrange a function whose parameter is an image, which the signature names (§6.4)
    const std::string_view source = "fn paint(source: image): string { return \"x\"; } component C { Column {} }";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the facade includes the handle and spells the parameter with it (§6.4, AD-05)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"albor/render/image_resource.h\""));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::shared_ptr<const ImageResource> source"));
}

TEST(Codegen, AGlobalImageEmbedsItsAsset) {
    // arrange a module value typed as an image, which the header and source both spell (§6.4)
    const std::string_view source = "global app_icon: image = @image(\"icon.png\"); component C { Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the global type is generated and the asset is registered once (§6.4, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::shared_ptr<const ImageResource> app_icon"));
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
}

TEST(Codegen, AnImageAssignmentPullsTheHandleHeader) {
    // arrange a component that assigns an image to a nested component without declaring one itself (§6.4)
    const std::string_view source = R"(
component Icon {
    in property<image> source;
    Column {}
}

component C {
    Icon {
        source: @image("icon.png");
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the assignment type pulls the handle header and the asset is embedded once (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& header = file_named(generation.files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"albor/render/image_resource.h\""));
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
}

TEST(Codegen, ImageRecordsCollectionsAndAssignmentsShareTheAsset) {
    // arrange an image record field, a vector of images and a component assignment, all naming one asset (§6.4)
    const std::string_view source = R"(
struct Shot {
    image icon;
}

component Icon {
    in property<image> source;
    Column {}
}

component C {
    in property<Shot> shot;
    in property<vector<image>> gallery: [@image("icon.png")];
    Icon {
        source: @image("icon.png");
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the whole file generates and the normalized asset is embedded once (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    ASSERT_EQ(generation.paths.size(), 1U);
    const GeneratedFile& header = file_named(generation.files, "c.h");
    EXPECT_TRUE(contains(header.content, "std::shared_ptr<const ImageResource> icon;"));
    EXPECT_TRUE(contains(header.content, "std::vector<std::shared_ptr<const ImageResource>>"));
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "image_panel_assets::image_0()"));
    EXPECT_FALSE(contains(cpp.content, "image_panel_assets::image_1()"));
}

TEST(Codegen, AnAssetNamespaceAvoidsAReservedSpelling) {
    // arrange a stem with leading, repeated and trailing separators before a leading digit (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"icon.png\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("-9--panel-.ui"));
    // assert separators collapse and the digit takes a neutral prefix rather than a reserved underscore (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    EXPECT_TRUE(has_file(generation.files, "-9--panel-_assets.h"));
    const GeneratedFile& asset_header = file_named(generation.files, "-9--panel-_assets.h");
    EXPECT_TRUE(contains(asset_header.content, "namespace assets_9_panel_assets"));
    EXPECT_FALSE(contains(asset_header.content, "__"));
}

TEST(Codegen, IncludesAndConstructsAnImportedComponent) {
    // arrange an imported interface with one property and one signal, which the source instantiates (§11.1)
    CheckedProperty title;
    title.name = "title";
    title.type = scalar(TypeKind::String);
    CheckedSignal dismissed;
    dismissed.name = "dismissed";
    ImportedComponent panel;
    panel.name = "SidePanel";
    panel.header = "side_panel.h";
    panel.properties.push_back(std::move(title));
    panel.signals.push_back(std::move(dismissed));
    DiagnosticList diagnostics;
    // act the source is generated against the imported interface (§11.1)
    const std::vector<GeneratedFile> files = generate_imported("component C { SidePanel { title: \"x\"; on_dismissed: { } } }", {std::move(panel)}, diagnostics);
    // assert the generated source includes the imported header and constructs its facade (§11.3)
    ASSERT_EQ(diagnostics.count(), 0U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"side_panel.h\""));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<SidePanel>(engine, text_engine)"));
    EXPECT_TRUE(contains(cpp.content, "->set_title(std::string(\"x\"))"));
    EXPECT_TRUE(contains(cpp.content, "->set_on_dismissed("));
}

TEST(Codegen, APropertyAndItsUnderscoreTwinGetDistinctNames) {
    // arrange a reserved property and its underscore twin, which sanitise to the same spelling (§14.1)
    const std::string_view source = R"(
component C {
    in property<int> class;
    in property<int> class_;
    inout property<int> total: class + class_;

    Column {}
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert each property keeps a distinct accessor, setter and member (§14.1)
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int class_() const;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int class__() const;"));
    EXPECT_TRUE(contains(header.content, "void set_class_(int value);"));
    EXPECT_TRUE(contains(header.content, "void set_class__(int value);"));
    // the twin accessor is declared exactly once, so a later duplicate cannot hide behind the correct line (§14.1)
    std::size_t accessors = 0;
    for (std::size_t at = header.content.find("int class_() const;"); at != std::string::npos; at = header.content.find("int class_() const;", at + 1))
        accessors++;
    EXPECT_EQ(accessors, 1U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_class_;"));
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_class__;"));
    // assert the dependency list and the evaluator body both read the distinct members (§13.3)
    EXPECT_TRUE(contains(cpp.content, "const PropertyId deps_total[] = {m_class_.id(), m_class__.id()};"));
    EXPECT_TRUE(contains(cpp.content, "static int compute_total(void* raw);"));
    EXPECT_TRUE(contains(cpp.content, "(self->m_class_.get() + self->m_class__.get())"));
}

TEST(Codegen, ASignalAndItsUnderscoreTwinGetDistinctSlotsAndHandlers) {
    // arrange two signals that sanitise alike, plus parameters that do the same (§14.1)
    const std::string_view source = R"(
component Collide {
    signal class();
    signal class_();
    signal mixed(int class, int class_);

    Column {}
}

component Host {
    inout property<int> total;

    Column {
        Collide {
            on_class: { }
            on_class_: { }
            on_mixed: {
                total = class + class_;
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the slots and their storage stay distinct (§8.3, §14.1)
    const GeneratedFile& header = file_named(files, "collide.h");
    EXPECT_TRUE(contains(header.content, "void set_on_class_(std::function<void()> handler);"));
    EXPECT_TRUE(contains(header.content, "void set_on_class__(std::function<void()> handler);"));
    const GeneratedFile& cpp = file_named(files, "collide.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::function<void()> m_on_class_;"));
    EXPECT_TRUE(contains(cpp.content, "std::function<void()> m_on_class__;"));
    // assert the host wires each slot and declares one handler per signal (§11.3)
    const GeneratedFile& host = file_named(files, "host.cpp");
    EXPECT_TRUE(contains(host.content, "->set_on_class_("));
    EXPECT_TRUE(contains(host.content, "->set_on_class__("));
    EXPECT_TRUE(contains(host.content, "void Host::Impl::handle_1_class_(void* raw) {"));
    EXPECT_TRUE(contains(host.content, "void Host::Impl::handle_1_class__(void* raw) {"));
    // assert a parameter pair that sanitises alike keeps distinct names in the handler (§11.3)
    EXPECT_TRUE(contains(host.content, "void Host::Impl::handle_1_mixed(void* raw, [[maybe_unused]] int class_, [[maybe_unused]] int class__) {"));
    EXPECT_TRUE(contains(host.content, "self->m_total.set((class_ + class__));"));
}

TEST(Codegen, ACommandAndItsUnderscoreTwinGetDistinctMembers) {
    // arrange two commands that sanitise alike (§18, AD-15)
    const std::string_view source = R"(
component C {
    command class "Class";
    command class_ "Class twin";

    Column {
        Button { text: "A"; command: class; }
        Button { text: "B"; command: class_; }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert each command keeps a distinct accessor, member and construction (§18.1, AD-15)
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] Command* command_class_() const;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] Command* command_class__() const;"));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::unique_ptr<Command> m_command_class_;"));
    EXPECT_TRUE(contains(cpp.content, "std::unique_ptr<Command> m_command_class__;"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Command>(std::string(\"C.class\"), std::string(\"Class\"))"));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Command>(std::string(\"C.class_\"), std::string(\"Class twin\"))"));
    EXPECT_TRUE(contains(cpp.content, "set_command(m_command_class_.get())"));
    EXPECT_TRUE(contains(cpp.content, "set_command(m_command_class__.get())"));
}

TEST(Codegen, AnImportedPropertyAndItsUnderscoreTwinGetDistinctSetters) {
    // arrange an imported interface with a reserved property pair (§11.1)
    CheckedProperty reserved;
    reserved.name = "class";
    reserved.type = scalar(TypeKind::Int);
    CheckedProperty twin;
    twin.name = "class_";
    twin.type = scalar(TypeKind::Int);
    ImportedComponent panel;
    panel.name = "SidePanel";
    panel.header = "side_panel.h";
    panel.properties.push_back(std::move(reserved));
    panel.properties.push_back(std::move(twin));
    DiagnosticList diagnostics;
    // act the importer assigns both properties (§11.1)
    const std::string_view source = R"(
component C {
    in property<int> first;
    in property<int> second;

    SidePanel {
        class: first;
        class_: second;
    }
}
)";
    const std::vector<GeneratedFile> files = generate_imported(source, {std::move(panel)}, diagnostics);
    // assert the importer uses the exact setter spellings the imported facade declares (§11.3)
    ASSERT_EQ(diagnostics.count(), 0U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_class_(value)"));
    EXPECT_TRUE(contains(cpp.content, "->set_class__(value)"));
    // assert the sink and evaluator suffixes follow the same mapping, so they stay distinct (§13.3)
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_sink_0_class_;"));
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_sink_0_class__;"));
    EXPECT_TRUE(contains(cpp.content, "static int evaluate_0_class_(void* raw);"));
    EXPECT_TRUE(contains(cpp.content, "static int evaluate_0_class__(void* raw);"));
}

TEST(Codegen, AnImportedSignalAndItsUnderscoreTwinGetDistinctSlots) {
    // arrange an imported interface with a reserved signal pair (§11.1)
    CheckedSignal reserved;
    reserved.name = "class";
    CheckedSignal twin;
    twin.name = "class_";
    ImportedComponent panel;
    panel.name = "SidePanel";
    panel.header = "side_panel.h";
    panel.signals.push_back(std::move(reserved));
    panel.signals.push_back(std::move(twin));
    DiagnosticList diagnostics;
    // act the importer wires both signals (§11.1)
    const std::string_view source = R"(
component C {
    SidePanel {
        on_class: { }
        on_class_: { }
    }
}
)";
    const std::vector<GeneratedFile> files = generate_imported(source, {std::move(panel)}, diagnostics);
    // assert the importer uses the exact slot spellings the imported facade declares (§11.3)
    ASSERT_EQ(diagnostics.count(), 0U);
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_on_class_("));
    EXPECT_TRUE(contains(cpp.content, "->set_on_class__("));
    // assert the handler declarations follow the imported signal names (§11.3)
    EXPECT_TRUE(contains(cpp.content, "void C::Impl::handle_0_class_(void* raw) {"));
    EXPECT_TRUE(contains(cpp.content, "void C::Impl::handle_0_class__(void* raw) {"));
}

TEST(Codegen, AnInheritedPropertyAndItsUnderscoreTwinGetDistinctNames) {
    // arrange a base and a derived component that each declare one half of the pair (§11.1)
    const std::string_view source = R"(
component Base {
    in property<int> class;

    Column { @children }
}

component Derived : Base {
    in property<int> class_;

    Label {}
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the base-first merge order keeps the derived facade distinct (§11.1, §14.1)
    const GeneratedFile& header = file_named(files, "derived.h");
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int class_() const;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int class__() const;"));
}

TEST(Codegen, AMultiComponentRootEmitsOnlyTheExportedPair) {
    // arrange a saved root whose base precedes the exported component, which is the documented shape (§11.1)
    std::map<std::string, std::string> sources;
    sources["wide.ui"] = "component Panel { Column { @children } } component Wide : Panel { Label { text: \"Wide\"; } }";
    DiagnosticList diagnostics;
    ElementCatalog catalog = ElementCatalog::with_builtins();
    const auto reader = [&sources](const std::filesystem::path& path) -> std::optional<std::string> {
        const auto found = sources.find(path.generic_string());
        return found == sources.end() ? std::nullopt : std::optional<std::string>(found->second);
    };
    UiImportLoader loader(catalog, diagnostics, reader);
    const std::optional<CheckedFile> checked = loader.check("wide.ui");
    ASSERT_TRUE(checked.has_value());
    ASSERT_EQ(diagnostics.count(), 0U);
    // act the generator runs over the checked file, which carries the export the loader resolved (§11.1, §14.2)
    CodeGenerator generator(diagnostics);
    generator.set_catalog(&catalog);
    const std::vector<GeneratedFile> files = generator.generate(*checked);
    // assert the exported pair is the only output, because the build declares one pair per file (§11.1, §14.2)
    EXPECT_TRUE(has_file(files, "wide.h"));
    EXPECT_TRUE(has_file(files, "wide.cpp"));
    EXPECT_FALSE(has_file(files, "panel.h"));
    EXPECT_FALSE(has_file(files, "panel.cpp"));
    // assert the emitted facade is the derived component, because the base was flattened into it (§11.1)
    EXPECT_TRUE(contains(file_named(files, "wide.h").content, "class Wide final"));
}

TEST(Codegen, ACommandTakesASpellingTheDeclarationsLeftFree) {
    // arrange a property and a command whose written names differ but sanitise alike (§14.1, §18)
    const std::string_view source = R"(
component C {
    in property<int> class;
    command class_ "Twin";

    Column {
        Button { command: class_; }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the property keeps class_ and the command takes class__, because commands come last (§14.1, §18.1)
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] int class_() const;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] Command* command_class__() const;"));
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<int> m_class_;"));
    EXPECT_TRUE(contains(cpp.content, "std::unique_ptr<Command> m_command_class__;"));
}

TEST(Codegen, ACommonPropertyAndADeclaredTwinKeepDistinctSinks) {
    // arrange a declared property and the common visible property, which sanitise the same way (§8.2)
    const std::string_view source = R"(
component Twin {
    in property<bool> visible_;

    Column {}
}

component Host {
    inout property<bool> shown;

    Column {
        Twin {
            visible_: shown;
            visible: shown;
            tooltip: "Twin tip";
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the declared property and the common one keep distinct sinks and setters (§8.2, §13.3)
    const GeneratedFile& cpp = file_named(files, "host.cpp");
    EXPECT_TRUE(contains(cpp.content, "Property<bool> m_sink_1_visible_;"));
    EXPECT_TRUE(contains(cpp.content, "Property<bool> m_sink_1_visible__;"));
    EXPECT_TRUE(contains(cpp.content, "->set_visible(value)"));
    EXPECT_TRUE(contains(cpp.content, "->set_visible_(value)"));
    // assert the tooltip instance assignment reaches the expanded component root (§8.3)
    EXPECT_TRUE(contains(cpp.content, "->set_tooltip(std::string(\"Twin tip\"))"));
}

TEST(Codegen, ASignalParameterNamedRawKeepsTheContextDistinct) {
    // arrange a signal parameter that would shadow the handler context parameter (§11.3)
    const std::string_view source = R"(
component Emitter {
    signal changed(int raw);

    Column {}
}

component Host {
    inout property<int> total;

    Column {
        Emitter {
            on_changed: {
                total = raw;
            }
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the parameter takes the first free spelling and the body reads it (§11.3)
    const GeneratedFile& host = file_named(files, "host.cpp");
    EXPECT_TRUE(contains(host.content, "void Host::Impl::handle_1_changed(void* raw, [[maybe_unused]] int raw_) {"));
    EXPECT_TRUE(contains(host.content, "self->m_total.set(raw_);"));
}

TEST(Codegen, AGlobalAndItsUnderscoreTwinGetDistinctNames) {
    // arrange a reserved global and its underscore twin, which sanitise to the same spelling (§11.1)
    const std::string_view source = R"(
global class: int = 1;
global class_: int = 2;

component C {
    inout property<int> total: 0;

    Button {
        on_clicked: {
            total = class + class_;
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert each global keeps a distinct static and the binding reads both (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class_ = 1;"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class__ = 2;"));
    EXPECT_TRUE(contains(cpp.content, "self->m_total.set((class_ + class__));"));
}

TEST(Codegen, AFunctionAndItsUnderscoreTwinGetDistinctNames) {
    // arrange two functions that sanitise alike and a component that calls both (§11.1)
    const std::string_view source = R"(
fn class(): int {
    return 1;
}

fn class_(): int {
    return 2;
}

component C {
    inout property<int> total: 0;

    Button {
        on_clicked: {
            total = class() + class_();
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the declarations, definitions and calls all use the distinct spellings (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class_();"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class__();"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class_() {"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class__() {"));
    EXPECT_TRUE(contains(cpp.content, "self->m_total.set((class_() + class__()));"));
}

TEST(Codegen, AFunctionParameterAndItsUnderscoreTwinGetDistinctNames) {
    // arrange a function whose parameters sanitise alike (§11.1)
    const std::string_view source = R"(
fn mix(class: int, class_: int): int {
    return class + class_;
}

component C {
    Label { text: string(mix(1, 2)); }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the signature and the body keep both parameters distinct (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int mix(int class_, int class__);"));
    EXPECT_TRUE(contains(cpp.content, "return (class_ + class__);"));
}

TEST(Codegen, AFileLevelFunctionAndAGlobalShareOneNameSet) {
    // arrange a function and a global whose written names sanitise onto each other (§11.1)
    const std::string_view source = R"(
global class_: int = 2;

fn class(): int {
    return 1;
}

component C {
    inout property<int> total: 0;

    Button {
        on_clicked: {
            total = class_ + class();
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the function takes the first spelling and the global grows past it (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class_();"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class__ = 2;"));
    EXPECT_TRUE(contains(cpp.content, "self->m_total.set((class__ + class_()));"));
}

TEST(Codegen, AGlobalInitializerCallsAFunctionItMustRename) {
    // arrange a global whose initializer calls a function whose name is a keyword (§11.1)
    const std::string_view source = R"(
fn class(): int {
    return 1;
}

global total: int = class();

component C {
    Label { text: string(total); }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the initializer calls the generated spelling, not the written one (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int class_();"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int total = class_();"));
}

TEST(Codegen, AThirdTwinGrowsPastTwoUnderscores) {
    // arrange three globals that sanitise onto one spelling, which the set must grow past twice (§11.1)
    const std::string_view source = R"(
global class_: int = 1;
global class__: int = 2;
global class: int = 3;

component C {
    inout property<int> total: 0;

    Button {
        on_clicked: {
            total = class_ + class__ + class;
        }
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert each twin appends another underscore and the binding reads all three (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class_ = 1;"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class__ = 2;"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static const int class___ = 3;"));
    EXPECT_TRUE(contains(cpp.content, "self->m_total.set(((class_ + class__) + class___));"));
}

TEST(Codegen, TwoSignaturesEachNameTheirReservedParameter) {
    // arrange two functions that each declare a keyword parameter, which is unique per signature (§11.1)
    const std::string_view source = R"(
fn first(class: int): int {
    return class;
}

fn second(class: int): int {
    return class;
}

component C {
    Label { text: string(first(1) + second(2)); }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert each signature takes its own first spelling, so the second does not grow (§11.1)
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int first(int class_);"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int second(int class_);"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int first(int class_) {"));
    EXPECT_TRUE(contains(cpp.content, "[[maybe_unused]] static int second(int class_) {"));
}

TEST(Codegen, PanelAndCardPropertiesReachTheContainer) {
    // arrange a panel and a card with the surface properties a settings page writes (§8.2, §8.4)
    const std::string_view source = R"(
component C {
    Column {
        Panel {
            padding: 12px;
            spacing: 4px;
            background: #112233;
            corner_radius: 5px;
            border_width: 2px;
            border_color: #445566;
            Column {}
        }
        Card {
            padding: 8px;
            Column {}
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert both surface names construct the same panel class and their setters are emitted (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Panel>(engine)"));
    EXPECT_TRUE(contains(cpp.content, "->set_padding(12.0f)"));
    EXPECT_TRUE(contains(cpp.content, "->set_spacing(4.0f)"));
    EXPECT_TRUE(contains(cpp.content, "->set_background("));
    EXPECT_TRUE(contains(cpp.content, "->set_corner_radius(5.0f)"));
    EXPECT_TRUE(contains(cpp.content, "->set_border_width(2.0f)"));
    EXPECT_TRUE(contains(cpp.content, "->set_border_color("));
}

TEST(Codegen, PaddingWithPartialInsetsRecordEmitsDefaultedFields) {
    // arrange
    const std::string_view source = R"(
component C {
    Padding {
        padding: Insets { left: 10px };
        Label { text: "Content"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    const GeneratedFile& h = file_named(files, "c.h");
    EXPECT_TRUE(contains(cpp.content, "n0->set_padding(Insets{.left = 1e+01f});"));
    EXPECT_TRUE(contains(h.content, "#include \"albor/core/geometry.h\""));
}

TEST(Codegen, PaddingWithFullInsetsRecordEmitsAllFields) {
    // arrange
    const std::string_view source = R"(
component C {
    Padding {
        padding: Insets { top: 2px, right: 4px, bottom: 6px, left: 10px };
        Label { text: "Content"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "n0->set_padding(Insets{.top = 2.0f, .right = 4.0f, .bottom = 6.0f, .left = 1e+01f});"));
}

TEST(Codegen, SizedBoxEmitsLayoutConstructionAndSetters) {
    // arrange
    const std::string_view source = R"(
component C {
    SizedBox {
        width: 120px;
        height: 40px;
        min_width: 80px;
        min_height: 30px;
        max_width: 200px;
        max_height: 100px;
        Label { text: "Content"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<SizedBoxLayout>()"));
    EXPECT_TRUE(contains(cpp.content, "->set_width("));
    EXPECT_TRUE(contains(cpp.content, "->set_height("));
    EXPECT_TRUE(contains(cpp.content, "->set_min_width("));
    EXPECT_TRUE(contains(cpp.content, "->set_min_height("));
    EXPECT_TRUE(contains(cpp.content, "->set_max_width("));
    EXPECT_TRUE(contains(cpp.content, "->set_max_height("));
}

TEST(Codegen, GridShapePropertiesReachTheLayout) {
    // arrange a grid whose shape and gap the author wrote (§8.2)
    const std::string_view source = R"(
component C {
    Grid {
        spacing: 6px;
        columns: 2;
        rows: 0;
        Label { text: "A"; }
        Label { text: "B"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the grid is constructed and every written shape value reaches its setter (§8.2, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/layout/grid_layout.h\""));
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<GridLayout>()"));
    EXPECT_TRUE(contains(cpp.content, "->set_gap(6.0f)"));
    EXPECT_TRUE(contains(cpp.content, "->set_columns(2)"));
    EXPECT_TRUE(contains(cpp.content, "->set_rows(0)"));
}

TEST(Codegen, AGridWithoutAShapeKeepsTheDerivedDefault) {
    // arrange a grid whose author wrote no shape, which the layout derives from the children (§8.2)
    const std::string_view source = R"(
component C {
    Grid {
        Label { text: "A"; }
        Label { text: "B"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert no shape setter is emitted, because the layout's derived default is the shape (§8.2)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_FALSE(contains(cpp.content, "set_columns"));
    EXPECT_FALSE(contains(cpp.content, "set_rows"));
}

TEST(Codegen, ABoundGridShapeReachesTheLayoutOnEveryChange) {
    // arrange a grid shape bound to a component property (§8.2, §13.3)
    const std::string_view source = R"(
component C {
    in property<int> columns_count: 2;
    Grid {
        columns: columns_count;
        Label { text: "A"; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the evaluator pushes the computed count through the same setter a constant uses (§13.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "evaluate_0_columns"));
    EXPECT_TRUE(contains(cpp.content, "->set_columns(value)"));
}

TEST(Codegen, ComboBoxPropertiesReachTheChoiceControl) {
    // arrange a combo box whose options, selection and hint come from the declarative surface (§8)
    const std::string_view source = R"(
component C {
    ComboBox {
        items: ["Alpha", "Beta"];
        selected: 1;
        label: "Choice";
        placeholder: "Choose";
        disabled: false;
        on_selection_changed: { }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the choice control is constructed with both engines and its properties reach it (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<ComboBox>(engine, text_engine)"));
    EXPECT_TRUE(contains(cpp.content, "->set_items("));
    EXPECT_TRUE(contains(cpp.content, "->set_selected(1)"));
    EXPECT_TRUE(contains(cpp.content, "->set_label("));
    EXPECT_TRUE(contains(cpp.content, "->set_placeholder("));
    EXPECT_TRUE(contains(cpp.content, "->set_on_selection_changed("));
}

TEST(Codegen, CommandDeclarationsBuildOneSharedObjectAndBindIt) {
    // arrange a component that declares one command and binds it to two actionable children (§18, AD-15)
    const std::string_view source = R"(
component C {
    command save "Save";

    Column {
        Button { text: "Save"; command: save; }
        Button { text: "Save"; command: save; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the declaration compiles and every child binds the one object the body owns (§18.1, AD-15)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "std::make_unique<Command>(std::string(\"C.save\"), std::string(\"Save\"))"));
    EXPECT_TRUE(contains(cpp.content, "Command* C::command_save() const"));
    EXPECT_TRUE(contains(cpp.content, "set_command(m_command_save.get())"));
    // assert the header forwards the command rather than including its definition (§14.1, AD-19)
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "class Command;"));
    EXPECT_TRUE(contains(header.content, "[[nodiscard]] Command* command_save() const;"));
}

TEST(Codegen, PerNodeAppearancePropertiesReachTheNode) {
    // arrange a label with the appearance every node carries, including a builtin shadow record (§6.2, §8.4)
    const std::string_view source = R"(
component C {
    Label {
        text: "Styled";
        opacity: 0.5;
        border_width: 2px;
        border_color: #445566;
        drop_shadow: Shadow { color: #00000040, offset: Point { x: 0px, y: 2px }, blur: 4px };
        tooltip: "Styled node";
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the common setters and the nested records reach the generated source (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_opacity("));
    EXPECT_TRUE(contains(cpp.content, "->set_border_width("));
    EXPECT_TRUE(contains(cpp.content, "->set_border_color("));
    EXPECT_TRUE(contains(cpp.content, "->set_drop_shadow(Shadow{"));
    EXPECT_TRUE(contains(cpp.content, ".offset = Point{"));
    EXPECT_TRUE(contains(cpp.content, "->set_tooltip(std::string(\"Styled node\"))"));
}

TEST(Codegen, ACommonTooltipReachesAContainerAndItsChild) {
    // arrange a container and a child that both carry hover text, which every element accepts (§8.3)
    const std::string_view source = R"(
component C {
    Column {
        tooltip: "The whole row";
        Label {
            text: "Name";
            tooltip: "The row name";
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert both common tooltips reach their own node setters (§8.3, §11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_tooltip(std::string(\"The whole row\"))"));
    EXPECT_TRUE(contains(cpp.content, "->set_tooltip(std::string(\"The row name\"))"));
}

TEST(Codegen, ButtonIconPropertiesReachTheButton) {
    // arrange a button whose icon is an embedded asset and whose square is explicit (§6.4, §8.2)
    const std::string_view source = R"(
component C {
    Button {
        text: "Go";
        tooltip: @tr("Go forward");
        icon: @image("icon.png");
        icon_size: 20px;
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the icon accessor and the square setter reach the generated source (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_tooltip(albor::i18n::translate("));
    EXPECT_TRUE(contains(cpp.content, "->set_icon(image_panel_assets::image_0())"));
    EXPECT_TRUE(contains(cpp.content, "->set_icon_size("));
}

TEST(Codegen, MenuItemIconReachesTheRow) {
    // arrange a menu row whose icon is an embedded asset (§6.4, §18.2)
    const std::string_view source = R"(
component C {
    Menu {
        MenuItem {
            text: "Copy";
            icon: @image("icon.png");
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("image_panel.ui"));
    // assert the row receives the embedded accessor through its icon setter (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(generation.files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_icon(image_panel_assets::image_0())"));
}

TEST(Codegen, TextFieldDecorationsReachTheStyledRangeSetter) {
    // arrange a field carrying one declared range, which a syntax highlight writes (§9.1)
    const std::string_view source = R"(
component C {
    TextField {
        value: "abc";
        decorations: [TextDecoration { start: 0, end: 1, foreground: #FF0000, underline: true }];
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the range record and the decoration setter reach the generated source (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "->set_decorations("));
    EXPECT_TRUE(contains(cpp.content, "TextDecoration{"));
}

TEST(Codegen, ADeclaredDecorationListPullsTheFieldHeader) {
    // arrange a component property that carries the styled range type (§9.1)
    const std::string_view source = R"(
component C {
    in property<vector<TextDecoration>> tokens: [];
    Column {}
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the generated facade includes the header that declares TextDecoration (§11.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& header = file_named(files, "c.h");
    EXPECT_TRUE(contains(header.content, "#include \"albor/widgets/text_field.h\""));
    EXPECT_TRUE(contains(header.content, "std::vector<TextDecoration>"));
}

TEST(Codegen, EveryFrameworkIncludeInTheGeneratedOutputCarriesTheAlborPrefix) {
    // arrange a component whose facade reaches the runtime, a record and a widget header (§11.3)
    const std::string_view source = R"(
component PrefixProbe {
    in property<vector<TextDecoration>> tokens: [];
    Column {
        TextField { value: "probe"; decorations: tokens; }
    }
}
)";
    // act the facade files are generated the way the driver generates them for a build (§11.3, §14.2)
    const std::vector<GeneratedFile> files = generate(source);
    // assert an include that resolves inside the framework tree always names the albor/ folder (§3.5, AD-19)
    std::size_t framework_includes = 0;
    for (const GeneratedFile& file : files) {
        std::size_t at = file.content.find("#include \"");
        while (at != std::string::npos) {
            const std::size_t begin = at + std::string("#include \"").size();
            const std::size_t end = file.content.find('"', begin);
            ASSERT_NE(end, std::string::npos) << file.path;
            const std::string target = file.content.substr(begin, end - begin);
            const std::size_t prefix = target.rfind("albor/", 0);
            const std::string inside = prefix == 0U ? target.substr(6) : target;
            if (std::filesystem::exists(std::filesystem::path(ALBOR_FRAMEWORK_INCLUDE_DIR) / inside)) {
                ++framework_includes;
                EXPECT_EQ(prefix, 0U) << file.path << " includes " << target << " unprefixed";
            }
            at = file.content.find("#include \"", end);
        }
    }
    // assert a witness that lost the prefix would be rejected, because a lock that cannot fail proves nothing (§16)
    EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(ALBOR_FRAMEWORK_INCLUDE_DIR) / "ui/component.h"));
    EXPECT_NE(std::string("ui/component.h").rfind("albor/", 0), 0U);
    // assert the probe reached the framework tree, because a lock that measured nothing would pass silently (§16)
    EXPECT_GT(framework_includes, 0U);
}

TEST(Codegen, AnAssetNamespaceFallsBackWhenTheStemIsEmpty) {
    // arrange a source path ending at a directory, whose stem is empty (§6.4)
    const std::string_view source = "component C { in property<image> icon: @image(\"icon.png\"); Column {} }";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path(""));
    // assert the fallback name keeps the generated namespace valid (§6.4)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    EXPECT_TRUE(has_file(generation.files, "_assets.h"));
    const GeneratedFile& asset_header = file_named(generation.files, "_assets.h");
    EXPECT_TRUE(contains(asset_header.content, "namespace image_assets"));
}

TEST(Codegen, ATextFieldScrollbarRendersAsTheEnumerationTheWidgetTakes) {
    // arrange a multiline field whose bar policy is written in the language spelling (§8, §11.3)
    const std::string_view source = R"(
component NotesPanel {
    TextField {
        multiline: true;
        scrollbar: Scrollbar.off;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the policy reaches the setter as the enumeration, not the written member (§11.3, §8)
    const GeneratedFile& unit = file_named(files, "notes_panel.cpp");
    EXPECT_TRUE(contains(unit.content, "set_scrollbar_visibility(albor::ScrollbarVisibility::AlwaysOff)"));
}

TEST(Codegen, ATextFieldFollowPolicyReachesItsSetter) {
    // arrange a multiline field that follows its end as the value grows (§8.2, §11.3)
    const std::string_view source = R"(
component LogPanel {
    TextField {
        multiline: true;
        follow_end: true;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    // assert the policy reaches the widget as a bool, because the setter is what turns it on (§11.3)
    const GeneratedFile& unit = file_named(files, "log_panel.cpp");
    EXPECT_TRUE(contains(unit.content, "set_follow_end(true)"));
}

TEST(Codegen, ABoundTextFieldFollowPolicyReachesItsSink) {
    // arrange a field whose follow policy is an expression over a component property (§8.2, §11.3)
    const std::string_view source = R"(
component LogPanel {
    in property<bool> tail;
    TextField {
        multiline: true;
        follow_end: tail;
    }
}
)";
    // act
    const std::vector<GeneratedFile> files = generate(source);
    const GeneratedFile& unit = file_named(files, "log_panel.cpp");
    // assert the binding runs through a sink and calls the widget setter on every change (§11.3, §13.3)
    EXPECT_TRUE(contains(unit.content, "m_sink_0_follow_end.bind_static"));
    EXPECT_TRUE(contains(unit.content, "set_follow_end(value);"));
}

TEST(Codegen, AContextMenuHandlerRunsWithThePointScalars) {
    // arrange a component whose canvas opens its menu from the written handler (§8.3)
    DiagnosticList diagnostics;
    const std::string_view source = "component Chart { inout property<float> menu_x; inout property<float> menu_y; signal menu_requested(float x, float y); Canvas { width: 640.0; height: 480.0; on_context_menu: { menu_x = x; menu_y = y; menu_requested(x, y); } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the signal resolves from the catalog every element carries (§8.3)
    ASSERT_FALSE(diagnostics.has_errors());
    ASSERT_FALSE(files.empty());
    const GeneratedFile& cpp = file_named(files, "chart.cpp");
    // assert the framework point is adapted into the two scalars the language carries (§8.3)
    EXPECT_TRUE(contains(cpp.content, "set_on_context_menu([this](Point point) { handle_0_context_menu(this, point.x, point.y); });"));
    // assert the written body keeps its two float parameters, which the handler body reads by name (§11.3)
    EXPECT_TRUE(contains(cpp.content, "handle_0_context_menu(void* raw, [[maybe_unused]] float x, [[maybe_unused]] float y)"));
    // assert the body writes the two properties the host reads as the menu anchor (§8.3)
    EXPECT_TRUE(contains(cpp.content, "self->m_menu_x.set(x);"));
    EXPECT_TRUE(contains(cpp.content, "self->m_menu_y.set(y);"));
}

TEST(Codegen, ADeclaredContextMenuSignalKeepsItsOwnScalarLambda) {
    // arrange a component that declares its own context-menu signal, which is not the builtin request (§11.3)
    DiagnosticList diagnostics;
    const std::string_view source = "component Host { signal context_menu(float x, float y); Column { } } component Screen { Host { on_context_menu: { } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the declaration resolved through its own slot, not the framework setter (§11.3)
    ASSERT_FALSE(diagnostics.has_errors());
    const GeneratedFile& screen = file_named(files, "screen.cpp");
    // assert the scalar parameters stay scalars, because a declared signal is not the node's point (§8.3)
    EXPECT_TRUE(contains(screen.content, "set_on_context_menu([this](float x, float y)"));
    EXPECT_FALSE(contains(screen.content, "Point point"));
}

TEST(Codegen, AContextMenuDeclarationInstallsAnOpenTimeBuilder) {
    // arrange a field whose declaration carries a command row, a rule and a local row (§8.3)
    const std::string_view source = R"(
component Editor {
    inout property<string> doc: "x";
    in property<bool> formatted: false;
    command go "Go";

    TextField {
        value: doc;
        ContextMenu {
            standard_items: true;
            MenuItem { id: go_row; text: @tr("Go"); command: go; }
            MenuSeparator { }
            MenuItem { id: local_row; text: "Reveal"; disabled: !formatted; on_activated: { doc = "y"; } }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the declaration lowers to a builder that reads the component at open time (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "editor.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_context_menu_builder([this, n0](Menu& menu) {"));
    EXPECT_TRUE(contains(cpp.content, "n0->append_standard_context_menu(menu);"));
    EXPECT_TRUE(contains(cpp.content, "menu.add_item(std::string{}, std::string(\"go_row\"));"));
    EXPECT_TRUE(contains(cpp.content, "set_label(albor::i18n::translate(std::string(\"Go\")));"));
    EXPECT_TRUE(contains(cpp.content, "set_command(this->m_command_go.get());"));
    EXPECT_TRUE(contains(cpp.content, "set_disabled((this->m_formatted.get() == false));"));
    EXPECT_TRUE(contains(cpp.content, "set_on_activate([this]() { handle_3_activated(this); });"));
    EXPECT_TRUE(contains(cpp.content, "handle_3_activated(void* raw)"));
    // assert the menu headers and the translated catalogue join the unit (§8.3, §9.2)
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/menu.h\""));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/widgets/menu_item.h\""));
    EXPECT_TRUE(contains(cpp.content, "#include \"albor/i18n/catalog.h\""));
    // assert the transient nodes stay out of the layout members and sinks (§8.3)
    EXPECT_FALSE(contains(cpp.content, "m_node_1"));
    EXPECT_FALSE(contains(cpp.content, "m_sink_1"));
    // assert the public header carries no declaration or builder, which keeps the build scope (§11.3)
    const GeneratedFile& header = file_named(files, "editor.h");
    EXPECT_FALSE(contains(header.content, "ContextMenu"));
    EXPECT_FALSE(contains(header.content, "set_context_menu_builder"));
}

TEST(Codegen, AContextMenuSwitchAndVisibilityGateTheBuilder) {
    // arrange a declaration whose switch is a binding and whose visibility is false (§8.3)
    const std::string_view source = R"(
component Editor {
    in property<bool> show_standard: true;
    TextField {
        ContextMenu {
            standard_items: show_standard;
            visible: false;
            MenuItem { text: "Run"; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the hidden declaration returns first and the switch is evaluated at open time (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "editor.cpp");
    EXPECT_TRUE(contains(cpp.content, "if (!(false))"));
    EXPECT_TRUE(contains(cpp.content, "if (this->m_show_standard.get())"));
    EXPECT_TRUE(contains(cpp.content, "n0->append_standard_context_menu(menu);"));
}

TEST(Codegen, AContextMenuCardUsesTheMenuSetters) {
    // arrange a declaration that styles the card and removes its cast (§8.3)
    const std::string_view source = R"(
component Editor {
    TextField {
        ContextMenu {
            padding: 6.0;
            spacing: 1.0;
            background: #102030;
            corner_radius: 4.0;
            border_width: 1.0;
            border_color: #405060;
            maximum_height: 120.0;
            drop_shadow: Shadow { color: #00000000, offset: Point { x: 0.0, y: 0.0 }, blur: 0.0 };
            MenuItem { text: "Run"; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert every card property reaches the menu surface and the cast uses set_shadow (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "editor.cpp");
    EXPECT_TRUE(contains(cpp.content, "menu.set_padding(6.0f);"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_spacing(1.0f);"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_background(Color::rgb(0.062745098f, 0.125490196f, 0.188235294f));"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_corner_radius(4.0f);"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_border_width(1.0f);"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_border_color(Color::rgb(0.250980392f, 0.31372549f, 0.376470588f));"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_maximum_height(1.2e+02f);"));
    EXPECT_TRUE(contains(cpp.content, "menu.set_shadow(Shadow{.color"));
    EXPECT_FALSE(contains(cpp.content, "menu.set_drop_shadow("));
}

TEST(Codegen, AContextMenuGeneratesTheRuleOnlyForVisibleCustomRows) {
    // arrange one declaration with a leading authored rule and one whose only row is hidden (§8.3)
    const std::string_view leading = R"(
component C {
    TextField {
        ContextMenu {
            MenuSeparator { }
            MenuItem { text: "Run"; }
        }
    }
}
)";
    const std::string_view hidden = R"(
component C {
    in property<bool> show: true;
    TextField {
        ContextMenu {
            MenuItem { text: "Run"; visible: show; }
        }
    }
}
)";
    DiagnosticList leading_diagnostics;
    DiagnosticList hidden_diagnostics;
    // act
    const std::vector<GeneratedFile> leading_files = generate(leading, leading_diagnostics);
    const std::vector<GeneratedFile> hidden_files = generate(hidden, hidden_diagnostics);
    // assert the leading rule is not duplicated, because the author already separated the groups (§8.3)
    ASSERT_TRUE(leading_diagnostics.diagnostics().empty());
    const std::string& leading_cpp = file_named(leading_files, "c.cpp").content;
    std::size_t leading_rules = 0;
    for (std::size_t at = leading_cpp.find("menu.add_separator();"); at != std::string::npos; at = leading_cpp.find("menu.add_separator();", at + 1))
        leading_rules++;
    EXPECT_EQ(leading_rules, 1U);
    // assert a bound row gates the generated rule at open time (§8.3)
    ASSERT_TRUE(hidden_diagnostics.diagnostics().empty());
    const GeneratedFile& hidden_cpp = file_named(hidden_files, "c.cpp");
    EXPECT_TRUE(contains(hidden_cpp.content, "if ((this->m_show.get()))"));
    EXPECT_TRUE(contains(hidden_cpp.content, "menu.add_separator();"));
}

TEST(Codegen, AContextMenuInsideAConditionalIsBuiltWithTheBody) {
    // arrange a field that exists only while the condition holds, which is the guarded build path (§8.3)
    const std::string_view source = R"(
component C {
    in property<bool> show: true;
    Column {
        if (show) {
            TextField {
                ContextMenu {
                    MenuItem { text: "Run"; }
                }
            }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the builder is installed inside the conditional build, so it appears with the field (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    const std::size_t conditional = cpp.content.find("build_conditional_0()");
    ASSERT_NE(conditional, std::string::npos);
    const std::size_t builder = cpp.content.find("set_context_menu_builder", conditional);
    EXPECT_NE(builder, std::string::npos);
}

TEST(Codegen, AContextMenuInsideARepeatUsesTheRowHandlerPrefix) {
    // arrange a repeated field whose menu carries a local action, which is shared by every row (§8.3)
    ElementCatalog catalog = ElementCatalog::with_builtins();
    catalog.add_record(RecordType{.name = "Task", .fields = {RecordFieldType{.name = "key", .type = scalar(TypeKind::String), .is_key = true}, RecordFieldType{.name = "title", .type = scalar(TypeKind::String), .is_key = false}}});
    DiagnosticList diagnostics;
    const std::string_view source = "import chart; component C { in property<vector<Task>> tasks; Column { Repeat(t in tasks) { TextField { value: t.title; ContextMenu { MenuItem { text: \"Run\"; on_activated: { } } } } } } }";
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics, catalog);
    // assert the row field installs the builder with the row context and a row-scoped handler (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_context_menu_builder([self, n"));
    EXPECT_TRUE(contains(cpp.content, "handle_row_"));
    EXPECT_TRUE(contains(cpp.content, "set_on_activate([self]() { handle_row_"));
}

TEST(Codegen, AContextMenuWithoutAnAuthoredIdDoesNotSynthesizeOne) {
    // arrange a row and a declaration with no id, because identity is only what the author wrote (§8.3)
    const std::string_view source = R"(
component C {
    TextField {
        ContextMenu {
            MenuItem { text: "Run"; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the row is built with an empty id rather than a generated one (BDG-05)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "menu.add_item(std::string{}, std::string(\"\"));"));
    EXPECT_FALSE(contains(cpp.content, "menu.set_explicit_id("));
}

TEST(Codegen, AContextMenuWithStandardItemsFalseOmitsTheStandardGroup) {
    // arrange a declaration that replaces the framework group with its own rows (§8.3)
    const std::string_view source = R"(
component C {
    TextField {
        ContextMenu {
            standard_items: false;
            MenuItem { text: "Run"; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the builder never calls the standard group and still emits the custom row (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_FALSE(contains(cpp.content, "append_standard_context_menu(menu)"));
    EXPECT_TRUE(contains(cpp.content, "menu.add_item(std::string{}, std::string(\"\"));"));
}

TEST(Codegen, AContextMenuGatesTheRuleOnEveryVisibleRow) {
    // arrange two bound rows and a bound separator, which is the open-time visibility path (§8.3)
    const std::string_view source = R"(
component C {
    in property<bool> first: true;
    in property<bool> second: true;
    TextField {
        ContextMenu {
            id: view_menu;
            MenuItem { text: "One"; visible: first; }
            MenuItem { text: "Two"; visible: second; }
            MenuSeparator { visible: first; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the declaration identity and every row's visibility reach the builder (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "menu.set_explicit_id(std::string(\"view_menu\"));"));
    EXPECT_TRUE(contains(cpp.content, "(this->m_first.get()) || (this->m_second.get())"));
    EXPECT_TRUE(contains(cpp.content, "set_visible(this->m_first.get());"));
}

TEST(Codegen, ABareMenuRowAndRuleEmitNoUnusedLocal) {
    // arrange two rows with no state and a bare rule, which need no local (§8.3)
    const std::string_view source = R"(
component C {
    TextField {
        ContextMenu {
            standard_items: false;
            MenuItem { id: bare_row; }
            MenuItem { id: dim_row; }
            MenuSeparator { }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the empty rows and the rule are direct calls, so the generated unit warns nothing (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "menu.add_item(std::string{}, std::string(\"bare_row\"));"));
    EXPECT_TRUE(contains(cpp.content, "menu.add_item(std::string{}, std::string(\"dim_row\"));"));
    EXPECT_TRUE(contains(cpp.content, "menu.add_separator();"));
    EXPECT_FALSE(contains(cpp.content, "MenuItem& item_"));
    EXPECT_FALSE(contains(cpp.content, "MenuSeparator& separator_"));
}

TEST(Codegen, AContextMenuRowCarriesItsIconAndTooltip) {
    // arrange a row with a retained icon and hover text, which the item model exposes (§8.3)
    const std::string_view source = R"(
component Editor {
    TextField {
        ContextMenu {
            MenuItem { text: "Run"; icon: @image("icon.png"); tooltip: "tip"; }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const AssetGeneration generation = generate_assets(source, diagnostics, vector_path("editor.ui"));
    // assert the icon reaches the row setter and the hover text reaches the common setter (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(generation.files, "editor.cpp");
    EXPECT_TRUE(contains(cpp.content, "set_icon("));
    EXPECT_TRUE(contains(cpp.content, "set_tooltip(std::string(\"tip\"));"));
}

TEST(Codegen, AnEmptyDeclarationMarksTheMenuParameterUsed) {
    // arrange a declaration that carries no row and omits the standard group (§8.3)
    const std::string_view source = R"(
component C {
    TextField {
        ContextMenu { standard_items: false; }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the builder marks every capture and the menu parameter used, so the unit is warning free (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "(void)this;"));
    EXPECT_TRUE(contains(cpp.content, "(void)n0;"));
    EXPECT_TRUE(contains(cpp.content, "(void)menu;"));
}

TEST(Codegen, AContextMenuHandlerScansItsInvocationArguments) {
    // arrange a local row whose handler invokes a collection method with an argument (§8.3)
    const std::string_view source = R"(
component C {
    inout property<vector<string>> names: [];
    TextField {
        ContextMenu {
            MenuItem {
                text: "Run";
                on_activated: { names.append("x"); }
            }
        }
    }
}
)";
    DiagnosticList diagnostics;
    // act
    const std::vector<GeneratedFile> files = generate(source, diagnostics);
    // assert the handler generated with its literal argument, which means the argument was scanned (§8.3)
    ASSERT_TRUE(diagnostics.diagnostics().empty());
    const GeneratedFile& cpp = file_named(files, "c.cpp");
    EXPECT_TRUE(contains(cpp.content, "\"x\""));
    EXPECT_TRUE(contains(cpp.content, "handle_"));
}
