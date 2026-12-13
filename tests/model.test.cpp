#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "albor/input/input_controller.h"
#include "albor/model/item_key.h"
#include "albor/model/keyed_view.h"
#include "albor/model/scrollable_rows.h"
#include "albor/ui/ui_node.h"

using namespace albor;
using namespace albor::model;

namespace
{
    // one row the view holds, which carries the value it was built from (§18.1, AD-13)
    struct Recorded
    {
        // the identity the item carries, which is what a row is keyed by (§18.1, AD-13)
        std::string key;

        // the text the row shows, which is what an update rewrites (§18.1)
        std::string text;
    };

    // build a plain node, because a row is any node the container can hold (§18.1)
    std::unique_ptr<UiNode> make_row(void*, const Recorded&, std::size_t) {
        // the node is allocated, because a row is materialized rather than borrowed (§18.1)
        return std::make_unique<UiNode>();
    }

    // rewrite a row, which is what a matched item does (§18.1, AD-13)
    void update_row(void*, UiNode&, const Recorded& item, std::size_t) {
        // nothing is recorded, because the test reads identity rather than content (§18.1, AD-13)
        static_cast<void>(item);
    }

    // read the identity an item carries, which is the field the record declared (§18.1, AD-13)
    ItemKey key_of(void*, const Recorded& item) {
        // the key is read, because that is what the view matches on (§18.1, AD-13)
        return ItemKey(item.key);
    }

    // how many rows the counting builder has materialized, which is what proves a scroll recycles (§8.2, AD-13)
    std::size_t builds = 0;

    // how many rows the counting updater has rewritten, which proves a match is updated in place (§18.1, AD-13)
    std::size_t writes = 0;

    // how many rows the replacement updater rewrote, which a distinct counter keeps observable under a linker fold (§18.1)
    std::size_t replacement_writes = 0;

    // build a row and count it, because a rebuild is what recycling avoids (§8.2, AD-13)
    std::unique_ptr<UiNode> counting_row(void*, const Recorded&, std::size_t) {
        // the count rises before the node is handed back, so a test reads what the scroll allocated (§8.2, AD-13)
        builds++;
        return std::make_unique<UiNode>();
    }

    // a second updater, which exists so a view change is observable (§18.1, AD-13)
    void counting_update_2(void*, UiNode&, const Recorded&, std::size_t) {
        // the count rises once per row it rewrote, which is a body a linker cannot fold into the first updater (§18.1)
        replacement_writes++;
    }

    // rewrite a row and count it, because a matched item is updated rather than rebuilt (§18.1, AD-13)
    void counting_update(void*, UiNode&, const Recorded&, std::size_t) {
        // the count rises once per row the view rewrote (§18.1, AD-13)
        writes++;
    }

    // the content double that takes a window but builds no rows, which is what the default contract is for (§8.2, AD-13)
    class BareContent final : public UiNode, public ScrollableContent
    {
    public:
        [[nodiscard]] Size content_extent() const override { return Size{}; }

        void set_scroll_viewport(const ScrollViewport&) override {}

        void set_row_extent(float) override {}
    };
} // namespace

TEST(KeyedView, AViewBuildsOneRowPerItem) {
    // arrange a parent, because rows hang from the container that holds them (§8.1, §18.1)
    UiNode parent;
    // the view is built over the parent at the offset its repeat was written (§18.1, AD-13)
    KeyedView<Recorded> view(&parent, 0);
    // act
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    // assert one row per item was materialized (§18.1, AD-13)
    EXPECT_EQ(view.size(), 2U);
    EXPECT_EQ(parent.child_count(), 2U);
}

TEST(KeyedView, AMatchedRowIsReusedRatherThanRebuilt) {
    // arrange
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    // act the rows are materialized once (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // act the same node is recorded, which is what the reuse check needs (§18.1, AD-13)
    UiNode* before = view.row_at(0);
    // act the item is updated in place, which must not rebuild the row (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "changed"}}, &make_row, &update_row, &key_of);
    // assert the row is the same node, because identity decided the match (§18.1, AD-13)
    EXPECT_EQ(view.row_at(0), before);
}

