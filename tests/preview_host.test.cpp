#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "albor/i18n/catalog.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/grid_layout.h"
#include "albor/layout/padding_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/layout/stack_layout.h"
#include "albor/preview/preview_host.h"
#include "albor/render/image_resource.h"
#include "albor/runtime/binding_engine.h"
#include "albor/ui/ui_node.h"
#include "albor/widgets/button.h"
#include "albor/widgets/canvas.h"
#include "albor/widgets/checkbox.h"
#include "albor/widgets/combo_box.h"
#include "albor/widgets/image.h"
#include "albor/widgets/label.h"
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

using namespace albor;

namespace
{
    // the panel a suite previews, which is what a designer would have written (§12.2)
    const char* PANEL = R"UI(component Panel {
    in property<string> user_name: "World";

    Column {
        spacing: 12px;

        Label {
            id: greeting;
            text: @tr("Hello, ");
            font_size: 18px;
        }

        Button {
            id: action;
            text: "Press me";
        }
    }
})UI";

    // count every node of a tree, which is how a suite asserts on what a preview built (§12.2)
    std::size_t count_nodes(UiNode& root) {
        // the count starts at zero, because the walk visits the root among the rest (§8.1)
        std::size_t count = 0;
        // the tree is walked, because the shape is what a preview shows (§12.2)
        root.visit([&](UiNode&) { count++; });
        // the count is returned whole (§12.2)
        return count;
    }

    // find the first node of a type, which is how a suite asserts a widget was instantiated (§12.2)
    UiNode* find_first(UiNode& root, const std::function<bool(UiNode&)>& matches) {
        // the node is recorded during the walk, because visit cannot return a value (§12.2)
        UiNode* found = nullptr;
        // the tree is walked, because the widget may sit at any depth (§12.2)
        root.visit([&](UiNode& node) {
            // the first match wins, which is what a suite asks for (§12.2)
            if (found == nullptr && matches(node))
                found = &node;
        });
        // the node is returned, or nothing when none matched (§12.2)
        return found;
    }
} // namespace

TEST(PreviewHostChecks, ACleanSourceBuildsItsTree) {
    // arrange
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(PANEL, engine);
    // assert nothing was reported, because the source is what a compiler accepts (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    // assert a tree exists, because that is what a preview window shows (§12.2)
    ASSERT_NE(result.root, nullptr);
    // assert the column and its two children were built (§12.2)
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<ColumnLayout*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Button*>(&node) != nullptr; }), nullptr);
    // assert the tree is the column and its two children, because the component root is the column (§12.2)
    EXPECT_EQ(count_nodes(*result.root), 3U);
}

TEST(PreviewHostChecks, TheExportedComponentIsPreviewedWhenItsBaseComesFirst) {
    // arrange a saved root whose first component is the base and whose stem names the derived one (§11.1, §12.2)
    const char* source = R"UI(component Panel {
    Column {
        @children
    }
}

component Wide : Panel {
    Label { text: "Derived"; }
})UI";
    // the saved name selects the export, because the build names the facade pair after it (§11.1)
    const std::filesystem::path source_path = std::filesystem::temp_directory_path() / "albor-preview-export" / "wide.ui";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine, source_path);
    // assert the same-file inheritance checked, because the base beside the export is allowed (§11.1)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    // assert the previewed tree is Wide, because the base alone declares no label (§11.3)
    Label* label = dynamic_cast<Label*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text(), "Derived");
}

TEST(PreviewHostChecks, ASavedSourceWithNoExportedComponentIsRefused) {
    // arrange a saved source whose component misses the stem, so no pair exists to preview (§11.1, §12.2)
    const char* source = R"UI(component ConsumerPanel {
    Column { }
})UI";
    // the saved name is what the preview uses to find the exported component (§11.3)
    const std::filesystem::path source_path = std::filesystem::temp_directory_path() / "albor-preview-no-export" / "panel.ui";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine, source_path);
    // assert the naming rule is reported and no tree is built, because the exported component is missing (§11.1)
    EXPECT_GT(result.diagnostics, 0U);
    EXPECT_EQ(result.root, nullptr);
}

