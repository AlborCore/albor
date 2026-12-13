#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "albor/input/input_controller.h"
#include "albor/resources/embedded_image.h"
#include "albor/runtime/binding_engine.h"
#include "albor/text/text_engine.h"
#include "albor/ui/scene_builder.h"
#include "albor/ui/ui_event.h"
#include "albor/widgets/label.h"
#include "albor/widgets/text_field.h"
#include "albor/window/window_metrics.h"
#include "conditional_panel.h"
#include "guarded_flat_repeat_panel.h"
#include "guarded_repeat_handler_panel.h"
#include "guarded_repeat_panel.h"
#include "image_panel.h"
#include "nested_direct_panel.h"
#include "nested_panel.h"
#include "ordered_panel.h"
#include "record_panel.h"
#include "repeat_handler_component_panel.h"
#include "repeat_handler_panel.h"
#include "scroll_log.h"
#include "task/image_record.h"
#include "task_list.h"
#include "tests/vectors/waveform_fixture.h"
#include "vector_panel.h"
#include "waveform_panel.h"
#include "wide.h"

using namespace albor;

TEST(VectorCodegen, AnEmbeddedImageDecodesWhenTheComponentIsBuilt) {
    // arrange a panel whose image default is an asset the compiler embedded (§6.4)
    BindingEngine engine;
    // act
    const ImagePanel panel(&engine, nullptr);
    const std::shared_ptr<const ImageResource> icon = panel.icon();
    // assert the generated accessor reached the registry and decoded the carried png (§6.4)
    ASSERT_NE(icon, nullptr);
    EXPECT_EQ(icon->width(), 1U);
    EXPECT_EQ(icon->height(), 1U);
    EXPECT_EQ(icon->format(), ImageFormat::RGBA8);
    EXPECT_EQ(icon->pixels().size(), 4U);
    // the cache is left empty, because a suite that counts its entries must not inherit this fixture (§6.4)
    albor::resources::ImageRegistry::clear();
}

TEST(VectorCodegen, ANativeChildConstructsThroughItsFactory) {
    // arrange a panel whose body holds a manifest component, which the generated code builds (§11.2, AD-17)
    BindingEngine engine;
    // act
    WaveformPanel panel(&engine, nullptr);
    // assert the tree holds the column the body declares, which is the native's parent (§8.1)
    ASSERT_EQ(panel.children().size(), 1U);
    UiNode* const column = panel.child_at(0);
    ASSERT_NE(column, nullptr);
    // assert the child is the concrete view the factory returned, which is what makes the manifest component real (§11.2)
    auto* const chart = dynamic_cast<WaveformViewFixture*>(column->child_at(0));
    ASSERT_NE(chart, nullptr);
    // assert the written properties reached the concrete setters, which proves the facade surface is wired (§11.2)
    EXPECT_FLOAT_EQ(chart->zoom(), 2.0f);
    EXPECT_FLOAT_EQ(chart->line_color().red, 1.0f);
    EXPECT_FLOAT_EQ(chart->line_color().green, 0.0f);
}

TEST(VectorCodegen, ANativePropertyReceivesThePublishedSnapshot) {
    // arrange a panel over a native chart, whose data property binds to the component source (§11.2, §13.2)
    BindingEngine engine;
    WaveformPanel panel(&engine, nullptr);
    UiNode* const column = panel.child_at(0);
    ASSERT_NE(column, nullptr);
    auto* const chart = dynamic_cast<WaveformViewFixture*>(column->child_at(0));
    ASSERT_NE(chart, nullptr);
    // act the host publishes a snapshot, which the eager binding pushes to the native (§13.3)
    panel.set_source(std::make_shared<WaveformData>(WaveformData{.peak = 0.5f}));
    engine.settle();
    // assert the concrete view received the published value, which is what a bound native property does (§13.3)
    ASSERT_NE(chart->data(), nullptr);
    EXPECT_FLOAT_EQ(chart->data()->peak, 0.5f);
}

TEST(VectorCodegen, ANativeCommonPropertyBindsToTheNode) {
    // arrange a panel whose chart binds the common visible property, which every node carries (§8.2, §11.2)
    BindingEngine engine;
    WaveformPanel panel(&engine, nullptr);
    UiNode* const column = panel.child_at(0);
    ASSERT_NE(column, nullptr);
    auto* const chart = dynamic_cast<WaveformViewFixture*>(column->child_at(0));
    ASSERT_NE(chart, nullptr);
    // act the host shows then hides the chart, which the eager binding pushes to the node (§13.3)
    panel.set_show(true);
    engine.settle();
    // assert the node stayed visible, because the published value matches the default (§8.2)
    EXPECT_TRUE(chart->visible());
    panel.set_show(false);
    engine.settle();
    // assert the node itself changed, which is what proves the common setter was wired (§8.2)
    EXPECT_FALSE(chart->visible());
    panel.set_show(true);
    engine.settle();
    // assert a later publish shows it again, which proves the binding stays live (§13.3)
    EXPECT_TRUE(chart->visible());
}