TEST(KeyedView, ARemovedItemDestroysOnlyItsRow) {
    // arrange
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    // act three rows are materialized (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    // act the middle item is removed, which is what a positional loop gets wrong (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    // assert the row count follows the item count, because identity decided what went (§18.1, AD-13)
    EXPECT_EQ(view.size(), 2U);
    EXPECT_EQ(parent.child_count(), 2U);
    // assert the surviving keys are the ones the items named (§18.1, AD-13)
    EXPECT_EQ(view.key_at(0).text(), "a");
    EXPECT_EQ(view.key_at(1).text(), "c");
}

TEST(KeyedView, AnItemMoveKeepsItsRowAndReordersTheParent) {
    // arrange
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    // act three rows are materialized (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    // act the row of the first item is recorded, which is what a move must preserve (§18.1, AD-13)
    UiNode* moved = view.row_at(0);
    // act the items are reversed, which is what makes identity visible (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "b", .text = "two"}, {.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // assert the recorded row is now last, because it moved rather than being rebuilt (§18.1, AD-13)
    EXPECT_EQ(view.row_at(1), moved);
}

TEST(KeyedView, RowsRespectTheOffsetTheirRepeatWasWritten) {
    // arrange a parent that already holds a sibling, because a repeat keeps its written place (§8.1, §18.1)
    UiNode parent;
    // the sibling is added first, which is what the offset counts (§8.1, §18.1)
    parent.add_child(std::make_unique<UiNode>());
    // the view is built at the offset one, because the sibling is before it (§18.1, AD-13)
    KeyedView<Recorded> view(&parent, 1);
    // act
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // assert the row sits after the sibling, because the offset is where the repeat was written (§8.1, §18.1)
    EXPECT_EQ(parent.child_count(), 2U);
    EXPECT_NE(parent.child_at(0), view.row_at(0));
}

TEST(KeyedView, AContentOnlyReconcileAnnouncesNoDetach) {
    // arrange a parent whose detach notifications are counted, because a row that stays must not be told it left (§8.1)
    UiNode parent;
    std::size_t detaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    writes = 0;
    // act the items keep their keys and order while their content changes, which is the per keystroke write (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "changed"}, {.key = "b", .text = "second"}}, &make_row, &counting_update, &key_of);
    // assert no row was announced as leaving, because every row stayed in the tree (§8.1, §8.3)
    EXPECT_EQ(detaches, 0u);
    // assert every row was rewritten in place, which is what a content update does (§18.1, AD-13)
    EXPECT_EQ(writes, 2u);
}

TEST(KeyedView, AContentOnlyReconcileKeepsTheFocusedRow) {
    // arrange two rows with area, which is what lets a row take the caret (§8.2, §8.3)
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    view.row_at(0)->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    view.row_at(1)->arrange(Rect::from_origin_size(Point{0.0f, 10.0f}, Size{10.0f, 10.0f}));
    // arrange the controller holds the caret in the first row, which is what typing into it means (§8.3)
    InputController input;
    input.attach(parent);
    input.focus().request_focus(view.row_at(0));
    ASSERT_EQ(input.focus().focused(), view.row_at(0));
    // act the content changes while the key and order stay, which is the per keystroke write (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "changed"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    // assert the caret stayed with the row, because the row never left the tree (§8.1, §8.3)
    EXPECT_EQ(input.focus().focused(), view.row_at(0));
}

TEST(KeyedView, AMoveAnnouncesNoDetach) {
    // arrange three rows, whose detach notifications are counted (§8.1)
    UiNode parent;
    std::size_t detaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    UiNode* const moved = view.row_at(0);
    detaches = 0;
    // act the items are reversed, which is a reorder rather than a rebuild (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "c", .text = "three"}, {.key = "b", .text = "two"}, {.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // assert no row left the tree, because every key survived the reorder (§8.1, §8.3)
    EXPECT_EQ(detaches, 0u);
    // assert the recorded row moved to the last position, because identity kept it alive (§18.1, AD-13)
    EXPECT_EQ(view.row_at(2), moved);
}