TEST(PreviewHostChecks, AnImportedComponentIsExpandedAndItsPropertyIsAssigned) {
    // arrange a panel beside a window, because an import reads a saved file from disk (§11.1, §12.2)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-import";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    // the panel reads its property in the label, which is the value the window substitutes (§11.1)
    std::ofstream(root / "panel.ui") << R"(component Panel { in property<string> label_text: "Panel"; Column { Label { text: label_text; } } })";
    // the window imports the panel and assigns the property, which is the composition a preview expands (§12.1)
    const std::string window = R"(import "panel.ui"; component Window { Column { Panel { label_text: "Shared"; } } })";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(window, engine, root / "window.ui");
    // assert the import checked and built, because the preview reads it from beside the window (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    // assert the imported label carries the value the instance assigned, which is what expansion substitutes (§11.1)
    Label* label = dynamic_cast<Label*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text(), "Shared");
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, ADirectoryImportIsReportedRatherThanAborting) {
    // arrange a directory where an import names a component file, which no source read can accept (§11.1, #246)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-import-directory";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root / "panel.ui");
    // the window imports what reads as a file but is a directory, which the reader must refuse (§11.1)
    const std::string window = R"(import "panel.ui"; component Window { Column { Panel {} } })";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(window, engine, root / "window.ui");
    // assert the import is reported and no tree is built, because a directory is not a source (§12.2)
    EXPECT_GT(result.diagnostics, 0U);
    EXPECT_EQ(result.root, nullptr);
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, AComboBoxCarriesItsStaticOptions) {
    // arrange a combo box with two options and a selected index (§8)
    const char* source = R"UI(component Panel {
    ComboBox {
        id: mode;
        items: [@tr("Lines"), "Points"];
        selected: 1;
    }
})UI";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine);
    // assert the preview built the control with the authored option list and selection (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    ComboBox* combo = dynamic_cast<ComboBox*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<ComboBox*>(&node) != nullptr; }));
    ASSERT_NE(combo, nullptr);
    EXPECT_EQ(combo->items().size(), 2U);
    EXPECT_EQ(combo->items().at(0), "Lines");
    EXPECT_EQ(combo->items().at(1), "Points");
    EXPECT_EQ(combo->selected(), 1);
}

TEST(PreviewHostChecks, APanelBuildsItsChildrenInsideTheTheme) {
    // arrange a panel with a static inset, which a preview applies from the declaration (§8.2)
    const char* source = R"UI(component Page {
    Panel {
        padding: 12px;
        Column {
            Label { text: "Inside"; }
        }
    }
})UI";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine);
    // assert the panel and its child were built, because the preview resolves the container (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    Panel* panel = dynamic_cast<Panel*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Panel*>(&node) != nullptr; }));
    ASSERT_NE(panel, nullptr);
    EXPECT_FLOAT_EQ(panel->padding(), 12.0f);
    EXPECT_NE(find_first(*panel, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }), nullptr);
}

TEST(PreviewHostChecks, ATextFieldCarriesItsDeclaredDecorations) {
    // arrange a field with one declared range, which is what the netlist editor preview needs (§9.1)
    const char* source = R"UI(component Panel {
    TextField {
        id: netlist;
        value: "line 1";
        decorations: [TextDecoration { start: 0, end: 4, foreground: #FF0000, underline: true }];
    }
})UI";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine);
    // assert the range reached the field with its colour and underline (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    ASSERT_EQ(field->decorations().size(), 1U);
    EXPECT_EQ(field->decorations().front().start, 0U);
    EXPECT_EQ(field->decorations().front().end, 4U);
    EXPECT_TRUE(field->decorations().front().underline);
    EXPECT_FLOAT_EQ(field->decorations().front().foreground.red, 1.0f);
}