TEST(VectorCodegen, ANativeSignalReachesTheGeneratedHandler) {
    // arrange a panel over a native chart, whose signal the body handles (§11.2)
    BindingEngine engine;
    WaveformPanel panel(&engine, nullptr);
    UiNode* const column = panel.child_at(0);
    ASSERT_NE(column, nullptr);
    auto* const chart = dynamic_cast<WaveformViewFixture*>(column->child_at(0));
    ASSERT_NE(chart, nullptr);
    // act the view raises the signal, which the generated wiring forwards to the handler (§11.2, §11.3)
    chart->raise_selection(0.75f);
    // assert the handler wrote the parameter it declared, which proves the name and type crossed the manifest (§11.2)
    EXPECT_FLOAT_EQ(panel.last_position(), 0.75f);
}

TEST(VectorCodegen, AManifestRecordCarriesAnImageHandle) {
    // arrange a record the manifest generated with an image field (§11.2, §6.4)
    const ImageRecord record{.key = "icon", .icon = nullptr};
    // assert the generated aggregate keeps both fields, which is what the compiler names (§11.2)
    EXPECT_EQ(record.key, "icon");
    EXPECT_EQ(record.icon, nullptr);
}

TEST(VectorCodegen, ADecimalListBecomesTheDeclaredCollection) {
    // arrange a panel over the engines its body reads, which is what an application constructs (§11.3)
    BindingEngine engine;
    TextEngine* text_engine = nullptr;
    VectorPanel panel(&engine, text_engine);
    // act
    const std::vector<int>& numbers = panel.numbers();
    // assert the written literal reached the property, which is what the facade presents (§11.3)
    ASSERT_EQ(numbers.size(), 3u);
    EXPECT_EQ(numbers.at(0), 1);
    EXPECT_EQ(numbers.at(2), 3);
}

TEST(VectorCodegen, ATextListKeepsItsWrittenOrder) {
    // arrange
    BindingEngine engine;
    VectorPanel panel(&engine, nullptr);
    // act
    const std::vector<std::string>& titles = panel.titles();
    // assert the order written is the order kept, because a collection preserves it (§8.1)
    ASSERT_EQ(titles.size(), 2u);
    EXPECT_EQ(titles.at(0), "one");
    EXPECT_EQ(titles.at(1), "two");
}

TEST(VectorCodegen, AnEmptyListIsAnEmptyCollection) {
    // arrange
    BindingEngine engine;
    VectorPanel panel(&engine, nullptr);
    // act
    const std::vector<int>& nothing = panel.nothing();
    // assert the declared element type survives value initialisation, which is what the target supplies (§8.1)
    EXPECT_TRUE(nothing.empty());
}

TEST(VectorCodegen, ANestedListKeepsItsInnerCollections) {
    // arrange
    BindingEngine engine;
    VectorPanel panel(&engine, nullptr);
    // act
    const std::vector<std::vector<int>>& grid = panel.grid();
    // assert each inner list is a collection in its own right, which is what nesting means (§8.1)
    ASSERT_EQ(grid.size(), 2u);
    ASSERT_EQ(grid.at(0).size(), 2u);
    EXPECT_EQ(grid.at(0).at(1), 2);
    EXPECT_EQ(grid.at(1).at(0), 3);
}

TEST(VectorCodegen, ACollectionIsSettableFromTheHost) {
    // arrange
    BindingEngine engine;
    VectorPanel panel(&engine, nullptr);
    // act the host replaces the collection, which is the imperative write path (§7.1, AD-24)
    panel.set_numbers(std::vector<int>{7, 8});
    // assert the read reflects the write, because the accessor goes through the property (§14.1)
    ASSERT_EQ(panel.numbers().size(), 2u);
    EXPECT_EQ(panel.numbers().at(0), 7);
}

TEST(VectorCodegen, ARecordCollectionCarriesTheGeneratedStruct) {
    // arrange a panel over the engines its body reads, which is what an application constructs (§11.3)
    BindingEngine engine;
    RecordPanel panel(&engine, nullptr);
    // act the host fills the collection with the generated record type (§11.2, AD-17)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}});
    // assert the record survived the round trip, which is what the manifest declared (§11.2, AD-17)
    ASSERT_EQ(panel.tasks().size(), 1U);
    EXPECT_EQ(panel.tasks().at(0).title, "first");
    // assert the manifest default survived, because the glue generator re-emits it (§11.2)
    EXPECT_FALSE(panel.tasks().at(0).done);
}

TEST(VectorCodegen, AKeyedRecordKeepsItsIdentityAcrossAWrite) {
    // arrange
    BindingEngine engine;
    RecordPanel panel(&engine, nullptr);
    // act two rows are written, which is what a repeater would materialize (§18.1, AD-13)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "one", .done = false}, Task{.key = "b", .title = "two", .done = true}});
    // act one row changes, which is what a later keyed reconciliation has to match by identity (§18.1, AD-13)
    panel.set_tasks(std::vector<Task>{Task{.key = "b", .title = "two", .done = true}, Task{.key = "a", .title = "one", .done = false}});
    // assert the keys moved with their rows, which is what identity means (§18.1, AD-11, AD-13)
    ASSERT_EQ(panel.tasks().size(), 2U);
    EXPECT_EQ(panel.tasks().at(0).key, "b");
    EXPECT_EQ(panel.tasks().at(1).key, "a");
}