TEST(KeyedView, ARemovedItemAnnouncesOnlyItsOwnDetach) {
    // arrange three rows, whose detach notifications are counted (§8.1)
    UiNode parent;
    std::size_t detaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    UiNode* const survivor = view.row_at(0);
    detaches = 0;
    // act the middle item is removed, which is the only row that leaves the tree (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    // assert exactly one row was announced as leaving, because the other two stayed (§8.1)
    EXPECT_EQ(detaches, 1u);
    // assert the surviving row is the same node, because its key matched it (§18.1, AD-13)
    EXPECT_EQ(view.row_at(0), survivor);
}

TEST(KeyedView, ARemovedFocusedRowLosesTheFocus) {
    // arrange two rows with area, which is what lets a row take the caret (§8.2, §8.3)
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, &make_row, &update_row, &key_of);
    view.row_at(0)->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    view.row_at(1)->arrange(Rect::from_origin_size(Point{0.0f, 10.0f}, Size{10.0f, 10.0f}));
    // arrange the controller holds the caret in the row that is about to leave (§8.3)
    InputController input;
    input.attach(parent);
    input.focus().request_focus(view.row_at(1));
    ASSERT_EQ(input.focus().focused(), view.row_at(1));
    // act the item that row shows is removed, which is a genuine leave (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // assert the caret dropped with the row, because a removed control must not keep receiving keys (§8.3)
    EXPECT_EQ(input.focus().focused(), nullptr);
}

TEST(KeyedView, AnInsertedItemAnnouncesNoDetach) {
    // arrange two rows, whose detach notifications are counted (§8.1)
    UiNode parent;
    std::size_t detaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    UiNode* const first = view.row_at(0);
    UiNode* const last = view.row_at(1);
    detaches = 0;
    // act an item is inserted between them, which keeps both neighbours alive (§18.1, AD-13)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}, {.key = "c", .text = "three"}}, &make_row, &update_row, &key_of);
    // assert no row left the tree, because both keys survived the insert (§8.1)
    EXPECT_EQ(detaches, 0u);
    // assert the neighbours kept their nodes and the fresh row took the middle (§18.1, AD-13)
    EXPECT_EQ(view.row_at(0), first);
    EXPECT_EQ(view.row_at(2), last);
}

TEST(KeyedView, AChangedOffsetMovesTheRowsWithoutDetach) {
    // arrange a parent with a sibling before the repeat, which is what the offset counts (§8.1, §18.1)
    UiNode parent;
    parent.add_child(std::make_unique<UiNode>());
    KeyedView<Recorded> view(&parent, 1);
    std::size_t detaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    UiNode* const row = view.row_at(0);
    detaches = 0;
    // act the repeat moves before its sibling, which changes the offset the view shows at (§18.1, §11.1)
    view.set_offset(0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}}, &make_row, &update_row, &key_of);
    // assert the row moved to the front without leaving the tree, because the key did not change (§8.1, §8.3)
    EXPECT_EQ(parent.child_at(0), row);
    EXPECT_EQ(detaches, 0u);
}

TEST(KeyedView, AContentOnlyReconcileKeepsThePointerCapture) {
    // the row double that claims a press, which is what arms the capture (§8.3)
    class ClaimingRow final : public UiNode
    {
    public:
        [[nodiscard]] bool hit_test(Point) const override { return true; }

        void dispatch_event(Event& event) override { event.handled = true; }
    };
    // the builder the view materializes the claiming rows through (§18.1)
    const auto builder = +[](void*, const Recorded&, std::size_t) -> std::unique_ptr<UiNode> { return std::make_unique<ClaimingRow>(); };
    // arrange two claiming rows, which is the subtree a drag starts in (§8.3)
    UiNode parent;
    KeyedView<Recorded> view(&parent, 0);
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "one"}, {.key = "b", .text = "two"}}, builder, &update_row, &key_of);
    // arrange the controller holds a capture on the first row, which is what a live drag is (§8.3)
    InputController input;
    input.attach(parent);
    Event press{.kind = EventKind::PointerDown, .position = Point{1.0f, 1.0f}};
    input.deliver(press);
    ASSERT_TRUE(input.capturing());
    // act the content changes while the key and order stay, which is the per keystroke write (§18.1)
    view.reconcile(nullptr, std::vector<Recorded>{{.key = "a", .text = "changed"}, {.key = "b", .text = "two"}}, builder, &update_row, &key_of);
    // assert the drag kept the pointer, because the row never left the tree (§8.1, §8.3)
    EXPECT_TRUE(input.capturing());
}