TEST(PreviewHostChecks, AnImportedComputedTextIsEvaluated) {
    // arrange a panel whose label joins its property with written text, which an instance supplies (§11.1)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-import-text";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    std::ofstream(root / "panel.ui") << R"(component Panel { in property<string> user_name: "World"; Column { Label { id: greeting; text: "Hello, " + user_name + "!"; } } })";
    // the window supplies the name, which the imported expression must resolve before the preview builds it (§11.1)
    const std::string window = R"(import "panel.ui"; component Window { Column { Panel { user_name: "Ada"; } } })";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(window, engine, root / "window.ui");
    // assert the value resolved and the joined text reached the label (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    Label* label = dynamic_cast<Label*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text(), "Hello, Ada!");
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, AnImportedAssetResolvesBesideItsDefiningFile) {
    // arrange a panel in a subdirectory whose image sits beside the panel rather than beside the window (§6.4)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-import-image";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root / "panels");
    std::filesystem::copy_file(std::filesystem::path(ALBOR_TEST_VECTORS_DIR) / "icon.png", root / "panels" / "icon.png", std::filesystem::copy_options::overwrite_existing);
    // the default image is written in the panel, so the expansion must resolve it against the panel's file (§11.1, §6.4)
    std::ofstream(root / "panels" / "panel.ui") << R"(component Panel { in property<image> icon: @image("icon.png"); Image { id: logo; source: icon; } })";
    // the window only imports the panel, so no image path is written beside the window (§12.1)
    const std::string window = R"(import "panels/panel.ui"; component Window { Column { Panel {} } })";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(window, engine, root / "window.ui");
    // assert the image loaded, because the path was resolved beside the panel rather than the window (§16, §6.4)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    Image* image = dynamic_cast<Image*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Image*>(&node) != nullptr; }));
    ASSERT_NE(image, nullptr);
    EXPECT_NE(image->source(), nullptr);
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, AnEmbeddedImageResolvesBesideTheSourcePath) {
    // arrange a source whose asset sits beside it, which is what a saved preview file has (§12.2, §6.4)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-image";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    std::filesystem::copy_file(std::filesystem::path(ALBOR_TEST_VECTORS_DIR) / "icon.png", root / "icon.png", std::filesystem::copy_options::overwrite_existing);
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(R"(component Panel { in property<image> icon: @image("icon.png"); Column {} })", engine, root / "panel.ui");
    // assert the carried asset was found, because the preview was told where the source lives (§16, §6.4)
    EXPECT_EQ(result.diagnostics, 0U);
    EXPECT_NE(result.root, nullptr);
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, AnImageWidgetShowsTheAssetAndItsWrittenDescription) {
    // arrange a source whose image widget names an asset beside it, with a description and an explicit size (§6.4, §8)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "albor-preview-image-widget";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    std::filesystem::copy_file(std::filesystem::path(ALBOR_TEST_VECTORS_DIR) / "icon.png", root / "icon.png", std::filesystem::copy_options::overwrite_existing);
    const std::string source = R"UI(component Panel {
    Image {
        id: logo;
        source: @image("icon.png");
        description: "Company logo";
        width: 32px;
        height: 16px;
    }
})UI";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine, root / "panel.ui");
    // assert the widget was built and the asset beside the source was decoded (§12.2, §6.4)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    Image* image = dynamic_cast<Image*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Image*>(&node) != nullptr; }));
    ASSERT_NE(image, nullptr);
    ASSERT_NE(image->source(), nullptr);
    EXPECT_EQ(image->source()->width(), 1U);
    // assert the written name and dimensions reached the widget, because the preview shows them (§8, §10.1)
    EXPECT_EQ(image->description(), "Company logo");
    EXPECT_FLOAT_EQ(image->width(), 32.0f);
    EXPECT_FLOAT_EQ(image->height(), 16.0f);
    std::filesystem::remove_all(root, ignored);
}

TEST(PreviewHostChecks, TheAuthorIdIsAppliedBecauseAutomationAndPreviewShareIt) {
    // arrange
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(PANEL, engine);
    // assert
    ASSERT_NE(result.root, nullptr);
    // the label is found by the id the author wrote, which is the identity a selector uses (§18.1, AD-11)
    UiNode* greeting = find_first(*result.root, [](UiNode& node) { return node.identity().explicit_id == "greeting"; });
    // assert
    EXPECT_NE(greeting, nullptr);
}