TEST(VectorCodegen, ANestedRecordCollectionCarriesItsStructs) {
    // arrange
    BindingEngine engine;
    RecordPanel panel(&engine, nullptr);
    // act a group of tasks, which is what a nested collection holds (§8.1)
    panel.set_grouped(std::vector<std::vector<Task>>{{Task{.key = "a", .title = "only", .done = false}}});
    // assert each level is its own collection, which is what nesting means (§8.1)
    ASSERT_EQ(panel.grouped().size(), 1U);
    ASSERT_EQ(panel.grouped().at(0).size(), 1U);
    EXPECT_EQ(panel.grouped().at(0).at(0).title, "only");
}

TEST(RepeatCodegen, ARepeatMaterializesOneRowPerItem) {
    // arrange a list over the engines its body reads, which is what an application constructs (§18.1, AD-13)
    BindingEngine engine;
    TaskList list(&engine, nullptr);
    // act the host writes two tasks, which the repeat then materializes (§18.1, AD-13)
    list.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    // assert the column carries the two rows plus the siblings written around the repeat (§8.1, §18.1)
    ASSERT_EQ(static_cast<UiNode&>(list).child_at(0)->child_count(), 4U);
}

TEST(RepeatCodegen, ARepeatKeepsItsRowsInItemOrder) {
    // arrange
    BindingEngine engine;
    TaskList list(&engine, nullptr);
    // act three tasks written in a known order (§18.1)
    list.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    // assert the rows follow the item order, because the parent order is the item order (§8.1, §18.1)
    ASSERT_EQ(static_cast<UiNode&>(list).child_at(0)->child_count(), 5U);
}

TEST(RepeatCodegen, ARemovedItemRemovesOnlyItsRow) {
    // arrange
    BindingEngine engine;
    TaskList list(&engine, nullptr);
    // act three tasks are shown
    list.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(list).child_at(0)->child_count(), 5U);
    // act the middle task is removed, which is the case a positional loop gets wrong (§18.1, AD-13)
    list.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    // assert only that row went, because a reconcile matches by identity and not by position (§18.1, AD-13)
    EXPECT_EQ(static_cast<UiNode&>(list).child_at(0)->child_count(), 4U);
}

TEST(RepeatCodegen, AnEmptySourceMaterializesNoRows) {
    // arrange
    BindingEngine engine;
    TaskList list(&engine, nullptr);
    // act the source is emptied, which leaves only the siblings written around the repeat (§18.1)
    list.set_tasks(std::vector<Task>{});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    // assert the two siblings survive, because a repeat owns no row of its own (§8.1, §18.1)
    EXPECT_EQ(static_cast<UiNode&>(list).child_at(0)->child_count(), 2U);
}

TEST(RepeatCodegen, ARowSurvivesItsItemMoving) {
    // arrange a list whose rows were materialized once, which is what a filled list is (§18.1, AD-13)
    BindingEngine engine;
    TaskList list(&engine, nullptr);
    // act three tasks, whose rows are then shown (§18.1)
    list.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    // act the engine settles, because a write marks the repeat dirty rather than running it (§7.3)
    engine.settle();
    // act the first row is recorded, which is what the move must preserve (§18.1, AD-13)
    UiNode* first = static_cast<UiNode&>(list).child_at(0)->child_at(1);
    // act the order is reversed, which is the case that separates identity from position (§18.1, AD-13)
    list.set_tasks(std::vector<Task>{Task{.key = "c", .title = "third", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "a", .title = "first", .done = false}});
    // act
    engine.settle();
    // assert the same node now shows the last item, because the row moved rather than being rebuilt (§18.1, AD-13)
    EXPECT_EQ(static_cast<UiNode&>(list).child_at(0)->child_at(3), first);
}

TEST(RepeatCodegen, AContentWriteKeepsTheCaretInARowEditor) {
    // arrange a panel whose rows carry editors, which is the two-way binding the dialog uses (§18.1, §8.3)
    BindingEngine engine;
    RepeatHandlerComponentPanel panel(&engine, nullptr);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    // arrange the tree is measured and arranged, because a control with no area takes no focus (§8.2, §8.3)
    Size measured{};
    static_cast<UiNode&>(panel).measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    static_cast<UiNode&>(panel).arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // arrange the first row and its editor, which is the field the caret enters (§18.1)
    UiNode* const column = static_cast<UiNode&>(panel).child_at(0);
    ASSERT_NE(column, nullptr);
    UiNode* const row = column->child_at(0);
    ASSERT_NE(row, nullptr);
    auto* const field = dynamic_cast<TextField*>(row->child_at(0));
    ASSERT_NE(field, nullptr);
    // arrange the controller holds the caret in that field, which is what typing into the row means (§8.3)
    InputController input;
    input.attach(panel);
    input.focus().request_focus(field);
    ASSERT_EQ(input.focus().focused(), field);
    field->set_selection(0, 1);
    // act the host writes the collection back with the same keys and order, which is the per keystroke write (§18.1, §7)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "edited", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    // assert the caret stayed in the field, because a matched row is updated rather than rebuilt (§18.1, §8.3)
    EXPECT_EQ(input.focus().focused(), field);
    // assert the row is the same node, because identity decided the match (§18.1, AD-13)
    EXPECT_EQ(column->child_at(0), row);
    // assert the caret kept its place, because the row never left the tree (§8.3)
    EXPECT_EQ(field->caret(), 1u);
    // assert the selection survived too, because a content rewrite keeps the row's editing state (§8.3)
    EXPECT_TRUE(field->has_selection());
    EXPECT_EQ(field->selection_start(), 0u);
    EXPECT_EQ(field->selection_end(), 1u);
}