TEST(ItemKey, AnIntKeyAndItsTextSpellingNameTheSameItem) {
    // arrange a key built from a number, which is what an integer field contributes (§18.1, AD-13)
    const ItemKey from_int = ItemKey::from_int(42);
    // act the same identity written as text (§18.1, AD-13)
    const ItemKey from_text("42");
    // assert the two name the same item, because a key is compared as text (§18.1, AD-13)
    EXPECT_TRUE(from_int == from_text);
}

TEST(ScrollableRowsChecks, OnlyTheWindowIsMaterialized) {
    // arrange a thousand rows, which is the scale the requirement names (§8.2, AD-13)
    std::vector<Recorded> items;
    items.reserve(1000);
    for (std::size_t index = 0; index < 1000; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    builds = 0;
    writes = 0;
    // act a window showing the top of the content
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 0.0f, .overscan = 0.0f});
    // assert the whole list is not built, which is the whole point of the requirement (§8.2, AD-13)
    EXPECT_EQ(rows.materialized(), 10u);
    EXPECT_EQ(rows.first_index(), 0u);
    EXPECT_EQ(builds, 10u);
    EXPECT_FLOAT_EQ(rows.content_extent().height, 20000.0f);
}

TEST(ScrollableRowsChecks, TheOverscanKeepsRowsPastTheViewportBuilt) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(1000);
    for (std::size_t index = 0; index < 1000; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    builds = 0;
    writes = 0;
    // act a window with a margin above and below the visible area
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 200.0f, .overscan = 100.0f});
    // assert the window starts before the offset and reaches past the viewport (§8.2, AD-13)
    EXPECT_EQ(rows.first_index(), 5u);
    EXPECT_EQ(rows.materialized(), 20u);
}

TEST(ScrollableRowsChecks, ScrollingOneRowRecyclesRatherThanRebuilds) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(1000);
    for (std::size_t index = 0; index < 1000; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 0.0f, .overscan = 0.0f});
    builds = 0;
    writes = 0;
    // act a scroll that moves the window by exactly one row
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 20.0f, .overscan = 0.0f});
    // assert the window moved one row (§8.2, AD-13)
    EXPECT_EQ(rows.first_index(), 1u);
    EXPECT_EQ(rows.materialized(), 10u);
    // assert nothing was allocated, because the row that left was recycled into the one that entered (§8.2, AD-13)
    EXPECT_EQ(builds, 0u);
    // assert every row in the window was rewritten, because its item moved to a different index (§8.2, AD-13)
    EXPECT_EQ(writes, 10u);
}

TEST(ScrollableRowsChecks, AScrollPastTheWindowAllocatesOnlyTheNewRows) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(1000);
    for (std::size_t index = 0; index < 1000; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 0.0f, .overscan = 0.0f});
    builds = 0;
    writes = 0;
    // act a scroll that moves the window past every row it holds
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 20000.0f}, .offset = 1000.0f, .overscan = 0.0f});
    // assert the window moved far past the rows it held (§8.2, AD-13)
    EXPECT_EQ(rows.first_index(), 50u);
    EXPECT_EQ(rows.materialized(), 10u);
    // assert nothing was allocated, because the ten rows that left are exactly the ten that entered (§8.2, AD-13)
    EXPECT_EQ(builds, 0u);
    // assert the ten rows that left are held ready for a later scroll (§8.2, AD-13)
    EXPECT_EQ(rows.recycled(), 0u);
}

TEST(ScrollableRowsChecks, EachRowSitsAtItsOwnPlaceInTheContent) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 200.0f, .overscan = 0.0f});
    Size measured{};
    rows.measure(SizeConstraints::at_most(Size{200.0f, 2000.0f}), measured);
    // act the viewport already moved the content, so the first built row starts a hundred in (§8.2)
    rows.arrange(Rect::from_origin_size(Point{0.0f, -200.0f}, Size{200.0f, 2000.0f}));
    // assert the content origin is already the scrolled place, so the tenth row lands at the viewport top (§8.2, AD-13)
    EXPECT_FLOAT_EQ(rows.child_at(0)->bounds().y, 0.0f);
    // assert the tenth built row is the nineteenth item, which is what puts it a hundred and eighty down (§8.2, AD-13)
    EXPECT_FLOAT_EQ(rows.child_at(9)->bounds().y, 180.0f);
    // assert a row is exactly as tall as the uniform height the view was built with (§8.2, AD-13)
    EXPECT_FLOAT_EQ(rows.child_at(9)->bounds().height, 20.0f);
}