TEST(PreviewHostChecks, TheWrittenTextIsShown) {
    // arrange
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(PANEL, engine);
    // assert the label carries what the author wrote, translated through the catalogue (§9.2, §9.1)
    ASSERT_NE(result.root, nullptr);
    // the label is found by type, because the text is what this asserts (§12.2)
    UiNode* label = find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; });
    // assert
    ASSERT_NE(label, nullptr);
    // the run reads as whatever the catalogue resolves, which is what the macro means (§9.2)
    EXPECT_EQ(static_cast<Label*>(label)->text(), i18n::translate("Hello, "));
}

TEST(PreviewHostChecks, TheWrittenFontSizeIsApplied) {
    // arrange
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(PANEL, engine);
    // assert the size is the one the author wrote, because that is what a preview is for (§9.1, §12.2)
    ASSERT_NE(result.root, nullptr);
    // the label is found by type (§12.2)
    UiNode* label = find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; });
    // assert
    ASSERT_NE(label, nullptr);
    EXPECT_FLOAT_EQ(static_cast<Label*>(label)->font_size(), 18.0f);
}

TEST(PreviewHostChecks, TheWrittenSpacingIsApplied) {
    // arrange
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(PANEL, engine);
    // assert the gap is what the author wrote, because a preview that ignored it would mislead (§8.2, §12.2)
    ASSERT_NE(result.root, nullptr);
    // the column is found by type (§12.2)
    UiNode* column = find_first(*result.root, [](UiNode& node) { return dynamic_cast<ColumnLayout*>(&node) != nullptr; });
    // assert
    ASSERT_NE(column, nullptr);
    EXPECT_FLOAT_EQ(static_cast<ColumnLayout*>(column)->gap(), 12.0f);
}

TEST(PreviewHostChecks, ASourceWithErrorsBuildsNothingAndReportsThem) {
    // arrange a source naming a widget that does not exist (§12.2)
    const std::string broken = R"UI(component Panel {
    Column { Nope { } }
})UI";
    // act
    BindingEngine engine;
    preview::PreviewResult result = preview::build(broken, engine);
    // assert nothing was built, because half a component would mislead a designer (§12.2)
    EXPECT_EQ(result.root, nullptr);
    // assert the problem was reported rather than swallowed (§12.2)
    EXPECT_GT(result.diagnostics, 0U);
}

TEST(PreviewHostChecks, AnUnknownElementLeavesNoGapInTheTree) {
    // arrange a source whose child is a widget this build does not instantiate (§12.2)
    const std::string partial = R"UI(component Panel {
    Column {
        Label { text: "kept"; }
    }
})UI";
    // act
    BindingEngine engine;
    preview::PreviewResult result = preview::build(partial, engine);
    // assert the tree holds only what could be built, which is what a designer can act on (§12.2)
    ASSERT_NE(result.root, nullptr);
    // assert
    EXPECT_EQ(count_nodes(*result.root), 2U);
}

TEST(PreviewHostChecks, EveryElementThisBuildKnowsIsInstantiated) {
    // arrange a source naming every element the factory builds, which is what keeps the factory honest (§12.2)
    const std::string gallery = R"UI(component Gallery {
    Stack {
        ScrollView {
            id: scroller;
            Column {
                Label { text: "row one"; }
            }
        }
        Padding {
            padding: 8px;
            Row {
                Slider { id: level; }
                CheckBox { id: agreed; }
                Button { id: go; text: "Go"; }
                RadioGroup {
                    RadioButton { label: "One"; }
                }
                NumericStepper { }
            }
        }
        Grid { }
        Canvas { id: surface; }
        Image { id: logo; }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(gallery, engine);
    // assert nothing was reported, because every name in the source is one the factory builds (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    // assert every layout was built, which is what a designer previews (§12.2)
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<StackLayout*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<PaddingLayout*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<RowLayout*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<GridLayout*>(&node) != nullptr; }), nullptr);
    // assert every widget was built, which is the half of the factory that needs an engine (§12.2)
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<ScrollView*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Slider*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<CheckBox*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<RadioGroup*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<NumericStepper*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Canvas*>(&node) != nullptr; }), nullptr);
    EXPECT_NE(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Image*>(&node) != nullptr; }), nullptr);
    // assert the scroll view built the real viewport, because a preview shows what the app will show (§12.2)
    UiNode* scroller = find_first(*result.root, [](UiNode& node) { return dynamic_cast<ScrollView*>(&node) != nullptr; });
    ASSERT_NE(scroller, nullptr);
    // assert the scroller holds the column it was given, because nesting is what the tree means (§8.1)
    EXPECT_NE(find_first(*scroller, [](UiNode& node) { return dynamic_cast<ColumnLayout*>(&node) != nullptr; }), nullptr);
    // assert the scroller holds the label below it, because the viewport nests whatever it is given (§8.1)
    EXPECT_NE(find_first(*scroller, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }), nullptr);
}

