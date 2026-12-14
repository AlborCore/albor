#include <memory>

#include <gtest/gtest.h>

#include "albor/i18n/locale.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/grid_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/layout/sized_box_layout.h"
#include "albor/ui/ui_node.h"

using namespace albor;

namespace
{
    // the node test double, which reports a fixed extent and records what it was arranged to (§8.2)
    class FixedNode final : public UiNode
    {
    public:
        // the extent this node reports when it measures itself (§8.2)
        Size intrinsic{10.0f, 10.0f};

        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the intrinsic extent is clamped into the offered constraints, which is what a node does (§8.2)
            out_size = constraints.constrain(intrinsic);
            // the measured extent is what the arrange pass reads (§8.2)
            m_measured_size = out_size;
        }
    };
} // namespace

TEST(ReadingDirectionChecks, RowMirrorsItsChildrenInARightToLeftDirection) {
    // arrange
    RowLayout row;
    row.set_gap(5.0f);
    row.set_reading_direction(ReadingDirection::RightToLeft);
    auto first = std::make_unique<FixedNode>();
    auto second = std::make_unique<FixedNode>();
    auto third = std::make_unique<FixedNode>();
    first->intrinsic = Size{10.0f, 10.0f};
    second->intrinsic = Size{20.0f, 10.0f};
    third->intrinsic = Size{30.0f, 10.0f};
    FixedNode* first_ptr = first.get();
    FixedNode* second_ptr = second.get();
    FixedNode* third_ptr = third.get();
    row.add_child(std::move(first));
    row.add_child(std::move(second));
    row.add_child(std::move(third));
    Size measured{};
    // act
    row.measure(SizeConstraints::unconstrained(), measured);
    row.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_FLOAT_EQ(first_ptr->bounds().x, 190.0f);
    EXPECT_FLOAT_EQ(second_ptr->bounds().x, 165.0f);
    EXPECT_FLOAT_EQ(third_ptr->bounds().x, 130.0f);
    EXPECT_FLOAT_EQ(first_ptr->bounds().height, 60.0f);
}