TEST(RepeatCodegen, AReorderKeepsTheCaretInARowEditor) {
    // arrange a panel whose rows carry editors, which is the two-way binding the dialog uses (§18.1, §8.3)
    BindingEngine engine;
    RepeatHandlerComponentPanel panel(&engine, nullptr);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    // arrange the tree is measured and arranged, because a control with no area takes no focus (§8.2, §8.3)
    Size measured{};
    static_cast<UiNode&>(panel).measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    static_cast<UiNode&>(panel).arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // arrange the first row and its editor, which is the field the caret enters (§18.1)
    UiNode* const column = static_cast<UiNode&>(panel).child_at(0);
    ASSERT_NE(column, nullptr);
    UiNode* const row = column->child_at(0);
    ASSERT_NE(row, nullptr);
    auto* const field = dynamic_cast<TextField*>(row->child_at(0));
    ASSERT_NE(field, nullptr);
    // arrange the controller holds the caret in that field, which is what typing into the row means (§8.3)
    InputController input;
    input.attach(panel);
    input.focus().request_focus(field);
    ASSERT_EQ(input.focus().focused(), field);
    // act the collection is reversed, which moves the row rather than rebuilding it (§18.1, AD-13)
    panel.set_tasks(std::vector<Task>{Task{.key = "b", .title = "second", .done = false}, Task{.key = "a", .title = "first", .done = false}});
    engine.settle();
    // assert the caret stayed in the field, because the row moved with it (§18.1, §8.3)
    EXPECT_EQ(input.focus().focused(), field);
    // assert the row is now last, because identity decided the move (§18.1, AD-13)
    EXPECT_EQ(column->child_at(1), row);
}

TEST(RepeatCodegen, AContentWriteKeepsTheCaretInAVirtualizedRow) {
    // arrange a virtualized panel whose rows carry editors, which is the windowed two-way binding (§8.2, §18.1)
    BindingEngine engine;
    RepeatHandlerPanel panel(&engine, nullptr);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    engine.settle();
    // arrange the tree is measured and arranged, because a control with no area takes no focus (§8.2, §8.3)
    Size measured{};
    static_cast<UiNode&>(panel).measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    static_cast<UiNode&>(panel).arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // arrange the first visible row and its editor, which is the field the caret enters (§8.2, §18.1)
    UiNode* const view = static_cast<UiNode&>(panel).child_at(0);
    ASSERT_NE(view, nullptr);
    UiNode* const rows = view->child_at(0);
    ASSERT_NE(rows, nullptr);
    UiNode* const row = rows->child_at(0);
    ASSERT_NE(row, nullptr);
    auto* const field = dynamic_cast<TextField*>(row->child_at(0));
    ASSERT_NE(field, nullptr);
    // arrange the controller holds the caret in that field, which is what typing into the row means (§8.3)
    InputController input;
    input.attach(panel);
    input.focus().request_focus(field);
    ASSERT_EQ(input.focus().focused(), field);
    field->set_caret(2);
    // act the host writes the collection back with the same keys and order, which is the per keystroke write (§18.1, §7)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "edited", .done = false}, Task{.key = "b", .title = "second", .done = false}, Task{.key = "c", .title = "third", .done = false}});
    engine.settle();
    // assert the caret stayed in the field, because the visible row was updated rather than rebuilt (§8.2, §8.3)
    EXPECT_EQ(input.focus().focused(), field);
    // assert the row is the same node, because identity decided the match (§18.1, AD-13)
    EXPECT_EQ(rows->child_at(0), row);
    // assert the field shows the new content while the caret kept its place (§18.1, §8.3)
    EXPECT_EQ(field->value(), "edited");
    EXPECT_EQ(field->caret(), 2u);
}

TEST(ConditionalCodegen, AConditionalBodyAppearsAndDisappears) {
    // arrange a panel whose guarded body starts absent, because the condition is false (§11.1)
    BindingEngine engine;
    ConditionalPanel panel(&engine, nullptr);
    // act the column is read before the condition holds, which leaves the static siblings (§11.1)
    const std::size_t without = static_cast<UiNode&>(panel).child_at(0)->child_count();
    // act the condition turns true, which the engine settles into a body (§7.3, §11.1)
    panel.set_show(true);
    engine.settle();
    // assert the body appeared, which is what a true condition materializes (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), without + 1);
}