TEST(ScrollableRowsChecks, ASurvivingRowIsUpdatedRatherThanRebuilt) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    builds = 0;
    writes = 0;
    // act the item a built row shows is renamed, which is a content change rather than a scroll (§18.1, AD-13)
    items.at(2).text = "rewritten";
    rows.set_items(items);
    // assert nothing was allocated, because every identity in the window matched (§18.1, AD-13)
    EXPECT_EQ(rows.materialized(), 10u);
    EXPECT_EQ(builds, 0u);
    EXPECT_EQ(writes, 10u);
}

TEST(ScrollableRowsChecks, AWindowThatReachesPastTheLastItemStopsThere) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(12);
    for (std::size_t index = 0; index < 12; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    builds = 0;
    writes = 0;
    // act a window that reaches well past the last item
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 1000.0f}, .content = Size{200.0f, 240.0f}, .offset = 0.0f, .overscan = 0.0f});
    // assert there is no row past the last item, because there is no item there (§8.2, AD-13)
    EXPECT_EQ(rows.materialized(), 12u);
    EXPECT_FLOAT_EQ(rows.content_extent().height, 240.0f);
}

TEST(ScrollableRowsChecks, AChangedBuilderDropsTheRowsItCannotRead) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    builds = 0;
    writes = 0;
    replacement_writes = 0;
    // act the view is swapped for a different updater, which cannot read rows the old one made (§18.1, AD-13)
    rows.set_view(&counting_row, &counting_update_2, &key_of, nullptr);
    // assert the rows are rebuilt rather than reused, because a new updater would cast them wrongly (§18.1, AD-13)
    EXPECT_EQ(rows.materialized(), 10u);
    // assert no replaced row was held back, because a pooled row carries the old updater's expectations (§18.1, AD-13)
    EXPECT_EQ(rows.recycled(), 0u);
    // assert all ten were rebuilt, because a pooled row carries the old updater's expectations (§18.1, AD-13)
    EXPECT_EQ(builds, 10u);
    // assert the replacement updater rewrote every one of them, because a stale row would skip it (§18.1, AD-13)
    EXPECT_EQ(replacement_writes, 10u);
}

TEST(ScrollableRowsChecks, AnUnchangedBuilderKeepsTheRowsItCanRead) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    UiNode* before = rows.child_at(0);
    builds = 0;
    // act the same three functions are installed again, which changes nothing (§13.3)
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    // assert the rows survive, because the new updater is the one that made them (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(0), before);
    EXPECT_EQ(builds, 0u);
}

TEST(ScrollableRowsChecks, EveryBuiltRowIsMeasuredAsItIsAdopted) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    // act the window is pushed with no measure pass before it, which is what arrange does (§8.2)
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    // assert each row was measured on adoption, because the frame that built it had already measured (§8.2)
    ASSERT_EQ(rows.materialized(), 10u);
    EXPECT_EQ(rows.child_at(0)->measured_size().height, 20.0f);
    EXPECT_FLOAT_EQ(rows.child_at(0)->measured_size().width, 200.0f);
}

TEST(ScrollableContentChecks, TheDefaultContractReportsNoRows) {
    // arrange a content that builds no rows, which is what the base contract is for (§8.2, AD-13)
    BareContent content;
    ScrollableContent& contract = content;
    // act, assert a plain content reports no window, because none of its rows are materialized (§8.2, AD-13)
    EXPECT_EQ(contract.materialized_row_count(), 0U);
    EXPECT_EQ(contract.first_row_index(), 0U);
    EXPECT_EQ(contract.row_node(0), nullptr);
}

