#include <algorithm>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

#include <gtest/gtest.h>

#include "albor/runtime/binding_engine.h"
#include "albor/text/text_engine.h"
#include "albor/ui/ui_node.h"
#include "albor/widgets/menu_bar.h"
#include "albor/widgets/panel.h"
#include "albor/widgets/radio_button.h"
#include "albor/widgets/radio_group.h"
#include "albor/widgets/scroll_view.h"
#include "albor/widgets/tab_page.h"
#include "albor/widgets/tab_view.h"
#include "albor/widgets/tool_bar.h"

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

    // the text engine test double, which measures one fixed advance per byte so a container test needs no face (§9.1)
    class StubTextEngine final : public TextEngine
    {
    public:
        // the advance one byte of text contributes, in logical pixels (§9.1)
        static constexpr float ADVANCE = 10.0f;

        // the height the double reports for any run, in logical pixels (§9.1)
        static constexpr float HEIGHT = 16.0f;

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width) const override {
            // the default size overload forwards to the explicit one, which is the whole implementation (§9.1)
            return measure(text, max_width, DEFAULT_FONT_SIZE);
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            // an empty run carries no glyph, so the double measures it as nothing (§9.1)
            if (text.empty())
                return TextLayout{};
            // the line is synthesized at the fixed advance the double promises (§9.1)
            ShapedRun::Line line;
            line.origin = Point{.x = 0.0f, .y = HEIGHT * 0.8f};
            line.start_byte = 0;
            line.end_byte = text.size();
            line.ascent = HEIGHT * 0.8f;
            line.descent = HEIGHT * 0.2f;
            // every byte becomes one glyph placed a fixed advance apart (§9.1)
            for (const char character : text)
                line.glyphs.push_back(ShapedGlyph{.id = static_cast<std::uint32_t>(character), .position = Point{.x = static_cast<float>(line.glyphs.size()) * ADVANCE, .y = 0.0f}, .cluster = static_cast<std::uint32_t>(line.glyphs.size())});
            // the advance counts bytes, which is the whole run on one line (§9.1)
            const float advanced = static_cast<float>(text.size()) * ADVANCE;
            // the line width is what a run query resolves against (§9.1)
            line.width = advanced;
            // the shaped run travels beside the extents, which is what a measurement hands over (§9.1)
            return TextLayout{.run = ShapedRun::make({std::move(line)}, font_size), .size = Size{.width = max_width > 0.0f ? std::min(advanced, max_width) : advanced, .height = HEIGHT}, .ascent = HEIGHT * 0.8f, .descent = HEIGHT * 0.2f};
        }

        [[nodiscard]] bool ready() const override {
            // the double always measures, because a container test supplies it directly (§9.1)
            return true;
        }
    };
} // namespace

TEST(RtlContainerChecks, PanelSwapsStartAndEndAcrossTheReadingDirection) {
    // arrange
    BindingEngine engine;
    Panel panel(&engine);
    panel.set_padding(0.0f);
    panel.set_spacing(0.0f);
    panel.set_reading_direction(ReadingDirection::RightToLeft);
    auto start = std::make_unique<FixedNode>();
    auto end = std::make_unique<FixedNode>();
    start->intrinsic = Size{10.0f, 10.0f};
    end->intrinsic = Size{20.0f, 10.0f};
    start->set_horizontal_align(Align::Start);
    end->set_horizontal_align(Align::End);
    FixedNode* start_ptr = start.get();
    FixedNode* end_ptr = end.get();
    panel.add_child(std::move(start));
    panel.add_child(std::move(end));
    Size measured{};
    // act
    panel.measure(SizeConstraints::at_most(Size{100.0f, 50.0f}), measured);
    panel.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(start_ptr->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(end_ptr->bounds().x, 0.0f);
}

TEST(RtlContainerChecks, ScrollViewLeadsItsContentAndReservesTheLeftGutter) {
    // arrange
    BindingEngine engine;
    ScrollView view(&engine);
    view.set_viewport_extent(Size{100.0f, 50.0f});
    view.set_scrollbar_visibility(ScrollbarVisibility::AlwaysOn);
    view.set_reading_direction(ReadingDirection::RightToLeft);
    auto content = std::make_unique<FixedNode>();
    content->intrinsic = Size{10.0f, 100.0f};
    content->set_horizontal_align(Align::Start);
    FixedNode* content_ptr = content.get();
    view.add_child(std::move(content));
    Size measured{};
    // act
    view.measure(SizeConstraints::unconstrained(), measured);
    view.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_EQ(view.content_viewport(), (Rect::from_origin_size(Point{10.0f, 0.0f}, Size{90.0f, 50.0f})));
    EXPECT_FLOAT_EQ(content_ptr->bounds().x, 90.0f);
    // act
    content_ptr->set_horizontal_align(Align::End);
    view.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(content_ptr->bounds().x, 10.0f);
}

TEST(RtlContainerChecks, ScrollViewKeepsItsBarOnTheTrailingSide) {
    // arrange
    BindingEngine engine;
    ScrollView view(&engine);
    view.set_viewport_extent(Size{100.0f, 50.0f});
    view.set_scrollbar_visibility(ScrollbarVisibility::AlwaysOn);
    view.set_reading_direction(ReadingDirection::RightToLeft);
    auto content = std::make_unique<FixedNode>();
    content->intrinsic = Size{10.0f, 100.0f};
    view.add_child(std::move(content));
    Size measured{};
    view.measure(SizeConstraints::unconstrained(), measured);
    view.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // act
    Event left{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}, .button = PointerButton::Left};
    view.dispatch_event(left);
    Event right{.kind = EventKind::PointerDown, .position = Point{95.0f, 5.0f}, .button = PointerButton::Left};
    view.dispatch_event(right);
    // assert
    EXPECT_TRUE(left.handled);
    EXPECT_FALSE(right.handled);
}