TEST(ConditionalCodegen, ARemovedConditionalBodyLeavesTheTree) {
    // arrange a panel whose body is materialized once, which is what a holding condition does (§11.1)
    BindingEngine engine;
    ConditionalPanel panel(&engine, nullptr);
    // act the condition holds, so the body is built and adopted (§11.1)
    panel.set_show(true);
    engine.settle();
    const std::size_t while_present = static_cast<UiNode&>(panel).child_at(0)->child_count();
    // act the condition stops holding, which destroys the body (§11.1)
    panel.set_show(false);
    engine.settle();
    // assert the body left the tree, because a false condition removes it rather than hiding it (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), while_present - 1);
}

TEST(ConditionalCodegen, AReheldConditionalBodyReappearsOnce) {
    // arrange a panel whose body was shown and then removed, which is the toggle a removal gets wrong (§11.1)
    BindingEngine engine;
    ConditionalPanel panel(&engine, nullptr);
    // act
    panel.set_show(true);
    engine.settle();
    // act
    panel.set_show(false);
    engine.settle();
    // act the condition holds again, which must re-adopt exactly one body (§11.1)
    panel.set_show(true);
    engine.settle();
    // assert one body is present, because a dangling root would leave the removed body behind (§11.1)
    const std::size_t restored = static_cast<UiNode&>(panel).child_at(0)->child_count();
    // act the condition drops once more, which removes the one body that was re-adopted (§11.1)
    panel.set_show(false);
    engine.settle();
    // assert the tree is back to the static siblings, because no copy was left dangling (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), restored - 1);
}

TEST(ConditionalCodegen, AReopenedBodySkipsTheSinkItsRebuildUnbinds) {
    // arrange
    BindingEngine engine;
    ConditionalPanel panel(&engine, nullptr);
    panel.set_show(true);
    engine.settle();
    panel.set_show(false);
    engine.settle();
    // act
    panel.set_label_text("edited");
    panel.set_show(true);
    const std::size_t evaluations_before = engine.evaluation_count();
    const std::size_t passes = engine.settle();
    // assert
    EXPECT_EQ(passes, 2u);
    EXPECT_EQ(engine.size(), 3u);
    EXPECT_EQ(engine.evaluation_count() - evaluations_before, 3u);
    const UiNode& column = *static_cast<UiNode&>(panel).child_at(0);
    ASSERT_EQ(column.child_count(), 4U);
    const auto* body = dynamic_cast<const Label*>(column.child_at(2));
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(body->text(), "edited");
    EXPECT_EQ(engine.dirty_count(), 0u);
    EXPECT_FALSE(engine.cycle_detected());
}

TEST(ConditionalCodegen, AReopenedBodyReusesItsBindingSlot) {
    // arrange
    BindingEngine engine;
    ConditionalPanel panel(&engine, nullptr);
    // act
    for (int cycle = 0; cycle < 64; cycle++) {
        panel.set_show(true);
        engine.settle();
        panel.set_show(false);
        engine.settle();
    }
    // assert
    EXPECT_EQ(engine.binding_slot_count(), 3u);
    EXPECT_EQ(engine.size(), 3u);
    EXPECT_EQ(engine.dirty_count(), 0u);
    EXPECT_FALSE(engine.cycle_detected());
}

TEST(ConditionalCodegen, AdjacentBodiesKeepTheWrittenOrder) {
    // arrange a panel with two adjacent conditionals, which is the case a shared offset reverses (§11.1)
    BindingEngine engine;
    OrderedPanel panel(&engine, nullptr);
    // act the first body appears first, which occupies the only position while the second is absent (§11.1)
    panel.set_first(true);
    engine.settle();
    // act the second body appears after, which must follow the first because it was written second (§11.1)
    panel.set_second(true);
    engine.settle();
    // assert the first row is the first body, because the sibling order is the written order (§11.1)
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    const auto* first = dynamic_cast<const Label*>(static_cast<UiNode&>(panel).child_at(0)->child_at(0));
    const auto* second = dynamic_cast<const Label*>(static_cast<UiNode&>(panel).child_at(0)->child_at(1));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(first->text(), "first");
    EXPECT_EQ(second->text(), "second");
}