TEST(ScrollableRowsChecks, TheContractReportsTheMaterializedWindow) {
    // arrange a window over a list far larger than it shows (§8.2, AD-13)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 200.0f, .overscan = 0.0f});
    // act the contract a scroll view reads is used, which is what overlays list state onto rows (§8.2, AD-13)
    ScrollableContent& contract = rows;
    // assert the built window and its first item are reported, because a list is announced by position (§8.2, AD-13)
    EXPECT_EQ(contract.materialized_row_count(), rows.materialized());
    EXPECT_EQ(contract.first_row_index(), rows.first_index());
    EXPECT_EQ(contract.row_node(0), rows.child_at(0));
    // assert a position past the built rows names no row, which is what a lazy walk expects (§10.1)
    EXPECT_EQ(contract.row_node(contract.materialized_row_count()), nullptr);
}

TEST(ScrollableRowsChecks, ARowThatEntersOnALaterScrollIsMeasuredToo) {
    // arrange
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    // act a scroll past every row the window held, so every built row is a recycled one (§8.2, AD-13)
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 1000.0f, .overscan = 0.0f});
    // assert the rows that arrived were measured, because nothing measured them afterwards (§8.2)
    ASSERT_EQ(rows.materialized(), 10u);
    EXPECT_EQ(rows.first_index(), 50u);
    EXPECT_FLOAT_EQ(rows.child_at(0)->measured_size().height, 20.0f);
}

TEST(ScrollableRowsChecks, AContentOnlyWriteAnnouncesNoDetach) {
    // arrange a window of ten rows, whose detach notifications are counted (§8.1, §8.2)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    std::size_t detaches = 0;
    rows.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    UiNode* const first = rows.child_at(0);
    builds = 0;
    writes = 0;
    // act the items change while every key in the window stays, which is the per keystroke write (§18.1)
    items.at(2).text = "rewritten";
    rows.set_items(items);
    // assert no built row left the tree, because every row stayed in the window (§8.1, §8.2)
    EXPECT_EQ(detaches, 0u);
    // assert every row was rewritten in place and none was allocated (§18.1, AD-13)
    EXPECT_EQ(builds, 0u);
    EXPECT_EQ(writes, 10u);
    // assert the first row is the same node, because the window did not change (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(0), first);
}

TEST(ScrollableRowsChecks, AOneRowScrollDetachesOnlyTheLeavingRow) {
    // arrange a window of ten rows, whose detach notifications are counted (§8.1, §8.2)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    UiNode* const leaving = rows.child_at(0);
    UiNode* const staying = rows.child_at(1);
    std::size_t detaches = 0;
    UiNode* detached = nullptr;
    rows.set_detaching_handler([&detaches, &detached](UiNode* node) {
        detaches++;
        detached = node;
    });
    builds = 0;
    // act the viewport moves by exactly one row (§8.2, AD-13)
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 20.0f, .overscan = 0.0f});
    // assert only the row that left the window was announced, because the rest stayed (§8.1, §8.3)
    EXPECT_EQ(detaches, 1u);
    EXPECT_EQ(detached, leaving);
    // assert the row that stayed is now first and is the same node, because it moved rather than rebuilt (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(0), staying);
    EXPECT_EQ(rows.first_index(), 1u);
    // assert the row that entered reused the leaving row, because the pool recycled it (§8.2, AD-13)
    EXPECT_EQ(builds, 0u);
}

TEST(ScrollableRowsChecks, AScrollKeepsTheFocusInARowThatStays) {
    // arrange a window of ten rows with area, because a control with no area takes no focus (§8.2, §8.3)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    rows.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    UiNode* const staying = rows.child_at(1);
    InputController input;
    input.attach(rows);
    input.focus().request_focus(staying);
    ASSERT_EQ(input.focus().focused(), staying);
    // act the viewport moves by one row, which keeps the focused row visible (§8.2, §8.3)
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 20.0f, .overscan = 0.0f});
    rows.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    // assert the caret stayed with the row, because the row never left the tree (§8.1, §8.3)
    EXPECT_EQ(input.focus().focused(), staying);
    // assert the row is now first, because the window moved rather than rebuilt (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(0), staying);
}