TEST(RtlContainerChecks, ToolBarFlowsFromTheLeadingEdge) {
    // arrange
    BindingEngine engine;
    ToolBar bar(&engine);
    bar.set_padding(0.0f);
    bar.set_spacing(0.0f);
    bar.set_reading_direction(ReadingDirection::RightToLeft);
    auto first = std::make_unique<FixedNode>();
    auto second = std::make_unique<FixedNode>();
    first->intrinsic = Size{10.0f, 10.0f};
    second->intrinsic = Size{20.0f, 10.0f};
    FixedNode* first_ptr = first.get();
    FixedNode* second_ptr = second.get();
    bar.add_child(std::move(first));
    bar.add_child(std::move(second));
    Size measured{};
    // act
    bar.measure(SizeConstraints::at_most(Size{100.0f, 20.0f}), measured);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    // assert
    EXPECT_FLOAT_EQ(first_ptr->bounds().x, 90.0f);
    EXPECT_FLOAT_EQ(second_ptr->bounds().x, 70.0f);
}

TEST(RtlContainerChecks, MenuBarFlowsFromTheLeadingEdge) {
    // arrange
    BindingEngine engine;
    MenuBar bar(&engine);
    bar.set_padding(0.0f);
    bar.set_spacing(0.0f);
    bar.set_reading_direction(ReadingDirection::RightToLeft);
    auto child = std::make_unique<FixedNode>();
    child->intrinsic = Size{10.0f, 10.0f};
    FixedNode* child_ptr = child.get();
    bar.add_child(std::move(child));
    Size measured{};
    // act
    bar.measure(SizeConstraints::at_most(Size{100.0f, 20.0f}), measured);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    // assert
    EXPECT_FLOAT_EQ(child_ptr->bounds().x, 90.0f);
}

TEST(RtlContainerChecks, RadioGroupReversesItsRowInARightToLeftDirection) {
    // arrange
    BindingEngine engine;
    StubTextEngine text;
    RadioGroup group(&engine);
    group.set_spacing(0.0f);
    group.set_reading_direction(ReadingDirection::RightToLeft);
    auto first = std::make_unique<RadioButton>(&engine, &text, 0, "One");
    auto second = std::make_unique<RadioButton>(&engine, &text, 1, "Two");
    RadioButton* first_ptr = first.get();
    RadioButton* second_ptr = second.get();
    group.add_child(std::move(first));
    group.add_child(std::move(second));
    Size measured{};
    // act
    group.measure(SizeConstraints::unconstrained(), measured);
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(first_ptr->bounds().x, 200.0f - first_ptr->bounds().width);
    EXPECT_FLOAT_EQ(second_ptr->bounds().x, first_ptr->bounds().x - second_ptr->bounds().width);
    // act
    group.set_vertical(true);
    group.measure(SizeConstraints::unconstrained(), measured);
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(first_ptr->bounds().x, 200.0f - first_ptr->bounds().width);
    EXPECT_FLOAT_EQ(second_ptr->bounds().x, 200.0f - second_ptr->bounds().width);
}

TEST(RtlContainerChecks, TabViewFlowsItsStripFromTheRightAndSwapsTheArrows) {
    // arrange
    BindingEngine engine;
    StubTextEngine text;
    TabView tabs(&engine);
    tabs.set_reading_direction(ReadingDirection::RightToLeft);
    auto first = std::make_unique<TabPage>(&engine, &text, "One");
    auto second = std::make_unique<TabPage>(&engine, &text, "Two");
    TabPage* first_ptr = first.get();
    TabPage* second_ptr = second.get();
    tabs.add_child(std::move(first));
    tabs.add_child(std::move(second));
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert
    EXPECT_FLOAT_EQ(first_ptr->header_bounds().x, 200.0f - first_ptr->header_bounds().width);
    EXPECT_FLOAT_EQ(second_ptr->header_bounds().x, first_ptr->header_bounds().x - second_ptr->header_bounds().width);
    Event left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    tabs.dispatch_event(left);
    EXPECT_TRUE(left.handled);
    EXPECT_EQ(tabs.selected(), 1);
    Event right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    tabs.dispatch_event(right);
    EXPECT_TRUE(right.handled);
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(RtlContainerChecks, AVerticalTabStripSitsOnTheLeadingSide) {
    // arrange
    BindingEngine engine;
    StubTextEngine text;
    TabView tabs(&engine);
    tabs.set_reading_direction(ReadingDirection::RightToLeft);
    auto first = std::make_unique<TabPage>(&engine, &text, "One");
    auto second = std::make_unique<TabPage>(&engine, &text, "Two");
    TabPage* first_ptr = first.get();
    TabPage* second_ptr = second.get();
    tabs.add_child(std::move(first));
    tabs.add_child(std::move(second));
    tabs.set_vertical(true);
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert
    const float strip_width = first_ptr->header_bounds().width;
    EXPECT_FLOAT_EQ(first_ptr->header_bounds().x, 200.0f - strip_width);
    EXPECT_FLOAT_EQ(second_ptr->header_bounds().x, 200.0f - strip_width);
    EXPECT_FLOAT_EQ(first_ptr->bounds().x, 0.0f);
    EXPECT_FLOAT_EQ(first_ptr->bounds().width, 200.0f - strip_width);
}