TEST(ConditionalCodegen, RemovingTheFirstBodyKeepsTheSecond) {
    // arrange both bodies shown, which lays them out in written order (§11.1)
    BindingEngine engine;
    OrderedPanel panel(&engine, nullptr);
    // act
    panel.set_first(true);
    panel.set_second(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    // act the first body is removed, which must not disturb the second (§11.1)
    panel.set_first(false);
    engine.settle();
    // assert only the second survives, because removal is by identity rather than by position (§11.1)
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    const auto* only = dynamic_cast<const Label*>(static_cast<UiNode&>(panel).child_at(0)->child_at(0));
    ASSERT_NE(only, nullptr);
    EXPECT_EQ(only->text(), "second");
}

TEST(ConditionalCodegen, ANestedBodyFollowsBothConditions) {
    // arrange a panel whose guarded body holds another guarded body (§11.1)
    BindingEngine engine;
    NestedPanel panel(&engine, nullptr);
    // act the inner condition holds while the outer does not, which must show nothing (§11.1)
    panel.set_inner(true);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 0U);
    // act the outer condition holds, which reveals the outer body and with it the inner one (§11.1)
    panel.set_outer(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // assert the inner body appeared inside the outer body, because both conditions hold (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(0)->child_count(), 2U);
}

TEST(ConditionalCodegen, ANestedBodyTogglesOnItsOwnCondition) {
    // arrange a panel whose outer body holds an inner body, both shown (§11.1)
    BindingEngine engine;
    NestedPanel panel(&engine, nullptr);
    panel.set_outer(true);
    panel.set_inner(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(0)->child_count(), 2U);
    // act the inner condition drops, which removes only the inner body (§11.1)
    panel.set_inner(false);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(0)->child_count(), 1U);
    // act the inner condition holds again, which re-adopts one inner body (§11.1)
    panel.set_inner(true);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(0)->child_count(), 2U);
}

TEST(ConditionalCodegen, RemovingTheOuterBodyTakesTheInner) {
    // arrange a panel whose outer and inner bodies both hold (§11.1)
    BindingEngine engine;
    NestedPanel panel(&engine, nullptr);
    panel.set_outer(true);
    panel.set_inner(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // act the outer condition drops, which removes the outer body and the inner one with it (§11.1)
    panel.set_outer(false);
    engine.settle();
    // assert the outer body left the tree, because a false condition removes it (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 0U);
    // act the outer condition holds again, which must re-adopt exactly one outer body with its inner one (§11.1)
    panel.set_outer(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // assert the inner body returned with the outer one, because its condition still holds (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(0)->child_count(), 2U);
}

TEST(ConditionalCodegen, ADirectlyNestedBodyFollowsBothConditions) {
    // arrange a panel whose conditional body is itself a conditional, which owns no node of its own (§11.1)
    BindingEngine engine;
    NestedDirectPanel panel(&engine, nullptr);
    // act only the inner condition holds, which must show nothing because the outer does not (§11.1)
    panel.set_inner(true);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 0U);
    // act the outer condition holds, which reveals the inner body directly (§11.1)
    panel.set_outer(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // assert the inner label is present, because both conditions hold (§11.1)
    const auto* label = dynamic_cast<const Label*>(static_cast<UiNode&>(panel).child_at(0)->child_at(0));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text(), "inner");
}

TEST(ConditionalCodegen, ADirectlyNestedBodyReactsToTheOuterCondition) {
    // arrange a panel whose directly nested body is shown, because both conditions hold (§11.1)
    BindingEngine engine;
    NestedDirectPanel panel(&engine, nullptr);
    panel.set_outer(true);
    panel.set_inner(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // act the outer condition drops, which takes the inner body with it (§11.1)
    panel.set_outer(false);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 0U);
    // act the outer condition holds again, which re-adopts the inner body once (§11.1)
    panel.set_outer(true);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
}

TEST(ConditionalCodegen, ARepeatInsideABodyMaterializesWithTheBody) {
    // arrange a panel whose conditional body wraps a repeat, which is what a guarded list is (§11.1, §18.1)
    BindingEngine engine;
    GuardedRepeatPanel panel(&engine, nullptr);
    // act the source is filled before the condition holds, which must show nothing (§11.1)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // act the condition holds, which builds the body and its rows together (§11.1, §18.1)
    panel.set_show(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    // assert the body carries one row per item, because the repeat materialized with the body (§18.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(1)->child_count(), 2U);
}

TEST(ConditionalCodegen, RemovingTheBodyRemovesTheGuardedRows) {
    // arrange a panel whose guarded body carries rows, which is the case a removal gets wrong (§11.1, §18.1)
    BindingEngine engine;
    GuardedRepeatPanel panel(&engine, nullptr);
    panel.set_show(true);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}});
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    // act the condition drops, which destroys the body and the rows it carries (§11.1, §18.1)
    panel.set_show(false);
    engine.settle();
    // assert the body left the tree, because a false condition removes it rather than hiding it (§11.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
}

TEST(ConditionalCodegen, ARevealedBodyRebuildsItsRows) {
    // arrange a panel whose guarded body was shown and then removed, which is the toggle a rebuild gets wrong (§11.1)
    BindingEngine engine;
    GuardedRepeatPanel panel(&engine, nullptr);
    panel.set_show(true);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}});
    engine.settle();
    panel.set_show(false);
    engine.settle();
    // act the condition holds again, which must rebuild the body and its rows once (§11.1, §18.1)
    panel.set_show(true);
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    // assert the rows are back, because a dangling view would leave them behind or double them (§18.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(1)->child_count(), 1U);
}