TEST(ReadingDirectionChecks, ColumnSwapsStartAndEndAcrossTheReadingDirection) {
    // arrange
    ColumnLayout column;
    column.set_reading_direction(ReadingDirection::RightToLeft);
    auto start = std::make_unique<FixedNode>();
    auto end = std::make_unique<FixedNode>();
    start->intrinsic = Size{10.0f, 10.0f};
    end->intrinsic = Size{20.0f, 10.0f};
    start->set_horizontal_align(Align::Start);
    end->set_horizontal_align(Align::End);
    FixedNode* start_ptr = start.get();
    FixedNode* end_ptr = end.get();
    column.add_child(std::move(start));
    column.add_child(std::move(end));
    Size measured{};
    // act
    column.measure(SizeConstraints::unconstrained(), measured);
    column.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(start_ptr->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(end_ptr->bounds().x, 0.0f);
    EXPECT_FLOAT_EQ(start_ptr->bounds().y, 0.0f);
    EXPECT_FLOAT_EQ(end_ptr->bounds().y, 10.0f);
}

TEST(ReadingDirectionChecks, GridFlowsItsColumnsFromTheRight) {
    // arrange
    GridLayout grid;
    grid.set_columns(std::size_t{2}, std::size_t{2});
    grid.set_reading_direction(ReadingDirection::RightToLeft);
    FixedNode* children[4] = {};
    for (std::size_t index = 0; index < 4; index++) {
        auto child = std::make_unique<FixedNode>();
        child->intrinsic = Size{10.0f, 10.0f};
        child->set_horizontal_align(Align::Start);
        child->set_vertical_align(Align::Start);
        children[index] = child.get();
        grid.add_child(std::move(child));
    }
    Size measured{};
    // act
    grid.measure(SizeConstraints::unconstrained(), measured);
    grid.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // assert
    EXPECT_FLOAT_EQ(children[0]->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(children[1]->bounds().x, 40.0f);
    EXPECT_FLOAT_EQ(children[2]->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(children[3]->bounds().x, 40.0f);
    EXPECT_FLOAT_EQ(children[0]->bounds().y, 0.0f);
    EXPECT_FLOAT_EQ(children[2]->bounds().y, 50.0f);
}

TEST(ReadingDirectionChecks, AGridSpanKeepsItsExtentFromTheRight) {
    // arrange
    GridLayout grid;
    grid.set_columns(std::size_t{3}, std::size_t{1});
    grid.set_reading_direction(ReadingDirection::RightToLeft);
    auto child = std::make_unique<FixedNode>();
    child->intrinsic = Size{10.0f, 10.0f};
    child->set_vertical_align(Align::Start);
    FixedNode* child_ptr = child.get();
    grid.add_child(std::move(child));
    ASSERT_TRUE(grid.set_span(0, GridSpan{.columns = 2, .rows = 1}));
    Size measured{};
    // act
    grid.measure(SizeConstraints::unconstrained(), measured);
    grid.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(child_ptr->bounds().x, 40.0f);
    EXPECT_FLOAT_EQ(child_ptr->bounds().width, 80.0f);
}

TEST(ReadingDirectionChecks, SizedBoxPlacesStartAndEndAgainstTheReadingDirection) {
    // arrange
    SizedBoxLayout start_box;
    start_box.set_reading_direction(ReadingDirection::RightToLeft);
    auto start = std::make_unique<FixedNode>();
    start->intrinsic = Size{10.0f, 10.0f};
    start->set_horizontal_align(Align::Start);
    FixedNode* start_ptr = start.get();
    start_box.add_child(std::move(start));
    SizedBoxLayout end_box;
    end_box.set_reading_direction(ReadingDirection::RightToLeft);
    auto end = std::make_unique<FixedNode>();
    end->intrinsic = Size{10.0f, 10.0f};
    end->set_horizontal_align(Align::End);
    FixedNode* end_ptr = end.get();
    end_box.add_child(std::move(end));
    Size measured{};
    // act
    start_box.measure(SizeConstraints::unconstrained(), measured);
    start_box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    end_box.measure(SizeConstraints::unconstrained(), measured);
    end_box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(start_ptr->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(end_ptr->bounds().x, 0.0f);
}

TEST(ReadingDirectionChecks, ADirectionSetOnTheRootReachesALaterChild) {
    // arrange
    UiNode root;
    root.set_reading_direction(ReadingDirection::RightToLeft);
    auto row = std::make_unique<RowLayout>();
    auto child = std::make_unique<FixedNode>();
    child->intrinsic = Size{10.0f, 10.0f};
    FixedNode* child_ptr = child.get();
    row->add_child(std::move(child));
    RowLayout* row_ptr = row.get();
    root.add_child(std::move(row));
    Size measured{};
    // act
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_EQ(row_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_EQ(child_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_FLOAT_EQ(child_ptr->bounds().x, 190.0f);
}

TEST(ReadingDirectionChecks, ADirectionSetOnTheRootReachesAnOverlay) {
    // arrange
    UiNode root;
    root.set_reading_direction(ReadingDirection::RightToLeft);
    auto overlay = std::make_unique<RowLayout>();
    auto child = std::make_unique<FixedNode>();
    child->intrinsic = Size{10.0f, 10.0f};
    FixedNode* child_ptr = child.get();
    overlay->add_child(std::move(child));
    RowLayout* overlay_ptr = overlay.get();
    root.add_overlay(std::move(overlay));
    Size measured{};
    // act
    overlay_ptr->measure(SizeConstraints::unconstrained(), measured);
    overlay_ptr->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_EQ(overlay_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_EQ(child_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_FLOAT_EQ(child_ptr->bounds().x, 190.0f);
    // act
    root.set_reading_direction(ReadingDirection::LeftToRight);
    // assert
    EXPECT_EQ(overlay_ptr->reading_direction(), ReadingDirection::LeftToRight);
    // act
    root.set_reading_direction(ReadingDirection::RightToLeft);
    // assert
    EXPECT_EQ(overlay_ptr->reading_direction(), ReadingDirection::RightToLeft);
}

TEST(ReadingDirectionChecks, ADirectionSetOnTheRootReachesAnInsertedChild) {
    // arrange
    UiNode root;
    root.set_reading_direction(ReadingDirection::RightToLeft);
    auto row = std::make_unique<RowLayout>();
    auto child = std::make_unique<FixedNode>();
    child->intrinsic = Size{10.0f, 10.0f};
    FixedNode* child_ptr = child.get();
    row->add_child(std::move(child));
    RowLayout* row_ptr = row.get();
    root.insert_child(0, std::move(row));
    Size measured{};
    // act
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_EQ(row_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_EQ(child_ptr->reading_direction(), ReadingDirection::RightToLeft);
    EXPECT_FLOAT_EQ(child_ptr->bounds().x, 190.0f);
}

TEST(ReadingDirectionChecks, CenterAndStretchKeepTheirMeaningInARightToLeftRow) {
    // arrange
    RowLayout row;
    row.set_reading_direction(ReadingDirection::RightToLeft);
    auto centered = std::make_unique<FixedNode>();
    auto stretched = std::make_unique<FixedNode>();
    centered->intrinsic = Size{20.0f, 10.0f};
    stretched->intrinsic = Size{10.0f, 10.0f};
    centered->set_horizontal_align(Align::Center);
    stretched->set_horizontal_align(Align::Stretch);
    FixedNode* centered_ptr = centered.get();
    FixedNode* stretched_ptr = stretched.get();
    row.add_child(std::move(centered));
    row.add_child(std::move(stretched));
    Size measured{};
    // act
    row.measure(SizeConstraints::unconstrained(), measured);
    row.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_FLOAT_EQ(centered_ptr->bounds().x, 95.0f);
    EXPECT_FLOAT_EQ(stretched_ptr->bounds().x, 0.0f);
    EXPECT_FLOAT_EQ(stretched_ptr->bounds().width, 180.0f);
}

TEST(ReadingDirectionChecks, TheSameContentMirrorsUnderAnRtlLocale) {
    // arrange
    i18n::set_locale("en");
    RowLayout left_to_right;
    left_to_right.set_gap(5.0f);
    left_to_right.set_reading_direction(i18n::direction());
    FixedNode* left_first = nullptr;
    FixedNode* left_second = nullptr;
    FixedNode* left_third = nullptr;
    for (const float width : {10.0f, 20.0f, 30.0f}) {
        auto child = std::make_unique<FixedNode>();
        child->intrinsic = Size{.width = width, .height = 10.0f};
        FixedNode* raw = child.get();
        left_to_right.add_child(std::move(child));
        if (left_first == nullptr)
            left_first = raw;
        else if (left_second == nullptr)
            left_second = raw;
        else
            left_third = raw;
    }
    Size measured{};
    // act
    left_to_right.measure(SizeConstraints::unconstrained(), measured);
    left_to_right.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    i18n::set_locale("ar");
    RowLayout right_to_left;
    right_to_left.set_gap(5.0f);
    right_to_left.set_reading_direction(i18n::direction());
    FixedNode* right_first = nullptr;
    FixedNode* right_second = nullptr;
    FixedNode* right_third = nullptr;
    for (const float width : {10.0f, 20.0f, 30.0f}) {
        auto child = std::make_unique<FixedNode>();
        child->intrinsic = Size{.width = width, .height = 10.0f};
        FixedNode* raw = child.get();
        right_to_left.add_child(std::move(child));
        if (right_first == nullptr)
            right_first = raw;
        else if (right_second == nullptr)
            right_second = raw;
        else
            right_third = raw;
    }
    right_to_left.measure(SizeConstraints::unconstrained(), measured);
    right_to_left.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 60.0f}));
    // assert
    EXPECT_FLOAT_EQ(left_first->bounds().x, 0.0f);
    EXPECT_FLOAT_EQ(left_second->bounds().x, 15.0f);
    EXPECT_FLOAT_EQ(left_third->bounds().x, 40.0f);
    EXPECT_FLOAT_EQ(right_first->bounds().x, 190.0f);
    EXPECT_FLOAT_EQ(right_second->bounds().x, 165.0f);
    EXPECT_FLOAT_EQ(right_third->bounds().x, 130.0f);
    i18n::set_locale("en");
}