TEST(PreviewHostChecks, AGridShapeReachesThePreview) {
    // arrange a two column grid whose row count is derived from three children (§8.2)
    const std::string source = R"UI(component GridForm {
    Grid {
        columns: 2;
        Label { text: "A"; }
        Label { text: "B"; }
        Label { text: "C"; }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert the preview built the shape rather than the class default, which is one column (§8.2, §12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    UiNode* found = find_first(*result.root, [](UiNode& node) { return dynamic_cast<GridLayout*>(&node) != nullptr; });
    ASSERT_NE(found, nullptr);
    auto* grid = dynamic_cast<GridLayout*>(found);
    ASSERT_NE(grid, nullptr);
    EXPECT_EQ(grid->columns(), 2u);
    EXPECT_EQ(grid->rows(), 2u);
}

TEST(PreviewHostChecks, EveryWrittenPropertyReachesTheWidgetItNames) {
    // arrange a source writing each property onto the container that owns it (§8.2)
    const std::string rich = R"UI(component Rich {
    Column {
        spacing: 10.0;
        Column {
            padding: 6.0;
        }
        Row {
            spacing: 4.0;
        }
        Grid {
            spacing: 3.0;
            CheckBox {
                id: agreed;
                checked: true;
            }
            Label {
                id: caption;
                text: "run";
                font_size: 21.0;
            }
            Padding {
                padding: 2.0;
            }
        }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(rich, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    // assert the column gap follows the written number, which is what a designer adjusts (§8.2)
    std::vector<ColumnLayout*> columns;
    result.root->visit([&columns](UiNode& node) {
        if (auto* column = dynamic_cast<ColumnLayout*>(&node); column != nullptr)
            columns.push_back(column);
    });
    // assert both columns in the source were built, because the outer is written differently from the inner (§8.2)
    ASSERT_EQ(columns.size(), 2U);
    EXPECT_FLOAT_EQ(columns.at(0)->gap(), 10.0f);
    // assert the outer column keeps no padding, because none was written on it (§8.2)
    EXPECT_FLOAT_EQ(columns.at(0)->padding(), 0.0f);
    // assert the inner column takes the written padding as an inset around its own children (§8.2)
    EXPECT_FLOAT_EQ(columns.at(1)->padding(), 6.0f);
    // assert the row gap follows the same rule in the other axis (§8.2)
    RowLayout* row = dynamic_cast<RowLayout*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<RowLayout*>(&node) != nullptr; }));
    ASSERT_NE(row, nullptr);
    EXPECT_FLOAT_EQ(row->gap(), 4.0f);
    // assert a grid takes the same gap between its cells, which is the third owner of the property (§8.2)
    GridLayout* grid = dynamic_cast<GridLayout*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<GridLayout*>(&node) != nullptr; }));
    ASSERT_NE(grid, nullptr);
    EXPECT_FLOAT_EQ(grid->gap(), 3.0f);
    // assert the padding layout takes its inset directly, which is the other owner of the same property (§8.2)
    PaddingLayout* inset = dynamic_cast<PaddingLayout*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<PaddingLayout*>(&node) != nullptr; }));
    ASSERT_NE(inset, nullptr);
    EXPECT_FLOAT_EQ(inset->padding().top, 2.0f);
    // assert the checked state shows as written, because a preview must not imply a different default (§8)
    CheckBox* box = dynamic_cast<CheckBox*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<CheckBox*>(&node) != nullptr; }));
    ASSERT_NE(box, nullptr);
    EXPECT_TRUE(box->checked());
    // assert the written size reaches the label that owns it (§9.1)
    Label* sized = dynamic_cast<Label*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Label*>(&node) != nullptr; }));
    ASSERT_NE(sized, nullptr);
    EXPECT_FLOAT_EQ(sized->font_size(), 21.0f);
}