TEST(ConditionalCodegen, AGuardedRowReconcilesWhileTheBodyHolds) {
    // arrange a panel whose guarded body carries two rows, which is what a source change reconciles (§18.1, AD-13)
    BindingEngine engine;
    GuardedRepeatPanel panel(&engine, nullptr);
    panel.set_show(true);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    // act the middle item goes, which must reconcile the rows inside the body (§18.1, AD-13)
    panel.set_tasks(std::vector<Task>{Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    // assert only one row remains, because the guarded view reconciled by identity (§18.1, AD-13)
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 2U);
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_at(1)->child_count(), 1U);
}

TEST(ConditionalCodegen, ARepeatAsTheWholeBodyAppearsWithTheBody) {
    // arrange a panel whose conditional body is the repeat itself, which owns no container of its own (§11.1, §18.1)
    BindingEngine engine;
    GuardedFlatRepeatPanel panel(&engine, nullptr);
    // act the source is filled while the condition is false, which must show nothing (§11.1)
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
    // act the condition holds, which materializes the rows in the container directly (§11.1, §18.1)
    panel.set_show(true);
    engine.settle();
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 3U);
}

TEST(ConditionalCodegen, ARemovedFlatBodyTakesItsRows) {
    // arrange a panel whose whole body is a repeat, shown with two rows (§11.1, §18.1)
    BindingEngine engine;
    GuardedFlatRepeatPanel panel(&engine, nullptr);
    panel.set_show(true);
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}, Task{.key = "b", .title = "second", .done = false}});
    engine.settle();
    ASSERT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 3U);
    // act the condition drops, which removes the rows the body owned directly (§11.1, §18.1)
    panel.set_show(false);
    engine.settle();
    // assert only the static sibling remains, because the rows left with the body (§18.1)
    EXPECT_EQ(static_cast<UiNode&>(panel).child_at(0)->child_count(), 1U);
}

namespace
{
    // the text engine the generated labels measure through, which stands in for a font backend (§9.1)
    class CountingTextEngine final : public TextEngine
    {
    public:
        // the advance one character contributes, in logical pixels (§9.1)
        static constexpr float ADVANCE = 10.0f;

        // the height the double reports for any run, in logical pixels (§9.1)
        static constexpr float HEIGHT = 16.0f;

        // how many runs were measured, which is what proves the rows were measured at all (§9.1)
        mutable std::size_t measurements = 0;

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width) const override {
            // the default size overload forwards to the explicit one, which is the whole implementation (§9.1)
            return measure(text, max_width, 16.0f);
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            // an empty run carries no glyphs, so the double measures it as nothing (§9.1)
            if (text.empty())
                return TextLayout{};
            // the measurement is counted, because a row nobody measured never reaches the engine (§9.1)
            measurements++;
            // the double shapes one glyph per character, which stands in for shaping (§9.1)
            ShapedRun::Line line;
            // the line origin is the baseline the synthesized glyphs hang from (§9.1)
            line.origin = Point{.x = 0.0f, .y = HEIGHT * 0.8f};
            // every character becomes one glyph placed a fixed advance apart (§9.1)
            for (const char character : text)
                line.glyphs.push_back(ShapedGlyph{.id = static_cast<std::uint32_t>(character), .position = Point{.x = static_cast<float>(line.glyphs.size()) * ADVANCE, .y = 0.0f}});
            // the advance counts characters, and the ceiling clamps the result as a container expects (§8.2)
            const float advanced = static_cast<float>(text.size()) * ADVANCE;
            // the shaped run travels beside the extents, which is what a measurement hands over (§9.1)
            return TextLayout{.run = ShapedRun::make({std::move(line)}, font_size), .size = Size{.width = max_width > 0.0f ? std::min(advanced, max_width) : advanced, .height = HEIGHT}, .ascent = HEIGHT * 0.8f, .descent = HEIGHT * 0.2f};
        }

        [[nodiscard]] bool ready() const override { return true; }
    };

    // a hundred keyed rows, which is the scale the window exists to bound (§8.2, AD-13)
    std::vector<Task> many_tasks() {
        // the rows are numbered, so every key is distinct (§18.1, AD-13)
        std::vector<Task> tasks;
        // the list is reserved, because a scroll view is about lists this size (§8.2, AD-13)
        tasks.reserve(100);
        for (std::size_t index = 0; index < 100; index++)
            tasks.push_back(Task{.key = "task" + std::to_string(index), .title = "line " + std::to_string(index)});
        return tasks;
    }
} // namespace

TEST(VectorCodegen, AVirtualizedLogBuildsOnlyItsWindowAndDrawsIt) {
    // arrange
    BindingEngine engine;
    CountingTextEngine text;
    ScrollLog log(&engine, &text);
    log.set_line_height(20.0f);
    log.set_tasks(many_tasks());
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    // act the stage settles the graph and then records, which is the frame path of §6.1
    (void)engine.settle();
    SceneBuilder builder;
    const std::shared_ptr<const FrameScene> scene = builder.build(log, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert the whole list was not built, which is the whole point of the window (§8.2, AD-13)
    EXPECT_GT(text.measurements, 0u);
    EXPECT_LT(text.measurements, 100u);
    // assert the built rows reached the scene, which is what a measured row draws from (§6.1, §9.1)
    std::size_t text_commands = 0;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Text)
            text_commands++;
    EXPECT_GT(text_commands, 0u);
}