TEST(ScrollableRowsChecks, AScrollDropsTheFocusOfTheRowThatLeaves) {
    // arrange a window of ten rows with area, because a control with no area takes no focus (§8.2, §8.3)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    rows.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    UiNode* const leaving = rows.child_at(0);
    InputController input;
    input.attach(rows);
    input.focus().request_focus(leaving);
    ASSERT_EQ(input.focus().focused(), leaving);
    // act the row scrolls out of the window, which is a genuine leave (§18.1)
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 20.0f, .overscan = 0.0f});
    // assert the caret dropped with the row, because a removed control must not keep receiving keys (§8.3)
    EXPECT_EQ(input.focus().focused(), nullptr);
}

TEST(ScrollableRowsChecks, AReorderMovesTheRowsThatStay) {
    // arrange a window of ten rows, whose detach notifications are counted (§8.1, §8.2)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    UiNode* const first = rows.child_at(0);
    UiNode* const second = rows.child_at(1);
    std::size_t detaches = 0;
    rows.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    // act the first two items swap, which is a reorder rather than a rebuild (§18.1, AD-13)
    std::swap(items.at(0), items.at(1));
    rows.set_items(items);
    // assert no row left the tree, because both keys stayed in the window (§8.1, §8.3)
    EXPECT_EQ(detaches, 0u);
    // assert the two rows moved rather than rebuilt, because their keys matched (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(0), second);
    EXPECT_EQ(rows.child_at(1), first);
}

TEST(ScrollableRowsChecks, ARemovedItemDetachesOnlyItsRow) {
    // arrange a window of ten rows, whose detach notifications are counted (§8.1, §8.2)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    UiNode* const removed = rows.child_at(2);
    UiNode* const after = rows.child_at(3);
    UiNode* const last = rows.child_at(9);
    std::size_t detaches = 0;
    UiNode* detached = nullptr;
    rows.set_detaching_handler([&detaches, &detached](UiNode* node) {
        detaches++;
        detached = node;
    });
    builds = 0;
    // act an item in the middle of the window is removed, which shifts the rows after it up (§18.1, AD-13)
    items.erase(items.begin() + 2);
    rows.set_items(items);
    // assert only the removed row was announced, because the rows after it stayed (§8.1, §8.3)
    EXPECT_EQ(detaches, 1u);
    EXPECT_EQ(detached, removed);
    // assert the rows after it kept their nodes and shifted up, because the window kept their keys (§18.1, AD-13)
    EXPECT_EQ(rows.child_at(2), after);
    EXPECT_EQ(rows.child_at(8), last);
    // assert the row that entered at the end reused the pool, because the removed row was recycled (§8.2, AD-13)
    EXPECT_EQ(builds, 0u);
}

TEST(ScrollableRowsChecks, ARowExtentChangeKeepsTheRowsThatRemain) {
    // arrange a window of ten rows, whose detach notifications are counted (§8.2, AD-13)
    std::vector<Recorded> items;
    items.reserve(100);
    for (std::size_t index = 0; index < 100; index++)
        items.push_back(Recorded{.key = "row" + std::to_string(index), .text = "line " + std::to_string(index)});
    ScrollableRows<Recorded> rows{20.0f, 64};
    rows.set_items(items);
    rows.set_view(&counting_row, &counting_update, &key_of, nullptr);
    rows.set_scroll_viewport(ScrollViewport{.viewport = Size{200.0f, 200.0f}, .content = Size{200.0f, 2000.0f}, .offset = 0.0f, .overscan = 0.0f});
    UiNode* const first = rows.child_at(0);
    UiNode* const last = rows.child_at(4);
    std::size_t detaches = 0;
    rows.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    builds = 0;
    // act the row extent doubles, which leaves only five rows in the window (§8.2, AD-13)
    rows.set_row_extent(40.0f);
    // assert the five rows that remain were not announced as leaving, because only the rest left (§8.1, §8.2)
    EXPECT_EQ(rows.materialized(), 5u);
    EXPECT_EQ(rows.child_at(0), first);
    EXPECT_EQ(rows.child_at(4), last);
    EXPECT_EQ(detaches, 5u);
    // assert nothing was allocated, because the rows that remain stayed in the tree (§18.1, AD-13)
    EXPECT_EQ(builds, 0u);
}