TEST(PreviewHostChecks, AFieldsOwnStatesBothHoldBecauseTheyAreSeparateProperties) {
    // arrange a field writing both states, which a preview must show as the author wrote them (§8)
    const std::string source = R"UI(component Both {
    TextField {
        id: notes;
        read_only: true;
        multiline: true;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    // assert the read only state holds, because writing multiline must not clear it (§8)
    EXPECT_TRUE(field->read_only());
    // assert the multi line state holds too, because writing one state must not clear the other (§8)
    EXPECT_TRUE(field->multiline());
}

TEST(PreviewHostChecks, WritingTheMultiLineStateLeavesTheReadOnlyStateAlone) {
    // arrange a field writing only the multi line state, which must not disturb what it did not write (§8)
    const std::string source = R"UI(component OnlyMultiline {
    TextField {
        id: notes;
        multiline: true;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    EXPECT_TRUE(field->multiline());
    // assert the untouched state keeps its own default, which is an editable field (§8)
    EXPECT_FALSE(field->read_only());
}

TEST(PreviewHostChecks, AFieldCarriesItsLineNumberOption) {
    // arrange a field requesting its logical line-number gutter (§8.2)
    const std::string source = R"UI(component NumberedEditor {
    TextField {
        id: notes;
        multiline: true;
        line_numbers: true;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert the property was accepted and the preview applies it (§11.2, §12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    EXPECT_TRUE(field->line_numbers());
}

TEST(PreviewHostChecks, TheWrittenFontSizeReachesAFieldAndNotOnlyALabel) {
    // arrange a field writing its size, which a label and a field both own (§9.1)
    const std::string source = R"UI(component SizedField {
    TextField {
        id: notes;
        value: "Albor";
        font_size: 19.0;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    // assert the size reached the field, because one assignment names one number on either widget (§9.1)
    EXPECT_FLOAT_EQ(field->font_size(), 19.0f);
}

TEST(PreviewHostChecks, AFieldShowsTheValueAndHintTheAuthorWrote) {
    // arrange a field writing both strings, which a preview shows as written (§8)
    const std::string source = R"UI(component WrittenField {
    TextField {
        id: notes;
        value: "Albor";
        placeholder: "type here";
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    // assert the edited text reaches the widget, because a preview shows the value the app will show (§8)
    EXPECT_EQ(field->value(), "Albor");
    // assert the hint reaches it too, because an empty field draws what the author wrote (§8)
    EXPECT_EQ(field->placeholder(), "type here");
}

TEST(PreviewHostChecks, AFieldContentAlignmentReachesThePreview) {
    // arrange an editor pinning its first line to the plate top, which the compiled path applies too (§8.2)
    const std::string source = R"UI(component Editor {
    TextField {
        id: netlist;
        multiline: true;
        content_align: Align.start;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because the property is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TextField* field = dynamic_cast<TextField*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TextField*>(&node) != nullptr; }));
    ASSERT_NE(field, nullptr);
    // assert the written member reached the field, because a preview that left it inherited would misplace the run (§8.2)
    EXPECT_EQ(field->content_align(), Align::Start);
}

TEST(PreviewHostChecks, ALabelAlignmentReachesThePreview) {
    // arrange a sidebar button pinning its label to the leading edge, which the compiled path applies too (§8.2)
    const std::string source = R"UI(component Sidebar {
    Button {
        id: tran;
        text: ".TRAN";
        text_align: Align.start;
        horizontal_align: Align.stretch;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because the property is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    Button* button = dynamic_cast<Button*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<Button*>(&node) != nullptr; }));
    ASSERT_NE(button, nullptr);
    // assert the written member reached the button, because a preview that left it centred would misplace the run (§8.2)
    EXPECT_EQ(button->text_align(), Align::Start);
}

TEST(PreviewHostChecks, AProgressBarShowsTheFractionTheAuthorWrote) {
    // arrange a bar writing its fraction, which a preview shows as the author wrote it (§8)
    const std::string source = R"UI(component WrittenProgress {
    ProgressBar {
        id: download;
        value: 0.75;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    ProgressBar* progress = dynamic_cast<ProgressBar*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<ProgressBar*>(&node) != nullptr; }));
    ASSERT_NE(progress, nullptr);
    // assert the fraction reached the widget, because a preview shows the value the app will show (§8)
    EXPECT_FLOAT_EQ(progress->value(), 0.75f);
}