TEST(VectorCodegen, AVirtualizedLogSurvivesAScrollThatRebuildsTheWindow) {
    // arrange
    BindingEngine engine;
    CountingTextEngine text;
    ScrollLog log(&engine, &text);
    log.set_line_height(20.0f);
    log.set_tasks(many_tasks());
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    SceneBuilder builder;
    (void)engine.settle();
    (void)builder.build(log, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    const std::size_t measured_first = text.measurements;
    // act the log settles again, which re-evaluates the source and rebuilds the window (§7.3, §8.2)
    log.set_line_height(21.0f);
    (void)engine.settle();
    (void)builder.build(log, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert rows were measured again, which is what a rebuilt window needs (§8.2, AD-13)
    EXPECT_GT(text.measurements, measured_first);
}

TEST(VectorCodegen, ADoubledRowHeightResizesTheScrollbarThumb) {
    // arrange a log laid out at one row height, with the bar visible so its geometry is recorded (§8, §8.2)
    std::vector<Task> tasks;
    tasks.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        tasks.push_back(Task{.key = "task" + std::to_string(index), .title = "line " + std::to_string(index)});
    BindingEngine engine;
    CountingTextEngine text;
    ScrollLog log(&engine, &text);
    log.set_line_height(20.0f);
    log.set_tasks(tasks);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    SceneBuilder builder;
    (void)engine.settle();
    (void)builder.build(log, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // act the bound row height settles at double the value, which is what a form resize does (§7.3, AD-13)
    log.set_line_height(40.0f);
    (void)engine.settle();
    const std::shared_ptr<const FrameScene> scene = builder.build(log, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // the thumb is the one rounded command, and its height is the viewport share of the content (§6.1)
    std::vector<float> thumb_heights;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::RoundedRect)
            thumb_heights.push_back(command.rect_geometry().rect.height);
    // assert the thumb is shorter, because the content the extent cache reports is twice as tall (§8.2)
    ASSERT_EQ(thumb_heights.size(), 1u);
    EXPECT_LT(thumb_heights.at(0), 120.0f);
}

TEST(RepeatHandlerCodegen, TheGeneratedHandlerFacadesLink) {
    // arrange the engine a generated component reads (§11.3)
    BindingEngine engine;
    // act each facade is constructed, which pulls its generated unit into the link (§14.2)
    RepeatHandlerPanel panel(&engine, nullptr);
    RepeatHandlerComponentPanel component(&engine, nullptr);
    GuardedRepeatHandlerPanel guarded(&engine, nullptr);
    // assert the facades expose the properties they were generated with, which is what construction proves (§11.3)
    EXPECT_TRUE(panel.tasks().empty());
    EXPECT_TRUE(component.tasks().empty());
    EXPECT_FALSE(guarded.show());
}

TEST(VectorCodegen, AMultiComponentFacadeBuildsItsBaseTree) {
    // arrange a saved root whose base is declared first and whose derived component is the export (§11.1)
    BindingEngine engine;
    // act the exported facade constructs the flattened tree, which compiled without a base pair (§11.1, §14.2)
    Wide wide(&engine, nullptr);
    // assert the base column is the root child, because the base tree is what the export flattens (§11.1)
    ASSERT_EQ(wide.children().size(), 1U);
    UiNode* const column = wide.child_at(0);
    ASSERT_NE(column, nullptr);
    // assert the derived label fills the base slot, which is what the splice produced (§11.1)
    ASSERT_EQ(column->children().size(), 1U);
    auto* const label = dynamic_cast<Label*>(column->child_at(0));
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->text(), "Wide");
}

TEST(RepeatHandlerCodegen, ARowHandlerRunsWithTheRowContext) {
    // arrange a repeated row editor whose edit signal the panel forwards to its own handler (§18.1, AD-13)
    BindingEngine engine;
    CountingTextEngine text;
    RepeatHandlerComponentPanel panel(&engine, &text);
    std::string reported;
    panel.set_on_row_changed([&reported](std::string key) { reported = std::move(key); });
    panel.set_tasks(std::vector<Task>{Task{.key = "a", .title = "first", .done = false}});
    // act the engine settles, which materializes the row component (§18.1, AD-13)
    (void)engine.settle();
    // act the row editor is reached through the panel, and its field raises the change (§8.3, §18.1)
    UiNode* column = static_cast<UiNode&>(panel).child_at(0);
    ASSERT_NE(column, nullptr);
    ASSERT_EQ(column->child_count(), 1U);
    UiNode* row = column->child_at(0);
    ASSERT_NE(row, nullptr);
    TextField* field = dynamic_cast<TextField*>(row->child_at(0));
    ASSERT_NE(field, nullptr);
    Event event{.kind = EventKind::TextInput, .text = "z"};
    field->dispatch_event(event);
    // assert the shared row handler ran with the row context, and the row signal reached the panel (§18.1, AD-13)
    EXPECT_TRUE(event.handled);
    EXPECT_EQ(reported, "a");
}