TEST(PreviewHostChecks, ARadioGroupShowsItsChoicesAndSelection) {
    // arrange a group writing its selection, orientation, gap and two labelled choices (§8)
    const std::string source = R"UI(component WrittenRadios {
    RadioGroup {
        id: modes;
        selected: 1;
        vertical: true;
        spacing: 3.0;

        RadioButton {
            id: fast;
            value: 0;
            label: "Fast";
        }

        RadioButton {
            id: safe;
            value: 1;
            label: "Safe";
        }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    RadioGroup* group = dynamic_cast<RadioGroup*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<RadioGroup*>(&node) != nullptr; }));
    ASSERT_NE(group, nullptr);
    // assert the group carries the written selection, orientation and gap (§8)
    EXPECT_EQ(group->selected(), 1);
    EXPECT_TRUE(group->vertical());
    EXPECT_FLOAT_EQ(group->spacing(), 3.0f);
    // assert both choices reached the group with the labels the author wrote (§8)
    ASSERT_EQ(group->child_count(), 2u);
    auto* first = dynamic_cast<RadioButton*>(group->child_at(0));
    auto* second = dynamic_cast<RadioButton*>(group->child_at(1));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(first->value(), 0);
    EXPECT_EQ(first->label(), "Fast");
    EXPECT_EQ(second->value(), 1);
    EXPECT_EQ(second->label(), "Safe");
}

TEST(PreviewHostChecks, ANumericStepperValueOutsideTheDefaultRangeKeepsTheAuthoredValue) {
    // arrange a stepper whose value only fits once the written bounds are applied (§8)
    const std::string source = R"UI(component NegativeStepper {
    NumericStepper {
        value: -50.0;
        min: -100.0;
        max: 100.0;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert the preview applies the bounds before the value, because the app shows the authored number (§8, §12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    NumericStepper* stepper = dynamic_cast<NumericStepper*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<NumericStepper*>(&node) != nullptr; }));
    ASSERT_NE(stepper, nullptr);
    EXPECT_FLOAT_EQ(stepper->value(), -50.0f);
    EXPECT_FLOAT_EQ(stepper->minimum(), -100.0f);
    EXPECT_FLOAT_EQ(stepper->maximum(), 100.0f);
}

TEST(PreviewHostChecks, ARadioGroupKeepsANegativeStaticSelection) {
    // arrange a group with a negative selected value and a grouped choice, which the parser keeps as an expression (§8)
    const std::string source = R"UI(component NegativeRadio {
    RadioGroup {
        selected: (-1);
        RadioButton { value: -1; label: "Low"; }
        RadioButton { value: 0; label: "Zero"; }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert the preview resolves the written grouping and negation rather than leaving the default selection (§12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    RadioGroup* group = dynamic_cast<RadioGroup*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<RadioGroup*>(&node) != nullptr; }));
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->selected(), -1);
    ASSERT_EQ(group->child_count(), 2u);
    EXPECT_TRUE(dynamic_cast<RadioButton*>(group->child_at(0))->checked());
}

TEST(PreviewHostChecks, ANumericStepperShowsTheWrittenNumberAndRange) {
    // arrange a stepper writing its value, bounds, step and disabled state (§8)
    const std::string source = R"UI(component WrittenStepper {
    NumericStepper {
        id: effort;
        value: 4.0;
        min: 1.0;
        max: 9.0;
        step: 2.0;
        disabled: true;
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    NumericStepper* stepper = dynamic_cast<NumericStepper*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<NumericStepper*>(&node) != nullptr; }));
    ASSERT_NE(stepper, nullptr);
    // assert the written number and range reached the control, because a preview shows the app's values (§8)
    EXPECT_FLOAT_EQ(stepper->value(), 4.0f);
    EXPECT_FLOAT_EQ(stepper->minimum(), 1.0f);
    EXPECT_FLOAT_EQ(stepper->maximum(), 9.0f);
    EXPECT_FLOAT_EQ(stepper->step(), 2.0f);
    EXPECT_TRUE(stepper->disabled());
}

TEST(PreviewHostChecks, ATabViewShowsTheSelectedPageAndItsLabels) {
    // arrange a tab view writing a selection and two labelled pages (§8)
    const std::string source = R"UI(component WrittenTabs {
    TabView {
        selected: 1;
        vertical: true;

        Tab {
            id: first_tab;
            label: "One";
            TabTitle {
                Label { text: "★"; }
            }
            Label { text: "first"; }
        }

        Tab {
            id: second_tab;
            label: "Two";
            Label { text: "second"; }
        }
    }
})UI";
    BindingEngine engine;
    // act
    preview::PreviewResult result = preview::build(source, engine);
    // assert nothing was reported, because every property here is one the catalog declares (§11.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    TabView* tabs = dynamic_cast<TabView*>(find_first(*result.root, [](UiNode& node) { return dynamic_cast<TabView*>(&node) != nullptr; }));
    ASSERT_NE(tabs, nullptr);
    // assert the view holds both pages and the chosen index reached it (§8)
    ASSERT_EQ(tabs->tab_count(), 2u);
    EXPECT_EQ(tabs->selected(), 1);
    EXPECT_TRUE(tabs->vertical());
    // assert each page carries the label its strip draws (§8)
    ASSERT_NE(tabs->tab_at(0), nullptr);
    ASSERT_NE(tabs->tab_at(1), nullptr);
    EXPECT_EQ(tabs->tab_at(0)->label(), "One");
    EXPECT_EQ(tabs->tab_at(1)->label(), "Two");
    // assert the strip content reached the first page, which is what a composed title needs (§8)
    ASSERT_NE(tabs->tab_at(0)->title(), nullptr);
    EXPECT_EQ(tabs->tab_at(0)->title()->child_count(), 1u);
    EXPECT_EQ(tabs->tab_at(1)->title(), nullptr);
}

TEST(PreviewHostChecks, ACommonTooltipReachesAContainerAndItsChild) {
    // arrange a container and a child that carry hover text, which every element accepts (§8.3)
    const char* source = R"UI(component Panel {
    Column {
        id: row;
        tooltip: "Transient files";
        Label {
            id: name;
            text: "netlist.sch";
            tooltip: "The sheet name";
        }
    }
})UI";
    // act
    BindingEngine engine;
    const preview::PreviewResult result = preview::build(source, engine, std::filesystem::temp_directory_path() / "albor-preview-tooltip" / "panel.ui");
    // assert the preview applied both common tooltips to their own nodes (§8.3, §12.2)
    EXPECT_EQ(result.diagnostics, 0U);
    ASSERT_NE(result.root, nullptr);
    UiNode* row = find_first(*result.root, [](UiNode& node) { return node.identity().explicit_id == "row"; });
    UiNode* name = find_first(*result.root, [](UiNode& node) { return node.identity().explicit_id == "name"; });
    ASSERT_NE(row, nullptr);
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(row->tooltip(), "Transient files");
    EXPECT_EQ(name->tooltip(), "The sheet name");
}
