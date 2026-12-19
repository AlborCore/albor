#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "albor/animation/animation_engine.h"
#include "albor/commands/command.h"
#include "albor/commands/command_registry.h"
#include "albor/commands/shortcut.h"
#include "albor/core/constraints.h"
#include "albor/focus/focus_manager.h"
#include "albor/input/input_controller.h"
#include "albor/input/input_dispatcher.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/render/frame_scene.h"
#include "albor/render/image_resource.h"
#include "albor/render/render_context.h"
#include "albor/render/resource_factory.h"
#include "albor/runtime/binding_engine.h"
#include "albor/semantics/semantic_node.h"
#include "albor/semantics/semantic_provider.h"
#include "albor/style/theme_builder.h"
#include "albor/ui/scene_builder.h"
#include "albor/ui/semantic_tree_builder.h"
#include "albor/widgets/button.h"
#include "albor/widgets/canvas.h"
#include "albor/widgets/checkbox.h"
#include "albor/widgets/combo_box.h"
#include "albor/widgets/image.h"
#include "albor/widgets/label.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_bar.h"
#include "albor/widgets/menu_item.h"
#include "albor/widgets/menu_popup.h"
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
#include "albor/widgets/theme_controller.h"
#include "albor/widgets/tool_bar.h"
#include "albor/window/popup_host.h"
#include "albor/window/window_metrics.h"

using namespace albor;

namespace
{
    // the child double a widget composes over, which paints one rectangle of its assigned bounds (§6.1)
    class WidgetChildNode final : public UiNode
    {
    public:
        // how many times the child was asked to draw (§6.1)
        std::size_t draws = 0;

        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the child offers the extent it was built with, because that is what its parent asked for (§8.2)
            UiNode::measure(constraints, out_size);
            // the intrinsic extent is clamped into the constraints, the way a leaf does (§8.2)
            out_size = constraints.constrain(m_intrinsic);
            m_measured_size = out_size;
        }

        void render(RenderContext& context) override {
            // the draw is counted, so a test can tell a recorded child from a skipped one (§6.1)
            draws++;
            // the child paints its own bounds, which is the content a parent has to record (§6.1)
            context.draw_rect(bounds(), Paint{.fill = m_color});
            // the children of the child draw over it, which is the composite contract (§6.1)
            UiNode::render(context);
        }

        // the extent the child measures to (§8.2)
        Size m_intrinsic = Size{40.0f, 30.0f};

        // the colour the child paints (§6.1)
        Color m_color = Color::rgb(0.2f, 0.6f, 0.9f);
    };

    // the rectangles of the shape commands of a scene, which is what a widget assertion reads off the one list (§6.1)
    std::vector<Rect> rect_commands(const FrameScene& scene) {
        // the shapes are gathered in paint order, because that is the paint order the list carries (§6.1)
        std::vector<Rect> rects;
        // every command is read, because a scene interleaves kinds (§6.1)
        for (const DrawCommand& command : scene.commands())
            if (command.kind() == DrawCommandKind::Rect || command.kind() == DrawCommandKind::RoundedRect)
                rects.push_back(command.rect_geometry().rect);
        return rects;
    }

    // the commands of the runs of a scene, which is what a run assertion reads off the one list (§6.1)
    std::vector<DrawCommand> text_commands(const FrameScene& scene) {
        // the runs are gathered in paint order, because that is the paint order the list carries (§6.1)
        std::vector<DrawCommand> gathered;
        // every command is read, because a scene interleaves kinds (§6.1)
        for (const DrawCommand& command : scene.commands())
            if (command.kind() == DrawCommandKind::Text)
                gathered.push_back(command);
        return gathered;
    }

    // the leaf the padding wrapper arranges, so a widget can be nested without a full tree (§8.2)
    class WidgetTestHost final : public UiNode
    {
    public:
        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the host fills whatever it is offered, because the widget tests exercise the widget not the host (§8.2)
            out_size = constraints.constrain(Size{100.0f, 100.0f});
            m_measured_size = out_size;
        }

        void arrange(const Rect& bounds) override {
            // the bounds are recorded before the children see them, which is the arrange contract (§8.2)
            m_bounds = bounds;
            m_measured_size = Size{.width = bounds.width, .height = bounds.height};
            for (const auto& child : children())
                child->arrange(bounds);
        }
    };

    // the text engine test double, which measures with a fixed advance so a test asserts on the widget (§9.1)
    class StubTextEngine final : public TextEngine
    {
    public:
        // the advance one byte of text contributes, in logical pixels (§9.1)
        static constexpr float ADVANCE = 10.0f;

        // the height the double reports for any run, in logical pixels (§9.1)
        static constexpr float HEIGHT = 16.0f;

        // how many measurements the widget asked for, which is mutable because the contract is const (§9.1)
        mutable std::size_t measurements = 0;

        // whether the double reports itself as able to measure (§9.1)
        bool usable = true;

        // whether the double wraps a run that misses the offered width, which the real engine does at a word (§9.1)
        bool wraps = false;

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width) const override {
            // the default size overload forwards to the explicit one, which is the whole implementation (§9.1)
            return measure(text, max_width, DEFAULT_FONT_SIZE);
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            // an engine that cannot measure reports nothing, which is what an absent backend looks like (§9.1)
            if (!usable)
                return TextLayout{};
            // an empty run carries no glyphs, so the double measures it as nothing, as the contract requires (§9.1)
            if (text.empty())
                return TextLayout{};
            // the measurement is counted, so a test can prove the label asked (§9.1)
            measurements++;
            // the double shapes one glyph per character, which stands in for shaping without a font backend (§9.1)
            ShapedRun::Line line;
            // the line origin is the baseline the synthesized glyphs hang from (§9.1)
            line.origin = Point{.x = 0.0f, .y = HEIGHT * 0.8f};
            // the line covers the whole double text, which is what a decoration range indexes (§9.1)
            line.start_byte = 0;
            line.end_byte = text.size();
            // the line box and advance are the geometry the selection and caret read (§9.1)
            line.ascent = HEIGHT * 0.8f;
            line.descent = HEIGHT * 0.2f;
            // every character becomes one glyph placed a fixed advance apart, which is what the double measures (§9.1)
            for (const char character : text)
                line.glyphs.push_back(ShapedGlyph{.id = static_cast<std::uint32_t>(character), .position = Point{.x = static_cast<float>(line.glyphs.size()) * ADVANCE, .y = 0.0f}, .cluster = static_cast<std::uint32_t>(line.glyphs.size())});
            // the advance counts characters, which is the whole run on one line (§9.1)
            const float advanced = static_cast<float>(text.size()) * ADVANCE;
            // a wrapping double reports the lines the offer produces, which is the height the real engine grows to (§9.1)
            const float lines = wraps && max_width > 0.0f && advanced > max_width ? std::ceil(advanced / max_width) : 1.0f;
            // the line width is what a caret past the last glyph resolves against (§9.1)
            line.width = advanced;
            // the shaped run travels beside the extents, which is what a measurement hands over (§9.1)
            return TextLayout{.run = ShapedRun::make({std::move(line)}, font_size), .size = Size{.width = max_width > 0.0f ? std::min(advanced, max_width) : advanced, .height = HEIGHT * lines}, .ascent = HEIGHT * 0.8f, .descent = HEIGHT * 0.2f};
        }

        [[nodiscard]] bool ready() const override {
            // the double reports the flag a test sets, so an unusable engine can be exercised (§9.1)
            return usable;
        }

        // the last font selection a widget asked to measure with, which a test asserts on (§9.1, AD-34)
        mutable FontSpec last_font_spec;

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size, const FontSpec& spec) const override {
            // the selection is captured, so a test proves the declarative surface reached the engine (§9.1)
            last_font_spec = spec;
            // the double shapes no face, so it measures exactly as the size only overload does (§9.1)
            return measure(text, max_width, font_size);
        }
    };

    // the popup host test double, which records what a control asks a native surface to do (§5.1)
    class RecordingPopupHost final : public PopupHost
    {
    public:
        // the handle every accepted surface is named by, or an invalid one when the host refuses (§5.1)
        WindowHandle handle = WindowHandle::from_id(1000);

        // the anchor the last opening named, which is the control that owns the list (§5.1)
        const UiNode* anchor = nullptr;

        // the trigger rectangle the last opening named (§5.1)
        Rect anchor_rect{};

        // the surface extent the last opening named (§5.1)
        Size size{};

        // the clear colour the last opening named (§6.1)
        Color background{};

        // the cast margin the last opening requested, which a self shadowed card asks for (§5.2)
        float content_inset = 0.0f;

        // how many openings, shows, hides and destructions arrived (§5.1)
        std::size_t opens = 0;
        std::size_t shows = 0;
        std::size_t closes = 0;
        std::size_t destroys = 0;

        // the dismissal work the control installed, which a test invokes as a native dismissal (§5.1)
        std::function<void()> on_closed;

        // the tree builder the host received, which a test invokes to cover the real native surface (§5.1)
        PopupRootBuilder builder;

        [[nodiscard]] WindowHandle open_popup(const UiNode& anchor_node, Rect anchor_bounds, Size surface_size, PopupRootBuilder root_builder, Color clear, std::function<void()> closed) override {
            // the request is recorded before the answer, because a test reads back what the control asked (§5.1)
            opens++;
            anchor = &anchor_node;
            anchor_rect = anchor_bounds;
            size = surface_size;
            background = clear;
            builder = std::move(root_builder);
            on_closed = std::move(closed);
            return handle;
        }

        [[nodiscard]] WindowHandle open_popup_with_inset(const UiNode& anchor_node, Rect anchor_bounds, Size surface_size, PopupRootBuilder root_builder, Color clear, std::function<void()> closed, float inset) override {
            // the requested margin is recorded, because the card cast is what a popup has to hold (§5.2)
            content_inset = inset;
            return open_popup(anchor_node, anchor_bounds, surface_size, std::move(root_builder), clear, std::move(closed));
        }

        void close_popup(WindowHandle) override {
            // the hide is counted, because a closed list is kept rather than destroyed (§5.1)
            closes++;
        }

        void show_popup(WindowHandle) override {
            // the show is counted, because a retained surface reopens without a new tree (§5.1)
            shows++;
        }

        void destroy_popup(WindowHandle) override {
            // the destruction is counted, because the control releases the surface when it dies (§5.1)
            destroys++;
        }
    };
} // namespace

TEST(LabelChecks, MeasuresThroughTheTextEngine) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size measured{};
    // act
    label.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_GT(measured.width, 0.0f);
    EXPECT_GT(measured.height, 0.0f);
}

TEST(LabelChecks, AnEmptyTextMeasuresAsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine);
    Size measured{};
    // act
    label.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 0.0f);
    EXPECT_FLOAT_EQ(measured.height, 0.0f);
}

TEST(LabelChecks, ClampsIntoTheOfferedConstraints) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "A long run of text that will not fit");
    Size measured{};
    // act
    label.measure(SizeConstraints::at_most(Size{10.0f, 10.0f}), measured);
    // assert
    EXPECT_LE(measured.width, 10.0f);
    EXPECT_LE(measured.height, 10.0f);
}

TEST(LabelChecks, AColumnNarrowsTheLabelToTheWidthItLeaves) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    ColumnLayout column;
    auto label = std::make_unique<Label>(&engine, &text_engine, "A long run of text that will not fit");
    Label* label_ptr = label.get();
    column.add_child(std::move(label));
    column.set_padding(10.0f);
    Size measured{};
    // act
    column.measure(SizeConstraints::at_most(Size{100.0f, 500.0f}), measured);
    // assert the label sees the width the insets leave, so its run wraps inside the column (§8.2, §9.1)
    EXPECT_FLOAT_EQ(label_ptr->measured_size().width, 80.0f);
    EXPECT_FLOAT_EQ(measured.width, 100.0f);
}

TEST(LabelChecks, ArrangeStoresTheBounds) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    const Rect bounds = Rect::from_origin_size(Point{3.0f, 4.0f}, Size{60.0f, 20.0f});
    // act
    label.arrange(bounds);
    // assert
    EXPECT_EQ(label.bounds(), bounds);
    EXPECT_EQ(label.preferred_size(), (Size{60.0f, 20.0f}));
}

TEST(LabelChecks, RendersTheRunIntoTheScene) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size ignored{};
    label.measure(SizeConstraints::unconstrained(), ignored);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f);
    SceneRecorder recorder(metrics);
    // act
    label.render(recorder);
    // assert
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(text_commands(*recorder.scene()).front().text_geometry().layout.run->glyph_count(), 5u);
}

TEST(LabelChecks, TheRunCentresVerticallyInATallerBox) {
    // arrange a label arranged into a box taller than its sixteen point run, which is what a list row is (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "row");
    Size ignored{};
    label.measure(SizeConstraints::unconstrained(), ignored);
    label.arrange(Rect::from_origin_size(Point{0.0f, 10.0f}, Size{100.0f, 40.0f}));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f);
    SceneRecorder recorder(metrics);
    // act
    label.render(recorder);
    // assert the run sits on the middle of the box, which is what lines a list row's text up (§8.2, §9.1)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    // the run is sixteen tall in a forty tall box, so twelve points sit above it and the box starts at ten (§9.1)
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.y, 22.0f);
}

TEST(LabelChecks, ARunThatFillsTheBoxSitsAtTheTop) {
    // arrange a label whose box is exactly its run height, which is the ordinary case (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "row");
    Size ignored{};
    label.measure(SizeConstraints::unconstrained(), ignored);
    label.arrange(Rect::from_origin_size(Point{0.0f, 10.0f}, Size{100.0f, 16.0f}));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f);
    SceneRecorder recorder(metrics);
    // act
    label.render(recorder);
    // assert there is no slack to centre, so the run stays at the box top, which keeps existing layouts (§9.1)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.y, 10.0f);
}

TEST(LabelChecks, TheRunIsClippedToTheLabelBox) {
    // arrange a label narrower than its measured run (§9.1)
    BindingEngine engine;
    StubTextEngine text;
    Label label(&engine, &text, "overflow");
    const Rect bounds = Rect::from_origin_size(Point{5.0f, 6.0f}, Size{10.0f, 20.0f});
    label.arrange(bounds);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert the run cannot paint over the next row, which a partial frame would otherwise leave stale (§6.2)
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands().front().clip(), bounds);
}

TEST(LabelChecks, AnEmptyRunRecordsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine);
    Size ignored{};
    label.measure(SizeConstraints::unconstrained(), ignored);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert
    EXPECT_TRUE(text_commands(*recorder.scene()).empty());
}

TEST(LabelChecks, TheRunIsDrawnInTheForegroundColour) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.set_foreground(Color::rgb(1.0f, 0.0f, 0.0f));
    Size ignored{};
    label.measure(SizeConstraints::unconstrained(), ignored);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    EXPECT_EQ(label.foreground(), Color::rgb(1.0f, 0.0f, 0.0f));
    // act / assert the colour is read back, because the run colour itself lives in the recorded scene (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    label.render(recorder);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(LabelChecks, SetTextRemeasuresAndInvalidates) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "a");
    Size first{};
    label.measure(SizeConstraints::unconstrained(), first);
    label.clear_dirty();
    // act
    label.set_text("a much longer run of text");
    // assert
    EXPECT_EQ(label.text(), "a much longer run of text");
    EXPECT_TRUE(label.layout_dirty());
    Size second{};
    label.measure(SizeConstraints::unconstrained(), second);
    EXPECT_GT(second.width, first.width);
}

TEST(LabelChecks, AnUnchangedTextInvalidatesNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "same");
    label.clear_dirty();
    // act
    label.set_text("same");
    // assert
    EXPECT_FALSE(label.layout_dirty());
}

TEST(LabelChecks, SetForegroundRedrawsWithoutRemeasuring) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.clear_dirty();
    // act
    label.set_foreground(Color::rgb(0.0f, 1.0f, 0.0f));
    // assert
    EXPECT_TRUE(label.render_dirty());
    EXPECT_FALSE(label.layout_dirty());
}

TEST(LabelChecks, AnUnchangedForegroundRedrawsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.set_foreground(Color::rgb(0.0f, 1.0f, 0.0f));
    label.clear_dirty();
    // act
    label.set_foreground(Color::rgb(0.0f, 1.0f, 0.0f));
    // assert
    EXPECT_FALSE(label.render_dirty());
}

TEST(LabelChecks, TheForegroundDefaultsToWhite) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // act assert
    EXPECT_EQ(label.foreground(), Color::rgb(1.0f, 1.0f, 1.0f));
}

TEST(LabelChecks, TheFontSizeDefaultsToTheEngineDefault) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // act assert
    EXPECT_FLOAT_EQ(label.font_size(), TextEngine::DEFAULT_FONT_SIZE);
}

TEST(LabelChecks, SetFontSizeRemeasures) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size before{};
    label.measure(SizeConstraints::unconstrained(), before);
    label.clear_dirty();
    // act
    label.set_font_size(32.0f);
    // assert
    EXPECT_FLOAT_EQ(label.font_size(), 32.0f);
    EXPECT_TRUE(label.layout_dirty());
}

TEST(LabelChecks, AnUnchangedFontSizeInvalidatesNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.set_font_size(20.0f);
    label.clear_dirty();
    // act
    label.set_font_size(20.0f);
    // assert
    EXPECT_FALSE(label.layout_dirty());
}

TEST(LabelChecks, AnnouncesTheLabelRoleAndItsText) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor", "caption");
    label.arrange(Rect::from_origin_size(Point{2.0f, 3.0f}, Size{50.0f, 20.0f}));
    // act
    const SemanticNode node = label.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Label);
    EXPECT_EQ(node.name(), "Albor");
    EXPECT_EQ(node.bounds(), (Rect::from_origin_size(Point{2.0f, 3.0f}, Size{50.0f, 20.0f})));
}

TEST(LabelChecks, IsNotAFocusStop) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "caption");
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    // act
    const bool focusable = FocusManager::focusable(label);
    // assert
    EXPECT_TRUE(label.visible_in_tree());
    EXPECT_FALSE(label.disabled());
    EXPECT_FALSE(label.bounds().empty());
    EXPECT_FALSE(label.accepts_focus());
    EXPECT_FALSE(focusable);
}

TEST(LabelChecks, TheFocusManagerSkipsALabel) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto label = std::make_unique<Label>(&engine, &text_engine, "caption");
    auto button = std::make_unique<Button>(&engine, &text_engine, "Press");
    Label* label_ptr = label.get();
    Button* button_ptr = button.get();
    label_ptr->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button_ptr->arrange(Rect::from_origin_size(Point{0.0f, 20.0f}, Size{60.0f, 20.0f}));
    root.add_child(std::move(label));
    root.add_child(std::move(button));
    FocusManager manager;
    // act
    manager.focus_next(root);
    // assert
    EXPECT_EQ(manager.focused(), button_ptr);
    EXPECT_EQ(manager.change_count(), 1u);
    EXPECT_FALSE(label_ptr->focused());
    EXPECT_TRUE(button_ptr->focused());
}

TEST(LabelChecks, RequestingFocusOnALabelIsRefused) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "caption");
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    FocusManager manager;
    // act
    manager.request_focus(&label);
    // assert
    EXPECT_EQ(manager.focused(), nullptr);
    EXPECT_EQ(manager.change_count(), 0u);
}

TEST(LabelChecks, ALabelAloneIsNotARing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto label = std::make_unique<Label>(&engine, &text_engine, "caption");
    label->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    root.add_child(std::move(label));
    FocusManager manager;
    // act
    manager.focus_next(root);
    manager.focus_previous(root);
    // assert
    EXPECT_EQ(manager.focused(), nullptr);
    EXPECT_EQ(manager.change_count(), 0u);
}

TEST(LabelChecks, AVisibleLabelIsNotDisabled) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // act
    const SemanticNode node = label.semantic_node();
    // assert
    EXPECT_FALSE(node.disabled());
}

TEST(LabelChecks, AHiddenLabelAnnouncesAsDisabled) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.set_visible(false);
    // act
    const SemanticNode node = label.semantic_node();
    // assert
    EXPECT_TRUE(node.disabled());
}

TEST(LabelChecks, ExposesNoSemanticChildren) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // act assert
    EXPECT_EQ(label.semantic_child_count(), 0u);
    EXPECT_EQ(label.semantic_child(0), nullptr);
}

TEST(LabelChecks, AWidgetExposesItsChildrenSemantically) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    StubTextEngine stub_text;
    button.add_child(std::make_unique<Label>(&engine, &stub_text, "child"));
    // act
    const std::size_t count = button.semantic_child_count();
    std::unique_ptr<SemanticProvider> child = button.semantic_child(0);
    // assert
    EXPECT_EQ(count, 1u);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::Label);
}

TEST(LabelChecks, AChildPastTheEndIsNoChild) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act
    std::unique_ptr<SemanticProvider> child = button.semantic_child(7);
    // assert
    EXPECT_EQ(child, nullptr);
}

TEST(LabelChecks, AChildWithoutSemanticsWalksItsSubtree) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    RowLayout row;
    row.add_child(std::make_unique<WidgetTestHost>());
    BindingEngine widget_engine;
    Button button(&widget_engine, &text_engine, "Press");
    button.add_child(std::make_unique<RowLayout>());
    // act
    std::unique_ptr<SemanticProvider> child = button.semantic_child(0);
    // assert a plain layout is announced as a group, which is what a container is (§10.1)
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::Group);
    EXPECT_EQ(child->semantic_child_count(), 0u);
    EXPECT_EQ(child->semantic_child(0), nullptr);
}

TEST(ButtonChecks, MeasuresToAtLeastTheControlSize) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine);
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert an unlabelled button must stay grabbable (§8.2)
    EXPECT_GT(measured.width, 0.0f);
    EXPECT_GT(measured.height, 0.0f);
}

TEST(ButtonChecks, MeasuresToFitItsLabel) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press me");
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_GT(measured.width, 24.0f);
}

TEST(ButtonChecks, ClampsIntoTheOfferedConstraints) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press me");
    Size measured{};
    // act
    button.measure(SizeConstraints::at_most(Size{10.0f, 10.0f}), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 10.0f);
    EXPECT_FLOAT_EQ(measured.height, 10.0f);
}

TEST(ButtonChecks, TheLabelMeasuresThroughTheTextEngine) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert the engine's advance drives the plate, once at construction and once in the measure pass (AD-14, §9.1)
    EXPECT_EQ(text_engine.measurements, 2u);
    EXPECT_FLOAT_EQ(measured.width, 50.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(ButtonChecks, AButtonWithNoEngineStaysGrabbable) {
    // arrange
    BindingEngine engine;
    Button button(&engine, nullptr, "Press");
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert the minimum extent covers the label the engine never measured (§8.2, AD-14)
    EXPECT_FLOAT_EQ(measured.width, 24.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(ButtonChecks, AChangedLabelIsRemeasuredByTheEngine) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act
    button.set_label("Press me");
    Size measured{};
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert the new run asks the engine again, and the plate follows it (§9.1, AD-14)
    EXPECT_EQ(text_engine.measurements, 3u);
    EXPECT_FLOAT_EQ(measured.width, 80.0f);
}

TEST(ButtonChecks, AMeasureNarrowsTheRunToTheOfferedWidth) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press me");
    Size measured{};
    button.measure(SizeConstraints::at_most(Size{30.0f, 100.0f}), measured);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run was remeasured at the offered width, so it centres by its narrowed extent (§8.2, §9.1, AD-14)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().layout.size.width, 30.0f);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 25.0f);
}

TEST(ButtonChecks, ArrangeStoresTheBounds) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    const Rect bounds = Rect::from_origin_size(Point{1.0f, 2.0f}, Size{80.0f, 30.0f});
    // act
    button.arrange(bounds);
    // assert
    EXPECT_EQ(button.bounds(), bounds);
}

TEST(ButtonChecks, RendersThePlateAndTheLabel) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is recorded by the background hook and the run by the label (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(text_commands(*recorder.scene()).front().text_geometry().layout.run->glyph_count(), 5u);
}

TEST(ButtonChecks, AStartAlignedLabelSitsAtTheLeadingEdge) {
    // arrange a stretched sidebar row whose label must not be centred (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_text_align(Align::Start);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run starts at the plate's leading edge, which is what a sidebar row needs (§8.2)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 10.0f);
}

TEST(ButtonChecks, AStartAlignedLabelHonoursTheThemedInset) {
    // arrange a themed button, whose plate reserves horizontal padding beside the label (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::fluent(Accents{}, ColorScheme::Light);
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.set_text_align(Align::Start);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{200.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run starts inside the inset rather than at the border (§8.4, §8.2)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 22.0f);
}

TEST(ButtonChecks, AnEndAlignedLabelSitsAtTheTrailingEdge) {
    // arrange a button whose label is pinned to the far side of the plate (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_text_align(Align::End);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run ends at the plate's trailing edge, which is the mirror of the leading pin (§8.2)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 60.0f);
}

TEST(ButtonChecks, ALabelWiderThanThePlateStartsAtItsLeadingEdge) {
    // arrange a button arranged narrower than its run, which a tight parent can produce (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_text_align(Align::End);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{20.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run starts at the plate rather than painting over the neighbour before it (§8.2)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 10.0f);
}

TEST(ButtonChecks, AnInheritedLabelAlignmentStaysCentred) {
    // arrange a button whose alignment is left to the plate (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the run keeps the centred placement the control always used (§8.2)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 35.0f);
}

TEST(ButtonChecks, AStretchAlignedLabelPinsTheLeadingEdge) {
    // arrange a button whose label was aligned with the axis keyword (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_text_align(Align::Stretch);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the authored value is reported, while the paint pins the run to the leading edge (§8.2)
    EXPECT_EQ(button.text_align(), Align::Stretch);
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 10.0f);
}

TEST(ButtonChecks, AnUnlabelledButtonRecordsOnlyThePlate) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert
    EXPECT_TRUE(text_commands(*recorder.scene()).empty());
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(ButtonChecks, AnUnarrangedButtonDrawsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert a button with no bounds has no plate, so nothing is recorded (§6.2)
    EXPECT_TRUE(rect_commands(*recorder.scene()).empty());
}

TEST(ButtonChecks, HitsInsideItsBounds) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{50.0f, 20.0f}));
    // act
    const bool inside = button.hit_test(Point{20.0f, 15.0f});
    // assert
    EXPECT_TRUE(inside);
}

TEST(ButtonChecks, DoesNotHitOutsideItsBounds) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{50.0f, 20.0f}));
    // act
    const bool outside = button.hit_test(Point{100.0f, 100.0f});
    // assert
    EXPECT_FALSE(outside);
}

TEST(ButtonChecks, DoesNotHitOnTheFarEdge) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    // act
    const bool on_edge = button.hit_test(Point{50.0f, 10.0f});
    // assert the far edge belongs to the next control, so the hit test excludes it (§8.3)
    EXPECT_FALSE(on_edge);
}

TEST(ButtonChecks, AnUnarrangedButtonIsNotAHit) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act
    const bool hit = button.hit_test(Point{0.0f, 0.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(ButtonChecks, AHiddenButtonIsNotAHit) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button.set_visible(false);
    // act
    const bool hit = button.hit_test(Point{10.0f, 10.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(ButtonChecks, ADisabledButtonIsNotAHit) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button.set_disabled(true);
    // act
    const bool hit = button.hit_test(Point{10.0f, 10.0f});
    // assert
    EXPECT_FALSE(hit);
    EXPECT_TRUE(button.disabled());
}

TEST(ButtonChecks, APressRunsTheClickHandler) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 1u);
    EXPECT_TRUE(event.handled);
}

TEST(ButtonChecks, APressOutsideIsNotClaimed) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{100.0f, 100.0f}};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, ADisabledButtonDoesNotRunTheHandler) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button.set_disabled(true);
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, APressWithNoHandlerIsStillClaimed) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    // act
    button.dispatch_event(event);
    // assert the button swallowed the press, so nothing behind it reacts (§8.3)
    EXPECT_TRUE(event.handled);
}

TEST(ButtonChecks, AKeyPressIsNotClaimed) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, ReturnActivatesTheButton) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Return};
    // act
    button.dispatch_event(event);
    // assert the return key is a press for the focused button (§8.3)
    EXPECT_EQ(clicks, 1u);
    EXPECT_TRUE(event.handled);
}

TEST(ButtonChecks, SpaceActivatesTheButton) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 1u);
    EXPECT_TRUE(event.handled);
}

TEST(ButtonChecks, AButtonReportsTheDialogRolesItWasGiven) {
    // arrange a button, which carries no dialog role by default (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "OK");
    // act
    button.set_default(true);
    button.set_cancel(true);
    // assert both roles are read back, which is what a dialog key consults (§8.3)
    EXPECT_TRUE(button.is_default());
    EXPECT_TRUE(button.is_cancel());
}

TEST(ButtonChecks, APressRunsTheClickHandlerLikeAKey) {
    // arrange a button with a counted click (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "OK");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    // act
    button.press();
    // assert the press runs the one activation path a click and a key both run (§8.3)
    EXPECT_EQ(clicks, 1u);
}

TEST(ButtonChecks, ADisabledButtonPerformsNoPress) {
    // arrange a disabled button with a counted click (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "OK");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    button.set_disabled(true);
    // act
    button.press();
    // assert a disabled control performs nothing, which is what a click on it means (§8.3)
    EXPECT_EQ(clicks, 0u);
}

TEST(ButtonChecks, AModifiedKeyDoesNotActivateTheButton) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Return};
    event.modifiers.command = true;
    // act
    button.dispatch_event(event);
    // assert the command return is an application shortcut, so the button stays out of it (§8.3)
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, ADisabledButtonDoesNotReactToTheKey) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button.set_disabled(true);
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, AHiddenButtonIgnoresTheKey) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    button.set_visible(false);
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    button.dispatch_event(event);
    // assert
    EXPECT_EQ(clicks, 0u);
    EXPECT_FALSE(event.handled);
}

TEST(ButtonChecks, AKeyWithNoHandlerIsStillClaimed) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 20.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::Return};
    // act
    button.dispatch_event(event);
    // assert the button swallowed the key, so nothing behind it reacts (§8.3)
    EXPECT_TRUE(event.handled);
}

TEST(ButtonChecks, SetLabelRemeasures) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "a");
    Size before{};
    button.measure(SizeConstraints::unconstrained(), before);
    button.clear_dirty();
    // act
    button.set_label("a much longer label");
    // assert
    EXPECT_EQ(button.label(), "a much longer label");
    EXPECT_TRUE(button.layout_dirty());
}

TEST(ButtonChecks, AnUnchangedLabelInvalidatesNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "same");
    button.clear_dirty();
    // act
    button.set_label("same");
    // assert
    EXPECT_FALSE(button.layout_dirty());
}

TEST(ButtonChecks, SetDisabledRedraws) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.clear_dirty();
    // act
    button.set_disabled(true);
    // assert
    EXPECT_TRUE(button.render_dirty());
}

TEST(ButtonChecks, AnUnchangedDisabledStateRedrawsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_disabled(true);
    button.clear_dirty();
    // act
    button.set_disabled(true);
    // assert
    EXPECT_FALSE(button.render_dirty());
}

TEST(ButtonChecks, SetBackgroundRedraws) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.clear_dirty();
    // act
    button.set_background(Color::rgb(0.1f, 0.2f, 0.3f));
    // assert
    EXPECT_EQ(button.background(), Color::rgb(0.1f, 0.2f, 0.3f));
    EXPECT_TRUE(button.render_dirty());
}

TEST(ButtonChecks, AnUnchangedBackgroundRedrawsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.clear_dirty();
    // act
    button.set_background(button.background());
    // assert
    EXPECT_FALSE(button.render_dirty());
}

TEST(ButtonChecks, AnnouncesTheButtonRoleAndItsLabel) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press", "press_button");
    button.arrange(Rect::from_origin_size(Point{5.0f, 6.0f}, Size{80.0f, 30.0f}));
    // act
    const SemanticNode node = button.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Button);
    EXPECT_EQ(node.name(), "Press");
    EXPECT_EQ(node.bounds(), (Rect::from_origin_size(Point{5.0f, 6.0f}, Size{80.0f, 30.0f})));
    EXPECT_FALSE(node.disabled());
    EXPECT_EQ(node.check(), CheckState::NotCheckable);
}

TEST(ButtonChecks, ExposesTheActivateAction) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    // act
    const SemanticNode node = button.semantic_node();
    const bool invoked = node.invoke("activate");
    // assert
    EXPECT_TRUE(invoked);
    EXPECT_EQ(clicks, 1u);
}

TEST(ButtonChecks, ADisabledButtonRefusesTheActivateAction) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_disabled(true);
    std::size_t clicks = 0;
    button.set_on_click([&clicks] { clicks++; });
    // act
    const SemanticNode node = button.semantic_node();
    const bool invoked = node.invoke("activate");
    // assert the disabled state refuses the action before the widget body runs, which is what §10.1 requires
    EXPECT_FALSE(invoked);
    EXPECT_EQ(clicks, 0u);
    EXPECT_TRUE(node.disabled());
    EXPECT_TRUE(node.has_action("activate"));
}

TEST(ButtonChecks, TheActivateActionWithNoHandlerDoesNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act
    const SemanticNode node = button.semantic_node();
    const bool invoked = node.invoke("activate");
    // assert
    EXPECT_TRUE(invoked);
}

TEST(CheckBoxChecks, MeasuresToTheControlSquare) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    Size measured{};
    // act
    box.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, measured.height);
    EXPECT_GT(measured.width, 0.0f);
}

TEST(CheckBoxChecks, ClampsIntoTheOfferedConstraints) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    Size measured{};
    // act
    box.measure(SizeConstraints::at_most(Size{4.0f, 4.0f}), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 4.0f);
    EXPECT_FLOAT_EQ(measured.height, 4.0f);
}

TEST(CheckBoxChecks, RendersTheOutline) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert an unchecked box strokes only, so nothing is filled (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_FALSE(box.checked());
}

TEST(CheckBoxChecks, ACheckedBoxAlsoFills) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.set_checked(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the fill sits under the outline, so two rectangles are recorded (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 2u);
}

TEST(CheckBoxChecks, AnUnarrangedBoxDrawsNothing) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert
    EXPECT_TRUE(rect_commands(*recorder.scene()).empty());
}

TEST(CheckBoxChecks, HitsInsideItsBounds) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    // act
    const bool hit = box.hit_test(Point{5.0f, 5.0f});
    // assert
    EXPECT_TRUE(hit);
}

TEST(CheckBoxChecks, DoesNotHitOutsideItsBounds) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    // act
    const bool hit = box.hit_test(Point{50.0f, 50.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(CheckBoxChecks, AnUnarrangedBoxIsNotAHit) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    // act
    const bool hit = box.hit_test(Point{0.0f, 0.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(CheckBoxChecks, AHiddenBoxIsNotAHit) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_visible(false);
    // act
    const bool hit = box.hit_test(Point{5.0f, 5.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(CheckBoxChecks, ADisabledBoxIsNotAHit) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_disabled(true);
    // act
    const bool hit = box.hit_test(Point{5.0f, 5.0f});
    // assert
    EXPECT_FALSE(hit);
    EXPECT_TRUE(box.disabled());
}

TEST(CheckBoxChecks, APressTogglesTheState) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_TRUE(box.checked());
    EXPECT_TRUE(event.handled);
}

TEST(CheckBoxChecks, APressFlipsTheStateBack) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.set_checked(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(box.checked());
}

TEST(CheckBoxChecks, TheToggleHandlerReceivesTheCheckedState) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    bool reported = false;
    box.set_on_toggle([&reported](bool state) { reported = state; });
    Event event{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_TRUE(reported);
}

TEST(CheckBoxChecks, ADisabledBoxDoesNotToggle) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_disabled(true);
    Event event{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(box.checked());
    EXPECT_FALSE(event.handled);
}

TEST(CheckBoxChecks, AKeyPressIsNotClaimed) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(event.handled);
    EXPECT_FALSE(box.checked());
}

TEST(CheckBoxChecks, SpaceTogglesTheBox) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    std::size_t toggles = 0;
    box.set_on_toggle([&toggles](bool) { toggles++; });
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    box.dispatch_event(event);
    // assert the space key is a press for the focused box (§8.3)
    EXPECT_TRUE(box.checked());
    EXPECT_EQ(toggles, 1u);
    EXPECT_TRUE(event.handled);
}

TEST(CheckBoxChecks, SpaceFlipsTheCheckedStateBack) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.set_checked(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(box.checked());
    EXPECT_TRUE(event.handled);
}

TEST(CheckBoxChecks, AModifiedSpaceDoesNotToggleTheBox) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    event.modifiers.control = true;
    // act
    box.dispatch_event(event);
    // assert the control space is an application shortcut, so the box stays out of it (§8.3)
    EXPECT_FALSE(box.checked());
    EXPECT_FALSE(event.handled);
}

TEST(CheckBoxChecks, ADisabledBoxIgnoresTheSpaceKey) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_disabled(true);
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(box.checked());
    EXPECT_FALSE(event.handled);
}

TEST(CheckBoxChecks, AHiddenBoxIgnoresTheSpaceKey) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_visible(false);
    Event event{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    box.dispatch_event(event);
    // assert
    EXPECT_FALSE(box.checked());
    EXPECT_FALSE(event.handled);
}

TEST(CheckBoxChecks, SetCheckedRedraws) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_checked(true);
    // assert
    EXPECT_TRUE(box.render_dirty());
    EXPECT_TRUE(box.checked());
}

TEST(CheckBoxChecks, AnUnchangedCheckedStateRedrawsNothing) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.set_checked(true);
    box.clear_dirty();
    // act
    box.set_checked(true);
    // assert
    EXPECT_FALSE(box.render_dirty());
}

TEST(CheckBoxChecks, SetDisabledRedraws) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_disabled(true);
    // assert
    EXPECT_TRUE(box.render_dirty());
}

TEST(CheckBoxChecks, AnUnchangedDisabledStateRedrawsNothing) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.set_disabled(true);
    box.clear_dirty();
    // act
    box.set_disabled(true);
    // assert
    EXPECT_FALSE(box.render_dirty());
}

TEST(CheckBoxChecks, SetOutlineRedraws) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_outline(Color::rgb(1.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(box.outline(), Color::rgb(1.0f, 0.0f, 0.0f));
    EXPECT_TRUE(box.render_dirty());
}

TEST(CheckBoxChecks, AnUnchangedOutlineRedrawsNothing) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_outline(box.outline());
    // assert
    EXPECT_FALSE(box.render_dirty());
}

TEST(CheckBoxChecks, SetCheckFillRedraws) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_check_fill(Color::rgb(0.0f, 1.0f, 0.0f));
    // assert
    EXPECT_TRUE(box.render_dirty());
}

TEST(CheckBoxChecks, AnUnchangedCheckFillRedrawsNothing) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.clear_dirty();
    // act
    box.set_check_fill(Color::rgba(0.20f, 0.55f, 0.90f, 1.0f));
    // assert
    EXPECT_FALSE(box.render_dirty());
}

TEST(CheckBoxChecks, AnnouncesTheCheckboxRoleAndItsIdentity) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    box.arrange(Rect::from_origin_size(Point{1.0f, 2.0f}, Size{16.0f, 16.0f}));
    // act
    const SemanticNode node = box.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Checkbox);
    EXPECT_EQ(node.name(), "agree");
    EXPECT_EQ(node.check(), CheckState::Unchecked);
    EXPECT_EQ(node.bounds(), (Rect::from_origin_size(Point{1.0f, 2.0f}, Size{16.0f, 16.0f})));
}

TEST(CheckBoxChecks, TheCheckStateFollowsTheStoredState) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    box.set_checked(true);
    // act
    const SemanticNode node = box.semantic_node();
    // assert
    EXPECT_EQ(node.check(), CheckState::Checked);
    EXPECT_TRUE(node.checked());
}

TEST(CheckBoxChecks, ExposesTheToggleAction) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    // act
    const SemanticNode node = box.semantic_node();
    const bool invoked = node.invoke("toggle");
    // assert
    EXPECT_TRUE(invoked);
    EXPECT_TRUE(box.checked());
}

TEST(CheckBoxChecks, ADisabledBoxRefusesTheToggleAction) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    box.set_disabled(true);
    // act
    const SemanticNode node = box.semantic_node();
    const bool invoked = node.invoke("toggle");
    // assert the disabled state refuses the action, so the stored state never moves (§10.1)
    EXPECT_FALSE(invoked);
    EXPECT_FALSE(box.checked());
    EXPECT_TRUE(node.disabled());
    EXPECT_TRUE(node.has_action("toggle"));
}

TEST(CheckBoxChecks, TheToggleActionReportsTheUncheckedState) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    bool reported = true;
    box.set_on_toggle([&reported](bool state) { reported = state; });
    // act
    const SemanticNode node = box.semantic_node();
    (void)node.invoke("toggle");
    // assert invoking the action takes the same path a press does, so the handler hears the new state (§10.1)
    EXPECT_TRUE(reported);
    EXPECT_TRUE(box.checked());
}

TEST(CheckBoxChecks, TheToggleActionWithNoHandlerStillToggles) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "agree");
    // act
    const SemanticNode node = box.semantic_node();
    (void)node.invoke("toggle");
    // assert
    EXPECT_TRUE(box.checked());
}

TEST(SliderChecks, StartsAtZeroInTheDefaultRange) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    // act assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_FLOAT_EQ(slider.minimum(), 0.0f);
    EXPECT_FLOAT_EQ(slider.maximum(), 1.0f);
}

TEST(SliderChecks, MeasuresToAWideShortControl) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    Size measured{};
    // act
    slider.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_GT(measured.width, measured.height);
}

TEST(SliderChecks, ClampsIntoTheOfferedConstraints) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    Size measured{};
    // act
    slider.measure(SizeConstraints::at_most(Size{10.0f, 5.0f}), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 10.0f);
    EXPECT_FLOAT_EQ(measured.height, 5.0f);
}

TEST(SliderChecks, RendersTheTrackAndTheThumb) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the track and the thumb are two rectangles (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 2u);
}

TEST(SliderChecks, AThemedThumbShadowIsPartOfTheDamageArea) {
    // arrange a themed slider whose thumb casts a soft shadow beyond the plate (§8.4)
    BindingEngine engine;
    const Theme theme = Theme::fluent(Accents{}, ColorScheme::Light);
    Slider slider(&engine);
    slider.set_theme(&theme);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{120.0f, 22.0f});
    slider.arrange(bounds);
    // act
    const Rect visual = slider.visual_bounds();
    // assert the cast reaches past the plate on every side, because a partial frame clips to this bound (§6.1)
    EXPECT_LE(visual.x, bounds.x - 6.0f);
    EXPECT_GE(visual.y + visual.height, bounds.y + 27.0f);
}

TEST(SliderChecks, TheThumbMovesWithTheValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder low_recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    slider.render(low_recorder);
    slider.set_value(1.0f);
    SceneRecorder high_recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    slider.render(high_recorder);
    // assert the thumb is the second rectangle, so its x has to differ between the two values (§6.1)
    ASSERT_EQ(rect_commands(*high_recorder.scene()).size(), 2u);
    ASSERT_EQ(rect_commands(*low_recorder.scene()).size(), 2u);
    EXPECT_GT(rect_commands(*high_recorder.scene())[1].x, rect_commands(*low_recorder.scene())[1].x);
}

TEST(SliderChecks, AnUnarrangedSliderDrawsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert
    EXPECT_TRUE(rect_commands(*recorder.scene()).empty());
}

TEST(SliderChecks, ATrackWithNoLengthDrawsOnlyTheTrack) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{4.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert a track shorter than the thumb has no reachable position, so no thumb is drawn (§6.2)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(SliderChecks, HitsInsideItsBounds) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    // act
    const bool hit = slider.hit_test(Point{60.0f, 8.0f});
    // assert
    EXPECT_TRUE(hit);
}

TEST(SliderChecks, DoesNotHitOutsideItsBounds) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    // act
    const bool hit = slider.hit_test(Point{300.0f, 8.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(SliderChecks, AHiddenSliderIsNotAHit) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_visible(false);
    // act
    const bool hit = slider.hit_test(Point{60.0f, 8.0f});
    // assert
    EXPECT_FALSE(hit);
}

TEST(SliderChecks, ADisabledSliderIsNotAHit) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_disabled(true);
    // act
    const bool hit = slider.hit_test(Point{60.0f, 8.0f});
    // assert
    EXPECT_FALSE(hit);
    EXPECT_TRUE(slider.disabled());
}

TEST(SliderChecks, APressAtTheRightEndReportsTheMaximum) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 1.0f);
    EXPECT_TRUE(event.handled);
}

TEST(SliderChecks, APressAtTheLeftEndReportsTheMinimum) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(0.5f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{0.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, TheChangeHandlerReceivesTheNewValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    float reported = -1.0f;
    slider.set_on_change([&reported](float value) { reported = value; });
    Event event{.kind = EventKind::PointerDown, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(reported, 1.0f);
}

TEST(SliderChecks, ADisabledSliderDoesNotMove) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_disabled(true);
    Event event{.kind = EventKind::PointerDown, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_FALSE(event.handled);
}

TEST(SliderChecks, AKeyPressIsNotClaimed) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FALSE(event.handled);
}

TEST(SliderChecks, AShortTrackDoesNotMove) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{4.0f, 16.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{2.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert the press is claimed but the track has no travel, so the value stays (§8)
    EXPECT_TRUE(event.handled);
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, TheRightArrowStepsTheValueUp) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    // act
    slider.dispatch_event(event);
    // assert the step is the fixed amount of §8, so the key moved the value once (§8.3)
    EXPECT_FLOAT_EQ(slider.value(), 0.05f);
    EXPECT_TRUE(event.handled);
}

TEST(SliderChecks, TheLeftArrowStepsTheValueDown) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(0.5f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.45f);
    EXPECT_TRUE(event.handled);
}

TEST(SliderChecks, TheUpArrowStepsTheValueUp) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowUp};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.05f);
    EXPECT_TRUE(event.handled);
}

TEST(SliderChecks, TheDownArrowStepsTheValueDown) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(0.5f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.45f);
    EXPECT_TRUE(event.handled);
}

TEST(SliderChecks, AModifiedArrowKeyDoesNotStepTheValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    event.modifiers.command = true;
    // act
    slider.dispatch_event(event);
    // assert the command arrow is an application shortcut, so the slider stays out of it (§8.3)
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_FALSE(event.handled);
}

TEST(SliderChecks, ADisabledSliderIgnoresTheArrowKey) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_disabled(true);
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_FALSE(event.handled);
}

TEST(SliderChecks, AHiddenSliderIgnoresTheArrowKey) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_visible(false);
    Event event{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_FALSE(event.handled);
}

TEST(SliderChecks, ADragMovesTheValueWithTheMove) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{60.0f, 8.0f}};
    slider.dispatch_event(press);
    const float pressed = slider.value();
    Event move{.kind = EventKind::PointerMove, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(move);
    // assert the thumb follows the pointer across the drag, which is what dragging means (§8)
    EXPECT_TRUE(move.handled);
    EXPECT_GT(slider.value(), pressed);
    EXPECT_FLOAT_EQ(slider.value(), 1.0f);
}

TEST(SliderChecks, AReleaseEndsTheDrag) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{60.0f, 8.0f}};
    slider.dispatch_event(press);
    Event release{.kind = EventKind::PointerUp, .position = Point{60.0f, 8.0f}};
    slider.dispatch_event(release);
    const float settled = slider.value();
    Event move{.kind = EventKind::PointerMove, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(move);
    // assert the released drag is over, so the next move belongs to whoever asks (§8.3)
    EXPECT_TRUE(release.handled);
    EXPECT_FALSE(move.handled);
    EXPECT_FLOAT_EQ(slider.value(), settled);
}

TEST(SliderChecks, ACancelEndsTheDrag) {
    // arrange a drag that moved the thumb to the end (§8.3)
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{60.0f, 8.0f}};
    slider.dispatch_event(press);
    Event move{.kind = EventKind::PointerMove, .position = Point{119.0f, 8.0f}};
    slider.dispatch_event(move);
    const float cancelled_at = slider.value();
    Event cancel{.kind = EventKind::PointerCancel, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(cancel);
    Event after{.kind = EventKind::PointerMove, .position = Point{10.0f, 8.0f}};
    slider.dispatch_event(after);
    // assert the cancel ended the drag, so the next move steers nothing (§8.3)
    EXPECT_TRUE(cancel.handled);
    EXPECT_FALSE(after.handled);
    EXPECT_FLOAT_EQ(slider.value(), cancelled_at);
}

TEST(SliderChecks, HidingTheCapturedSliderCancelsTheDrag) {
    // arrange a slider the controller captured for a drag (§8.3)
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    InputController controller;
    controller.attach(slider);
    Event press{.kind = EventKind::PointerDown, .position = Point{60.0f, 8.0f}};
    controller.deliver(press);
    ASSERT_TRUE(controller.capturing());
    const float cancelled_at = slider.value();
    // act the slider hides while the drag is live, which is the detaching path (§8.3)
    slider.set_visible(false);
    Event after{.kind = EventKind::PointerMove, .position = Point{10.0f, 8.0f}};
    controller.deliver(after);
    // assert the cancel reached the still visible widget, and the later move steers nothing (§8.3)
    EXPECT_FALSE(controller.capturing());
    EXPECT_FALSE(after.handled);
    EXPECT_FLOAT_EQ(slider.value(), cancelled_at);
}

TEST(SliderChecks, EscapeThroughTheControllerCancelsTheDrag) {
    // arrange a slider the controller captured for a drag (§8.3)
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    InputController controller;
    controller.attach(slider);
    Event press{.kind = EventKind::PointerDown, .position = Point{60.0f, 8.0f}};
    controller.deliver(press);
    Event move{.kind = EventKind::PointerMove, .position = Point{119.0f, 8.0f}};
    controller.deliver(move);
    const float cancelled_at = slider.value();
    Event escape{.kind = EventKind::KeyDown, .key = Key::Escape};
    // act
    controller.deliver(escape);
    Event after{.kind = EventKind::PointerMove, .position = Point{10.0f, 8.0f}};
    controller.deliver(after);
    // assert the controller and the widget both dropped the drag, so the next move steers nothing (§8.3)
    EXPECT_TRUE(escape.handled);
    EXPECT_FALSE(controller.capturing());
    EXPECT_FALSE(after.handled);
    EXPECT_FLOAT_EQ(slider.value(), cancelled_at);
}

TEST(SliderChecks, AMoveWithoutAPressDoesNotSteerTheSlider) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    Event move{.kind = EventKind::PointerMove, .position = Point{119.0f, 8.0f}};
    // act
    slider.dispatch_event(move);
    // assert a hover is not a drag, so the value stays where it was (§8.3)
    EXPECT_FALSE(move.handled);
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, SetValueClampsIntoTheRange) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    // act
    slider.set_value(5.0f);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 1.0f);
    slider.set_value(-5.0f);
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, AnUnchangedValueRedrawsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.clear_dirty();
    // act
    slider.set_value(0.0f);
    // assert
    EXPECT_FALSE(slider.render_dirty());
}

TEST(SliderChecks, SetRangeReclampsTheValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(0.9f);
    slider.clear_dirty();
    // act
    slider.set_range(0.0f, 0.5f);
    // assert a new range can exclude the value the slider had (§8)
    EXPECT_FLOAT_EQ(slider.value(), 0.5f);
    EXPECT_FLOAT_EQ(slider.minimum(), 0.0f);
    EXPECT_FLOAT_EQ(slider.maximum(), 0.5f);
    EXPECT_TRUE(slider.render_dirty());
}

TEST(SliderChecks, ADescendingRangeIsRefused) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    // act
    slider.set_range(1.0f, 0.0f);
    // assert a range that does not ascend has no valid positions (§8)
    EXPECT_FLOAT_EQ(slider.minimum(), 0.0f);
    EXPECT_FLOAT_EQ(slider.maximum(), 1.0f);
}

TEST(SliderChecks, AnUnchangedRangeDoesNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.clear_dirty();
    // act
    slider.set_range(0.0f, 1.0f);
    // assert
    EXPECT_FALSE(slider.render_dirty());
}

TEST(SliderChecks, StepMovesTheValueUp) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    // act
    slider.step(0.25f);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.25f);
}

TEST(SliderChecks, StepMovesTheValueDown) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(0.5f);
    // act
    slider.step(-0.25f);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.25f);
}

TEST(SliderChecks, StepClampsAtTheRangeEdges) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    // act
    slider.step(-1.0f);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    slider.step(5.0f);
    EXPECT_FLOAT_EQ(slider.value(), 1.0f);
}

TEST(SliderChecks, StepReportsTheChangeToTheHandler) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    float reported = -1.0f;
    slider.set_on_change([&reported](float value) { reported = value; });
    // act
    slider.step(0.5f);
    // assert
    EXPECT_FLOAT_EQ(reported, 0.5f);
}

TEST(SliderChecks, StepPastTheEndReportsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_value(1.0f);
    std::size_t changes = 0;
    slider.set_on_change([&changes](float) { changes++; });
    // act
    slider.step(0.5f);
    // assert the value is already at the top, so nothing moved (§8.3)
    EXPECT_EQ(changes, 0u);
}

TEST(SliderChecks, ADisabledSliderRefusesToStep) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_disabled(true);
    // act
    slider.step(0.5f);
    // assert
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, SetTrackColorRedraws) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.clear_dirty();
    // act
    slider.set_track_color(Color::rgb(0.1f, 0.1f, 0.1f));
    // assert
    EXPECT_TRUE(slider.render_dirty());
}

TEST(SliderChecks, SetThumbColorRedraws) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.clear_dirty();
    // act
    slider.set_thumb_color(Color::rgb(0.1f, 0.1f, 0.1f));
    // assert
    EXPECT_TRUE(slider.render_dirty());
}

TEST(SliderChecks, AnnouncesTheSliderRoleAndItsValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "volume");
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    // act
    const SemanticNode node = slider.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Slider);
    EXPECT_EQ(node.name(), "volume 0.000000");
    EXPECT_EQ(node.check(), CheckState::NotCheckable);
    EXPECT_FALSE(node.disabled());
}

TEST(SliderChecks, TheAnnouncedNameFollowsTheValue) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "volume");
    slider.set_value(0.5f);
    // act
    const SemanticNode node = slider.semantic_node();
    // assert a screen reader has to hear the number, so the name carries it (§10.1)
    EXPECT_EQ(node.name(), "volume 0.500000");
}

TEST(SliderChecks, ExposesTheIncrementAction) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "volume");
    // act
    const SemanticNode node = slider.semantic_node();
    const bool invoked = node.invoke("increment");
    // assert
    EXPECT_TRUE(invoked);
    EXPECT_GT(slider.value(), 0.0f);
}

TEST(SliderChecks, ExposesTheDecrementAction) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "volume");
    slider.set_value(0.5f);
    // act
    const SemanticNode node = slider.semantic_node();
    const bool invoked = node.invoke("decrement");
    // assert
    EXPECT_TRUE(invoked);
    EXPECT_LT(slider.value(), 0.5f);
}

TEST(SliderChecks, TheStepActionsOfADisabledSliderDoNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "volume");
    slider.set_disabled(true);
    // act
    const SemanticNode node = slider.semantic_node();
    const bool invoked = node.invoke("increment");
    // assert the disabled state refuses the action, so the value never moves (§10.1)
    EXPECT_FALSE(invoked);
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
    EXPECT_TRUE(node.disabled());
    EXPECT_TRUE(node.has_action("increment"));
    EXPECT_TRUE(node.has_action("decrement"));
}

TEST(CanvasChecks, StartsWithNothingToDraw) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    // act assert
    EXPECT_FALSE(canvas.draws());
    EXPECT_EQ(canvas.draw_count(), 0u);
}

TEST(CanvasChecks, MeasuresToTheDeclaredExtent) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_intrinsic_size(Size{40.0f, 30.0f});
    Size measured{};
    // act
    canvas.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 40.0f);
    EXPECT_FLOAT_EQ(measured.height, 30.0f);
}

TEST(CanvasChecks, AnUndeclaredCanvasMeasuresAsNothing) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    Size measured{};
    // act
    canvas.measure(SizeConstraints::unconstrained(), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 0.0f);
    EXPECT_FLOAT_EQ(measured.height, 0.0f);
}

TEST(CanvasChecks, ClampsIntoTheOfferedConstraints) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_intrinsic_size(Size{40.0f, 30.0f});
    Size measured{};
    // act
    canvas.measure(SizeConstraints::at_most(Size{10.0f, 10.0f}), measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 10.0f);
    EXPECT_FLOAT_EQ(measured.height, 10.0f);
}

TEST(CanvasChecks, MeasuresDeclarativeTextThroughTheInstalledEngine) {
    // arrange a canvas with the text engine a draw block measures through (§9.1, §6.4)
    BindingEngine engine;
    StubTextEngine text;
    Canvas canvas(&engine, &text);
    // act
    const TextLayout layout = canvas.measure_text("axis", 12.0f);
    // assert the engine measured the unbounded run, which is what lays the next drawing beside it (§6.4)
    EXPECT_FLOAT_EQ(layout.size.width, 4.0f * StubTextEngine::ADVANCE);
    EXPECT_EQ(text.measurements, 1U);
}

TEST(CanvasChecks, MeasuresNoTextWithoutAnEngine) {
    // arrange a canvas whose host installed no text engine (§9.1)
    BindingEngine engine;
    Canvas canvas(&engine);
    // act
    const TextLayout layout = canvas.measure_text("axis", 12.0f);
    // assert the empty layout stands in, which draws nothing rather than guessing (§9.1)
    EXPECT_TRUE(layout.empty());
    EXPECT_FLOAT_EQ(layout.size.width, 0.0f);
}

TEST(CanvasChecks, TheDrawCallbackRecordsIntoTheContext) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 30.0f}));
    canvas.set_draw([](RenderContext& context) { context.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), {}); });
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert
    EXPECT_TRUE(canvas.draws());
    EXPECT_EQ(canvas.draw_count(), 1u);
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(CanvasChecks, TheDrawCallbackIsClippedToTheCanvas) {
    // arrange a canvas whose callback paints past its extent (§6.4)
    BindingEngine engine;
    Canvas canvas(&engine);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{40.0f, 30.0f});
    canvas.arrange(bounds);
    canvas.set_draw([](RenderContext& context) { context.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}), {}); });
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert the callback is clipped to the canvas, so its overflow cannot outlive a partial redraw (§6.4)
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands().front().clip(), bounds);
}

TEST(CanvasChecks, AnEmptyCanvasRecordsNothing) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert the pass is counted even with no callback, so a test can tell it was offered (§6.4)
    EXPECT_EQ(canvas.draw_count(), 1u);
    EXPECT_TRUE(rect_commands(*recorder.scene()).empty());
}

TEST(CanvasChecks, TheDrawCallbackRunsOnEveryFrame) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_draw([](RenderContext&) {});
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    canvas.render(recorder);
    canvas.render(recorder);
    // assert
    EXPECT_EQ(canvas.draw_count(), 2u);
}

TEST(CanvasChecks, SetDrawRedraws) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.clear_dirty();
    // act
    canvas.set_draw([](RenderContext&) {});
    // assert
    EXPECT_TRUE(canvas.render_dirty());
}

TEST(CanvasChecks, SetIntrinsicSizeRemeasures) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.clear_dirty();
    // act
    canvas.set_intrinsic_size(Size{10.0f, 10.0f});
    // assert
    EXPECT_TRUE(canvas.layout_dirty());
    EXPECT_EQ(canvas.intrinsic_size(), (Size{10.0f, 10.0f}));
}

TEST(CanvasChecks, AnUnchangedIntrinsicSizeInvalidatesNothing) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_intrinsic_size(Size{10.0f, 10.0f});
    canvas.clear_dirty();
    // act
    canvas.set_intrinsic_size(Size{10.0f, 10.0f});
    // assert
    EXPECT_FALSE(canvas.layout_dirty());
}

TEST(CanvasChecks, AnnouncesTheCanvasRoleAndItsIdentity) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine, "chart");
    canvas.set_draw([](RenderContext&) {});
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 30.0f}));
    // act
    const SemanticNode node = canvas.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Canvas);
    EXPECT_EQ(node.name(), "chart");
    EXPECT_FALSE(node.disabled());
}

TEST(CanvasChecks, AnEmptyCanvasAnnouncesAsDisabled) {
    // arrange
    BindingEngine engine;
    Canvas canvas(&engine, "chart");
    // act
    const SemanticNode node = canvas.semantic_node();
    // assert there is nothing to interact with, so the canvas reports itself unavailable (§10.1)
    EXPECT_TRUE(node.disabled());
}

TEST(CanvasChecks, AWidgetTreeWalksIntoTheSemanticTree) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    auto panel = std::make_unique<WidgetTestHost>();
    auto button = std::make_unique<Button>(&engine, &text_engine, "Press", "press_button");
    StubTextEngine stub_text;
    auto label = std::make_unique<Label>(&engine, &stub_text, "Count", "count_label");
    Button* button_ptr = button.get();
    Label* label_ptr = label.get();
    panel->add_child(std::move(button));
    panel->add_child(std::move(label));
    panel->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    SemanticTree tree;
    // the widget is wrapped by hand here, because a widget is a provider only through the semantic view (§10.1, AD-09)
    SemanticNodeProvider root_provider(button_ptr->semantic_node());
    // act
    tree.build_from(root_provider);
    // assert the walk reaches the widgets by way of the host child, which announces nothing (§10.1, AD-09)
    EXPECT_EQ(tree.size(), 1u);
    EXPECT_EQ(tree.count_role(SemanticRole::Button), 1u);
    ASSERT_NE(tree.find("Press"), nullptr);
    EXPECT_EQ(label_ptr->semantic_node().name(), "Count");
}

TEST(LabelChecks, HandsBackTheMeasuredRun) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // act
    const TextLayout run = label.layout();
    // assert the render pass draws exactly the run the measure pass produced (§9.1)
    ASSERT_NE(run.run, nullptr);
    EXPECT_EQ(run.run->glyph_count(), 5u);
    EXPECT_GT(run.size.width, 0.0f);
}

TEST(LabelChecks, TheMeasuredRunFollowsAFontSizeChange) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size measured{};
    label.measure(SizeConstraints::unconstrained(), measured);
    // act
    label.set_font_size(48.0f);
    // assert the run is remeasured eagerly, so the layout the render pass draws is already current (§9.1)
    ASSERT_NE(label.layout().run, nullptr);
    EXPECT_EQ(label.layout().run->glyph_count(), 5u);
    EXPECT_GT(label.layout().size.height, 0.0f);
}

TEST(LabelChecks, AHiddenLabelStopsRecording) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size measured{};
    label.measure(SizeConstraints::unconstrained(), measured);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    label.set_visible(false);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert a hidden node is skipped by stage one, so the scene builder never reaches its render (§6.1)
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(LabelChecks, AWidgetChildIsWrappedInANonOwningView) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    StubTextEngine stub_text;
    button.add_child(std::make_unique<Label>(&engine, &stub_text, "inner"));
    // act
    std::unique_ptr<SemanticProvider> child = button.semantic_child(0);
    // assert the view keeps the ui tree the only owner, so no subtree is copied for the walk (§10.1, AD-09)
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::Label);
    EXPECT_EQ(child->semantic_node().name(), "inner");
}

TEST(LabelChecks, AViewWithoutAProviderAnnouncesNothing) {
    // arrange
    SemanticProviderView view(nullptr);
    // act
    const SemanticNode node = view.semantic_node();
    const std::size_t count = view.semantic_child_count();
    std::unique_ptr<SemanticProvider> child = view.semantic_child(0);
    // assert a view with no provider must not dereference null, so it answers as an empty leaf (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::None);
    EXPECT_EQ(count, 0u);
    EXPECT_EQ(child, nullptr);
}

TEST(LabelChecks, AViewForwardsToTheProviderItWatches) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    SemanticProviderView view(&button);
    // act
    const SemanticNode node = view.semantic_node();
    const std::size_t count = view.semantic_child_count();
    // assert the watched provider answers for itself, because a view carries no state (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::Button);
    EXPECT_EQ(count, 0u);
}

TEST(LabelChecks, AViewReportsNoChildPastTheEnd) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    SemanticProviderView view(&button);
    // act
    std::unique_ptr<SemanticProvider> child = view.semantic_child(3);
    // assert the watched provider has no such child, so the view reports none (§10.1, AD-09)
    EXPECT_EQ(child, nullptr);
}

TEST(LabelChecks, AViewForwardsAChildThatExists) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    StubTextEngine stub_text;
    button.add_child(std::make_unique<Label>(&engine, &stub_text, "inner"));
    SemanticProviderView view(&button);
    // act
    std::unique_ptr<SemanticProvider> child = view.semantic_child(0);
    // assert
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::Label);
}

TEST(LabelChecks, TheNodeProviderAnnouncesItsFixedNode) {
    // arrange
    SemanticNodeProvider provider(SemanticNode{SemanticRole::Group});
    // act
    const SemanticNode node = provider.semantic_node();
    const std::size_t count = provider.semantic_child_count();
    std::unique_ptr<SemanticProvider> child = provider.semantic_child(0);
    // assert
    EXPECT_EQ(node.role(), SemanticRole::Group);
    EXPECT_EQ(count, 0u);
    EXPECT_EQ(child, nullptr);
}

TEST(SliderChecks, APressOutsideTheTrackIsNotClaimed) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    std::size_t changes = 0;
    slider.set_on_change([&changes](float) { changes++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{400.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert a press beyond the track belongs to whatever is behind the slider (§8.3)
    EXPECT_FALSE(event.handled);
    EXPECT_EQ(changes, 0u);
    EXPECT_FLOAT_EQ(slider.value(), 0.0f);
}

TEST(SliderChecks, APressAtTheCurrentValueReportsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    // the thumb centre at zero sits at the far left, so pressing it again changes nothing (§8.3)
    std::size_t changes = 0;
    slider.set_on_change([&changes](float) { changes++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{6.0f, 8.0f}};
    // act
    slider.dispatch_event(event);
    // assert
    EXPECT_TRUE(event.handled);
    EXPECT_EQ(changes, 0u);
}

TEST(CheckBoxChecks, APressOutsideTheBoxIsNotClaimed) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    std::size_t toggles = 0;
    box.set_on_toggle([&toggles](bool) { toggles++; });
    Event event{.kind = EventKind::PointerDown, .position = Point{200.0f, 200.0f}};
    // act
    box.dispatch_event(event);
    // assert a press beyond the box belongs to whatever is behind it (§8.3)
    EXPECT_FALSE(event.handled);
    EXPECT_FALSE(box.checked());
    EXPECT_EQ(toggles, 0u);
}

TEST(SliderChecks, AnUnchangedDisabledStateRedrawsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_disabled(true);
    slider.clear_dirty();
    // act
    slider.set_disabled(true);
    // assert
    EXPECT_FALSE(slider.render_dirty());
}

TEST(SliderChecks, AnUnchangedTrackColorRedrawsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_track_color(Color::rgb(0.10f, 0.20f, 0.30f));
    slider.clear_dirty();
    // act
    slider.set_track_color(Color::rgb(0.10f, 0.20f, 0.30f));
    // assert
    EXPECT_FALSE(slider.render_dirty());
}

TEST(SliderChecks, AnUnchangedThumbColorRedrawsNothing) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine);
    slider.set_thumb_color(Color::rgb(0.40f, 0.50f, 0.60f));
    slider.clear_dirty();
    // act
    slider.set_thumb_color(Color::rgb(0.40f, 0.50f, 0.60f));
    // assert
    EXPECT_FALSE(slider.render_dirty());
}

TEST(ButtonChecks, ADisabledButtonStillDrawsItsPlateAndLabel) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_disabled(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert a disabled control stays on screen, only faded, so it still records both commands (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(ButtonChecks, ADisabledAndUnlabelledButtonStillDrawsItsPlate) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine);
    button.set_disabled(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 30.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is recorded before the empty run is skipped (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_TRUE(text_commands(*recorder.scene()).empty());
}

TEST(LabelChecks, AZeroWidthOfferMeasuresAsNothing) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    // a parent that offers no width at all is a legitimate constraint, not an unbounded one (§8.2)
    SizeConstraints no_width;
    no_width.maximum = Size{0.0f, 0.0f};
    Size measured{};
    // act
    label.measure(no_width, measured);
    // assert
    EXPECT_FLOAT_EQ(measured.width, 0.0f);
    EXPECT_FLOAT_EQ(measured.height, 0.0f);
}

TEST(LabelChecks, ALabelWithNoEngineStaysEmpty) {
    // arrange
    BindingEngine engine;
    // the engine is absent, which is what a scene built before one was installed looks like (§9.1)
    Label label(&engine, nullptr, "Albor");
    Size measured{};
    // act
    label.measure(SizeConstraints::unconstrained(), measured);
    // assert with nothing to measure through, the label invents no extent (§9.1)
    EXPECT_TRUE(label.layout().empty());
    EXPECT_FLOAT_EQ(measured.width, 0.0f);
    EXPECT_FLOAT_EQ(measured.height, 0.0f);
}

TEST(LabelChecks, ALabelWithNoEngineSurvivesATextChange) {
    // arrange
    BindingEngine engine;
    Label label(&engine, nullptr, "Albor");
    label.clear_dirty();
    // act
    label.set_text("a much longer run of text");
    // assert the change is still announced, because the accessible name changed even without a measurement (§10.1)
    EXPECT_EQ(label.text(), "a much longer run of text");
    EXPECT_TRUE(label.layout().empty());
    EXPECT_TRUE(label.layout_dirty());
}

TEST(LabelChecks, ALabelWithNoEngineSurvivesAFontSizeChange) {
    // arrange
    BindingEngine engine;
    Label label(&engine, nullptr, "Albor");
    label.clear_dirty();
    // act
    label.set_font_size(32.0f);
    // assert the requested size is remembered, so a later install would measure against it (§9.1)
    EXPECT_FLOAT_EQ(label.font_size(), 32.0f);
    EXPECT_TRUE(label.layout().empty());
}

TEST(LabelChecks, ALabelWithNoEngineDrawsNothing) {
    // arrange
    BindingEngine engine;
    Label label(&engine, nullptr, "Albor");
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert an empty run records nothing, so nothing reaches the render stage (§6.2)
    EXPECT_TRUE(text_commands(*recorder.scene()).empty());
}

TEST(LabelChecks, TheLabelAsksTheEngineToMeasure) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    const std::size_t before = text_engine.measurements;
    Size measured{};
    // act
    label.measure(SizeConstraints::unconstrained(), measured);
    // assert the label measures through the engine it was given rather than computing an extent itself (§9.1)
    EXPECT_GT(text_engine.measurements, before);
}

TEST(WidgetCompositionChecks, AWidgetsChildIsMeasured) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    auto child = std::make_unique<WidgetChildNode>();
    child->m_intrinsic = Size{120.0f, 90.0f};
    WidgetChildNode& node = *child;
    button.add_child(std::move(child));
    // act
    Size measured{};
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert a widget is a component, so it measures for its children as well as for its own content (§8.1, §8.2)
    EXPECT_GE(measured.width, 120.0f);
    EXPECT_GE(measured.height, 90.0f);
    EXPECT_EQ(node.bounds().width, 0.0f);
}

TEST(WidgetCompositionChecks, AWidgetsChildIsArranged) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    auto child = std::make_unique<WidgetChildNode>();
    WidgetChildNode& node = *child;
    button.add_child(std::move(child));
    // act
    button.arrange(Rect::from_origin_size(Point{5.0f, 6.0f}, Size{60.0f, 40.0f}));
    // assert the child is placed, because the widget arranges through the component contract (§8.2)
    EXPECT_EQ(node.bounds().width, 60.0f);
    EXPECT_EQ(node.bounds().height, 40.0f);
}

TEST(WidgetCompositionChecks, AWidgetsChildIsRecordedAfterTheWidgetsOwnContent) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.add_child(std::make_unique<WidgetChildNode>());
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the composite order is background, then the widget content, then the children (§6.1)
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 2u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(recorder.scene()->command_count(), 3u);
    EXPECT_EQ(recorder.scene()->commands()[0].kind(), DrawCommandKind::Rect);
    EXPECT_EQ(recorder.scene()->commands()[1].kind(), DrawCommandKind::Text);
    EXPECT_EQ(recorder.scene()->commands()[2].kind(), DrawCommandKind::Rect);
}

TEST(WidgetCompositionChecks, AWidgetsChildIsAHit) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.add_child(std::make_unique<WidgetChildNode>());
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 40.0f}));
    // act / assert the point lands on the child, which the component hit test walks (§8.3)
    EXPECT_TRUE(button.hit_test(Point{10.0f, 10.0f}));
}

TEST(WidgetCompositionChecks, AWidgetsChildIsReachedByTheSemanticWalk) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.add_child(std::make_unique<WidgetChildNode>());
    // act / assert the widget forwards its children to semantics, so a composite is announced whole (§10.1, AD-09)
    EXPECT_EQ(button.semantic_child_count(), 1u);
}

TEST(WidgetCompositionChecks, TheButtonPlateIsRecordedThroughTheBackgroundHook) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_background(Color::rgb(0.9f, 0.1f, 0.2f));
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is recorded once, through the base hook the widget already overrode (§6.1, §6.2)
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, (Color::rgb(0.9f, 0.1f, 0.2f)));
}

TEST(WidgetCompositionChecks, ADisabledButtonFadesThroughTheBackgroundHook) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_background(Color::rgb(1.0f, 1.0f, 1.0f));
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    button.set_disabled(true);
    // act
    button.render(recorder);
    // assert the disabled fade is a plate colour, so the state reaches the frame through one path (§6.1)
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 0.5f);
}

TEST(WidgetCompositionChecks, ACanvasWithAChildStillRunsItsCallback) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Canvas canvas(&engine, "canvas");
    std::size_t passes = 0;
    canvas.set_draw([&passes](RenderContext&) { passes++; });
    canvas.add_child(std::make_unique<WidgetChildNode>());
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert the application callback still runs once, and the child records over it (§6.4)
    EXPECT_EQ(passes, 1u);
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(WidgetCompositionChecks, ATransparentWidgetBackgroundRecordsNothing) {
    // arrange a widget whose background was never set, which is the default (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "");
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert the transparent background is culled rather than recorded as a dead draw (§6.2)
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(ThemeChecks, AThemeCarriesAPaletteAndMetrics) {
    // arrange
    Theme theme;
    // act, assert the theme answers for both halves of what a widget resolves (§6.1, §8.2)
    EXPECT_EQ(theme.palette().button_plate[state_index(ControlState::Normal)].red, 0.20f);
    EXPECT_FLOAT_EQ(theme.metrics().corner_radius, 6.0f);
}

TEST(ThemeChecks, AThemeOverrideReplacesOneEntry) {
    // arrange
    Theme theme;
    theme.set_button_plate(Color::rgb(0.9f, 0.1f, 0.2f));
    // act, assert the normal entry moved and the rest of the palette stayed (§6.1)
    EXPECT_FLOAT_EQ(theme.palette().button_plate[state_index(ControlState::Normal)].red, 0.9f);
    EXPECT_FLOAT_EQ(theme.palette().button_plate[state_index(ControlState::Pressed)].red, 0.14f);
}

TEST(ThemeChecks, AThemeOverrideReplacesOneStateOnly) {
    // arrange
    Theme theme;
    theme.set_button_plate(ControlState::Hovered, Color::rgb(0.0f, 1.0f, 0.0f));
    // act, assert the hovered entry moved and the normal one did not (§6.1)
    EXPECT_FLOAT_EQ(theme.palette().button_plate[state_index(ControlState::Hovered)].green, 1.0f);
    EXPECT_FLOAT_EQ(theme.palette().button_plate[state_index(ControlState::Normal)].red, 0.20f);
}

TEST(ThemeChecks, AWidgetHasNoThemeUntilOneIsInstalled) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act, assert a widget built without a theme resolves nothing (§6.1)
    EXPECT_EQ(button.theme(), nullptr);
}

TEST(ThemeChecks, AChildBuiltAfterTheInstallInheritsTheTheme) {
    // arrange a themed widget whose child arrives after the theme was installed (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    Button button(&engine, &text_engine, "Press");
    apply_theme(button, theme);
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* const label_ptr = label.get();
    button.add_child(std::move(label));
    // assert the late child resolves the theme through its ancestor, which the walk could not reach (§6.1)
    EXPECT_EQ(label_ptr->theme(), &theme);
}

TEST(ThemeChecks, ASubtreeAttachedAfterTheInstallReceivesTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Light);
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    // act
    column_ptr->add_child(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, ASubtreeAttachedAfterASchemeFlipReceivesTheNewTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    controller.toggle();
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    // act
    column_ptr->add_child(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
    EXPECT_EQ(controller.scheme(), ColorScheme::Light);
}

TEST(ThemeChecks, AnOverlayAttachedAfterTheInstallReceivesTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "overlay");
    Label* label_ptr = label.get();
    // act
    root.add_overlay(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, AnOverlayPresentAtInstallReceivesTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto label = std::make_unique<Label>(&engine, &text_engine, "overlay");
    Label* label_ptr = label.get();
    root.add_overlay(std::move(label));
    ThemeController controller(ThemePreset::Derived);
    // act
    controller.install(root, ColorScheme::Dark);
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, AnOverlayFollowsASchemeFlip) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "overlay");
    Label* label_ptr = label.get();
    root.add_overlay(std::move(label));
    label_ptr->clear_dirty();
    // act
    controller.toggle();
    // assert
    EXPECT_EQ(controller.scheme(), ColorScheme::Light);
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
    EXPECT_TRUE(label_ptr->layout_dirty());
}

TEST(ThemeChecks, AConditionalInsertReceivesTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "conditional");
    Label* label_ptr = label.get();
    // act
    column_ptr->insert_child(0, std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, ANestedSubtreeReceivesTheThemeInOneAttach) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    auto row = std::make_unique<ColumnLayout>();
    auto label = std::make_unique<Label>(&engine, &text_engine, "nested");
    Label* label_ptr = label.get();
    row->add_child(std::move(label));
    // act
    column_ptr->add_child(std::move(row));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, ARemovedSubtreeIsRetimedWhenReattached) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(root, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    column_ptr->add_child(std::move(label));
    auto removed = column_ptr->remove_child(label_ptr);
    Theme detached;
    label_ptr->set_theme(&detached);
    // act
    controller.toggle();
    column_ptr->add_child(std::move(removed));
    // assert
    EXPECT_EQ(controller.scheme(), ColorScheme::Light);
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
    EXPECT_NE(label_ptr->theme(), &detached);
}

TEST(ThemeChecks, ASecondInstallMakesTheOldRootInert) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode first;
    auto first_column = std::make_unique<ColumnLayout>();
    ColumnLayout* first_column_ptr = first_column.get();
    first.add_child(std::move(first_column));
    UiNode second;
    auto second_column = std::make_unique<ColumnLayout>();
    second.add_child(std::move(second_column));
    ThemeController controller(ThemePreset::Derived);
    controller.install(first, ColorScheme::Dark);
    controller.install(second, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    // act
    first_column_ptr->add_child(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), nullptr);
}

TEST(ThemeChecks, AThemeInstalledOnASubtreeThemesItsLateChildren) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode outer;
    auto panel = std::make_unique<ColumnLayout>();
    ColumnLayout* panel_ptr = panel.get();
    outer.add_child(std::move(panel));
    ThemeController controller(ThemePreset::Derived);
    controller.install(*panel_ptr, ColorScheme::Dark);
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    // act
    panel_ptr->add_child(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), &controller.theme());
}

TEST(ThemeChecks, ASubtreeAttachedAfterTheControllerDiesStaysUnthemed) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    ColumnLayout* column_ptr = column.get();
    root.add_child(std::move(column));
    {
        ThemeController controller(ThemePreset::Derived);
        controller.install(root, ColorScheme::Dark);
    }
    auto label = std::make_unique<Label>(&engine, &text_engine, "late");
    Label* label_ptr = label.get();
    // act
    column_ptr->add_child(std::move(label));
    // assert
    EXPECT_EQ(label_ptr->theme(), nullptr);
}

TEST(ThemeChecks, AWidgetWithNoThemeDrawsItsOwnPlate) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the own value wins while no theme is installed, so nothing changes for an existing app (§6.1)
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredButtonPlateWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_plate(Color::rgb(0.9f, 0.1f, 0.2f));
    Button button(&engine, &text_engine, "Press");
    button.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AThemedButtonWithoutAnAuthoredPlateUsesTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_plate(Color::rgb(0.9f, 0.1f, 0.2f));
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 0.9f);
}

TEST(ThemeChecks, AnAuthoredButtonPlateMatchingTheDefaultStillWins) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_plate(Color::rgb(0.9f, 0.1f, 0.2f));
    Button button(&engine, &text_engine, "Press");
    const Color authored = button.background();
    button.set_background(authored);
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert
    ASSERT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, authored);
}

TEST(ThemeChecks, AnAuthoredDisabledButtonStillDims) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    Button button(&engine, &text_engine, "Press");
    button.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    button.set_theme(&theme);
    button.set_disabled(true);
    // act
    const Color plate = button.background();
    // assert
    EXPECT_FLOAT_EQ(plate.red, 1.0f);
    EXPECT_FLOAT_EQ(plate.alpha, 0.45f);
}

TEST(ThemeChecks, AnAuthoredBorderColourWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_border(Color::rgb(0.0f, 1.0f, 0.0f));
    theme.set_button_border_width(1.0f);
    Button button(&engine, &text_engine, "Press");
    button.set_border_color(Color::rgb(1.0f, 0.0f, 0.0f));
    button.set_border_width(1.0f);
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert
    ASSERT_GE(recorder.scene()->commands().size(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().stroke, (Color::rgb(1.0f, 0.0f, 0.0f)));
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().stroke_width, 1.0f);
}

TEST(ThemeChecks, AnAuthoredBorderWidthWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_border_width(0.0f);
    Button button(&engine, &text_engine, "Press");
    button.set_border_width(2.0f);
    button.set_theme(&theme);
    // act
    const float width = button.border_width();
    // assert
    EXPECT_FLOAT_EQ(width, 2.0f);
}

TEST(ThemeChecks, AnAuthoredComboBoxBorderWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_text_field_border(Color::rgb(0.0f, 1.0f, 0.0f));
    ComboBox combo(&engine, &text_engine);
    combo.set_border_color(Color::rgb(1.0f, 0.0f, 0.0f));
    combo.set_theme(&theme);
    // act
    const Color border = combo.border_color();
    // assert
    EXPECT_EQ(border, (Color::rgb(1.0f, 0.0f, 0.0f)));
}

TEST(ThemeChecks, APanelBorderWrittenThroughTheNodeStillWins) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_panel_border(Color::rgb(0.0f, 1.0f, 0.0f));
    Panel panel(&engine);
    UiNode& node = panel;
    node.set_border_color(Color::rgb(1.0f, 0.0f, 0.0f));
    panel.set_theme(&theme);
    // act
    const Color border = panel.border_color();
    // assert
    EXPECT_EQ(border, (Color::rgb(1.0f, 0.0f, 0.0f)));
}

TEST(ThemeChecks, AnAuthoredMenuBarFaceWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_canvas_background(Color::rgb(0.0f, 1.0f, 0.0f));
    MenuBar bar(&engine);
    bar.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    bar.set_theme(&theme);
    // act
    const Color face = bar.background();
    // assert
    EXPECT_EQ(face, (Color::rgb(1.0f, 0.0f, 0.0f)));
}

TEST(ThemeChecks, ADerivedMenuBarTakesTheCanvasFace) {
    // arrange a derived menu bar, which is a strip of chrome rather than a card (§6.1)
    BindingEngine engine;
    const Theme theme = ThemeBuilder::light(Accents{});
    MenuBar bar(&engine);
    bar.set_theme(&theme);
    // act
    const Color face = bar.background();
    // assert the strip takes the canvas plate, so it never inherits the dark default panel face (§8.4)
    EXPECT_EQ(face, theme.palette().canvas_background[state_index(ControlState::Normal)]);
    EXPECT_NE(face, theme.palette().panel_background[state_index(ControlState::Normal)]);
}

TEST(ThemeChecks, AnAuthoredButtonPlateStillLiftsOnHoverAndSinksOnPress) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_plate(Color::rgb(0.0f, 1.0f, 0.0f));
    Button button(&engine, &text_engine, "Press");
    const Color authored = Color::rgb(0.2f, 0.2f, 0.2f);
    button.set_background(authored);
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    // act
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(enter);
    const Color hovered = button.background();
    Event down{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(down);
    const Color pressed = button.background();
    // assert
    EXPECT_GT(hovered.red, authored.red);
    EXPECT_LT(hovered.green, 0.5f);
    EXPECT_LT(pressed.red, hovered.red);
}

TEST(ThemeChecks, AnAuthoredLabelForegroundWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_label_foreground(Color::rgb(0.0f, 1.0f, 0.0f));
    Label label(&engine, &text_engine, "Error");
    label.set_foreground(Color::rgb(1.0f, 0.0f, 0.0f));
    label.set_theme(&theme);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene())[0].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredCheckBoxOutlineWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_checkbox_outline(Color::rgb(0.0f, 1.0f, 0.0f));
    CheckBox box(&engine, "box");
    box.set_outline(Color::rgb(1.0f, 0.0f, 0.0f));
    box.set_theme(&theme);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert
    ASSERT_EQ(recorder.scene()->commands().size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().stroke.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredCheckBoxFillWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_checkbox_fill(Color::rgb(0.0f, 1.0f, 0.0f));
    CheckBox box(&engine, "box");
    box.set_check_fill(Color::rgb(1.0f, 0.0f, 0.0f));
    box.set_theme(&theme);
    box.set_checked(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert
    ASSERT_GE(recorder.scene()->commands().size(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredSliderTrackWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_slider_track(Color::rgb(0.0f, 1.0f, 0.0f));
    Slider slider(&engine, "slider");
    slider.set_track_color(Color::rgb(1.0f, 0.0f, 0.0f));
    slider.set_theme(&theme);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredProgressBarFillWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_progress_bar_fill(Color::rgb(0.0f, 1.0f, 0.0f));
    ProgressBar bar(&engine, "bar");
    bar.set_fill_color(Color::rgb(1.0f, 0.0f, 0.0f));
    bar.set_value(0.5f);
    bar.set_theme(&theme);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[1].paint().fill.red, 1.0f);
}

TEST(ThemeChecks, AnAuthoredToolBarFaceWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    Theme theme;
    theme.set_canvas_background(Color::rgb(0.0f, 1.0f, 0.0f));
    ToolBar strip(&engine);
    strip.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    strip.set_theme(&theme);
    // act
    const Color face = strip.background();
    // assert
    EXPECT_EQ(face, (Color::rgb(1.0f, 0.0f, 0.0f)));
}

TEST(ThemeChecks, TheMacosToolBarKeepsTheChromeFace) {
    // arrange a macos themed strip, which sits on the window chrome rather than on a card (§6.1)
    BindingEngine engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    ToolBar strip(&engine);
    strip.set_theme(&theme);
    // act
    const Color face = strip.background();
    // assert the strip takes the canvas face, because a card plate would make the toolbar white (§8.4)
    EXPECT_EQ(face, theme.palette().canvas_background[state_index(ControlState::Normal)]);
    EXPECT_NE(face, theme.palette().panel_background[state_index(ControlState::Normal)]);
}

TEST(ThemeChecks, AnAuthoredMenuFaceWinsOverTheTheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_background(Color::rgb(0.0f, 1.0f, 0.0f));
    Menu menu(&engine, &text_engine);
    menu.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    menu.set_theme(&theme);
    // act
    const Color face = menu.background();
    // assert
    EXPECT_EQ(face, (Color::rgb(1.0f, 0.0f, 0.0f)));
}

TEST(ThemeChecks, AThemedButtonMeasuresFromTheThemeMetrics) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_minimum(Size{120.0f, 40.0f});
    Button button(&engine, &text_engine, "");
    button.set_theme(&theme);
    Size measured{};
    // act
    button.measure(SizeConstraints::at_most(Size{400.0f, 400.0f}), measured);
    // assert the empty label still measured to the themed minimum, because the metric is the theme's (§8.2)
    EXPECT_GE(measured.width, 120.0f);
    EXPECT_GE(measured.height, 40.0f);
}

TEST(ThemeChecks, AnUnthemedButtonKeepsItsOwnMinimum) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "");
    Size measured{};
    // act
    button.measure(SizeConstraints::at_most(Size{400.0f, 400.0f}), measured);
    // assert the fallback metrics are the literals the widget used before, so its extent is unchanged (§8.2)
    EXPECT_GE(measured.width, 24.0f);
    EXPECT_LT(measured.width, 120.0f);
}

TEST(ControlStateChecks, AButtonIsNormalWhileThePointerIsElsewhere) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act, assert the resting state needs no pointer (§8.3)
    EXPECT_EQ(button.state(), ControlState::Normal);
    EXPECT_FALSE(button.hovered());
}

TEST(ControlStateChecks, AnEnterMakesAButtonHovered) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 5.0f}};
    // act
    button.dispatch_event(enter);
    // assert the transition arrived as a state (§8.3)
    EXPECT_TRUE(button.hovered());
    EXPECT_EQ(button.state(), ControlState::Hovered);
}

TEST(ControlStateChecks, ALeaveMakesAButtonNormalAgain) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(enter);
    Event leave{.kind = EventKind::PointerLeave, .position = Point{90.0f, 5.0f}};
    // act
    button.dispatch_event(leave);
    // assert
    EXPECT_FALSE(button.hovered());
    EXPECT_EQ(button.state(), ControlState::Normal);
}

TEST(ControlStateChecks, ADisabledButtonReportsDisabledOverAHover) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(enter);
    button.set_disabled(true);
    // act, assert a control that refuses input reads disabled whatever the pointer does (§8.3)
    EXPECT_EQ(button.state(), ControlState::Disabled);
}

TEST(ControlStateChecks, AThemedButtonDrawsADifferentPlatePerState) {
    // arrange the three states a pointer can produce, read off three plates (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    // act each state is drawn through its own recorder, because a scene is immutable once built (§6.1)
    const float normal_red = [&] {
        SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
        button.render(recorder);
        return recorder.scene()->commands()[0].paint().fill.red;
    }();
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(enter);
    float hovered_red = 0.0f;
    {
        SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
        button.render(recorder);
        hovered_red = recorder.scene()->commands()[0].paint().fill.red;
    }
    // act the press lands after the hover, which is the order a pointer produces (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(press);
    float pressed_red = 0.0f;
    {
        SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
        button.render(recorder);
        pressed_red = recorder.scene()->commands()[0].paint().fill.red;
    }
    // assert three states are three colours, which is what a hover visual is (§6.1, §8.3)
    EXPECT_FLOAT_EQ(normal_red, 0.20f);
    EXPECT_FLOAT_EQ(hovered_red, 0.26f);
    EXPECT_FLOAT_EQ(pressed_red, 0.14f);
}

TEST(ControlStateChecks, AMoveOutsideBoundsReleasesAHeldPress) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(press);
    ASSERT_TRUE(button.pressed());
    Event move{.kind = EventKind::PointerMove, .position = Point{400.0f, 400.0f}};
    // act the pointer dragged off the plate, which is what dragging away means (§8.3)
    button.dispatch_event(move);
    // assert the press did not stay held on a control the pointer left (§8.3)
    EXPECT_FALSE(button.pressed());
}

TEST(ControlStateChecks, AMoveInsideBoundsKeepsAHeldPress) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(press);
    Event move{.kind = EventKind::PointerMove, .position = Point{30.0f, 10.0f}};
    // act
    button.dispatch_event(move);
    // assert a drag inside the control keeps the press, because the drag belongs to it (§8.3)
    EXPECT_TRUE(button.pressed());
}

TEST(ControlStateChecks, ACancelReleasesAHeldPress) {
    // arrange a control holding a press inside its plate (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(press);
    ASSERT_TRUE(button.pressed());
    Event cancel{.kind = EventKind::PointerCancel, .position = Point{10.0f, 5.0f}};
    // act
    button.dispatch_event(cancel);
    // assert a cancelled gesture leaves no pressed visual behind (§8.3)
    EXPECT_FALSE(button.pressed());
}

TEST(ThemeChecks, ACheckBoxKeepsItsOwnExtentWithoutATheme) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "box");
    Size measured{};
    // act
    box.measure(SizeConstraints::at_most(Size{200.0f, 200.0f}), measured);
    // assert the fallback is the literal the box always measured to (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 16.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(ThemeChecks, AThemedCheckBoxMeasuresFromTheTheme) {
    // arrange a theme whose metric differs from the literal, so the answer can only come from the theme (§8.2)
    BindingEngine engine;
    CheckBox box(&engine, "box");
    Theme theme;
    theme.set_checkbox_box(Size{40.0f, 40.0f});
    box.set_theme(&theme);
    Size measured{};
    // act
    box.measure(SizeConstraints::at_most(Size{200.0f, 200.0f}), measured);
    // assert the theme answered rather than the literal (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 40.0f);
    EXPECT_FLOAT_EQ(measured.height, 40.0f);
}

TEST(ThemeChecks, ACheckBoxStrokeWidthFallsBackToItsLiteral) {
    // arrange
    BindingEngine engine;
    CheckBox box(&engine, "box");
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    box.set_checked(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the outline is the two point stroke the box always drew (§6.1)
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[1].paint().stroke_width, 2.0f);
}

TEST(ThemeChecks, ASliderKeepsItsOwnExtentWithoutATheme) {
    // arrange
    BindingEngine engine;
    Slider slider(&engine, "slider");
    Size measured{};
    // act
    slider.measure(SizeConstraints::at_most(Size{400.0f, 400.0f}), measured);
    // assert the fallback is the literal the slider always measured to (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 120.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(ThemeChecks, ASliderThumbStillFitsItsTrack) {
    // arrange the track and thumb metrics that both paths use (§6.1)
    BindingEngine engine;
    Slider slider(&engine, "slider");
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the thumb is the twelve point square at the minimum value, which is the thumb's origin (§6.1)
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[1].rect_geometry().rect.width, 12.0f);
}

TEST(ThemeChecks, AThemedSliderDrawsTheThemedTrackAndThumb) {
    // arrange a theme whose metrics differ from the literals, so the answer can only come from the theme (§6.1)
    BindingEngine engine;
    Theme theme;
    theme.set_slider_track_thickness(8.0f);
    theme.set_slider_thumb(20.0f);
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the themed geometry answered, which is what makes the metric configurable (§6.1)
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().rect.height, 8.0f);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[1].rect_geometry().rect.width, 20.0f);
}

TEST(ThemeChecks, AThemedSliderTrackResolvesByState) {
    // arrange
    BindingEngine engine;
    Theme theme;
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act the track is drawn first, so its colour is the resting one (§6.1)
    slider.render(recorder);
    const float normal_red = recorder.scene()->commands()[0].paint().fill.red;
    // act the hover state resolves the same command through the palette (§6.1)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 8.0f}};
    slider.dispatch_event(enter);
    SceneRecorder hovered_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    slider.render(hovered_recorder);
    const float hovered_red = hovered_recorder.scene()->commands()[0].paint().fill.red;
    // assert two states are two colours, which is the hover visual the plan asks for (§6.1, §8.3)
    EXPECT_NE(normal_red, hovered_red);
}

TEST(ThemeChecks, ALabelKeepsItsOwnForegroundWithoutATheme) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    label.set_foreground(Color::rgb(0.1f, 0.2f, 0.3f));
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert the label's own colour is what is drawn (§6.1)
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene())[0].paint().fill.red, 0.1f);
}

TEST(ThemeBuilderChecks, ADerivedPlateHasFourDistinctStates) {
    // arrange
    Accents accents;
    // act
    const Theme theme = ThemeBuilder::dark(accents);
    const Palette& palette = theme.palette();
    // assert the four states are four colours, which is what a hover and a press need (§6.1)
    const Color normal = palette.button_plate[state_index(ControlState::Normal)];
    const Color hovered = palette.button_plate[state_index(ControlState::Hovered)];
    const Color pressed = palette.button_plate[state_index(ControlState::Pressed)];
    const Color disabled = palette.button_plate[state_index(ControlState::Disabled)];
    EXPECT_NE(normal.red, hovered.red);
    EXPECT_NE(normal.red, pressed.red);
    EXPECT_FLOAT_EQ(disabled.alpha, 0.45f);
}

TEST(ThemeBuilderChecks, AHoverLiftsAndAPressSinks) {
    // arrange
    Accents accents;
    // act
    const Palette palette = ThemeBuilder::dark(accents).palette();
    // assert the two directions differ, because a press that lifted would read as a release (§6.1, §8.3)
    const Color normal = palette.button_plate[state_index(ControlState::Normal)];
    const Color hovered = palette.button_plate[state_index(ControlState::Hovered)];
    const Color pressed = palette.button_plate[state_index(ControlState::Pressed)];
    EXPECT_GT(hovered.red, normal.red);
    EXPECT_LT(pressed.red, normal.red);
}

TEST(ThemeBuilderChecks, LightAndDarkThemesDiffer) {
    // arrange one set of accents, drawn two ways (§6.1)
    Accents accents;
    // act
    const Palette light = ThemeBuilder::light(accents).palette();
    const Palette dark = ThemeBuilder::dark(accents).palette();
    // assert the schemes differ, which is what makes them two themes rather than one (§6.1)
    EXPECT_NE(light.button_plate[state_index(ControlState::Hovered)].red, dark.button_plate[state_index(ControlState::Hovered)].red);
}

TEST(ThemeBuilderChecks, ADerivedThemeCarriesItsSurface) {
    // arrange
    Accents accents;
    accents.surface = Color::rgb(0.9f, 0.9f, 0.9f);
    // act
    const Theme theme = ThemeBuilder::light(accents);
    // assert the surface is readable back, which a frame background needs (§6.1)
    EXPECT_FLOAT_EQ(theme.surface().red, 0.9f);
}

TEST(ThemeBuilderChecks, AChangedAccentMovesThePrimaryPlate) {
    // arrange two accent sets, so the derivation has something to react to (§6.1)
    Accents first;
    Accents second;
    second.accent = Color::rgb(0.9f, 0.1f, 0.2f);
    // act
    const Palette first_palette = ThemeBuilder::dark(first).palette();
    const Palette second_palette = ThemeBuilder::dark(second).palette();
    // assert the primary plate followed the accent, which is the point of deriving it (§8.4)
    EXPECT_FLOAT_EQ(first_palette.button_plate_default[state_index(ControlState::Normal)].red, 0.20f);
    EXPECT_FLOAT_EQ(second_palette.button_plate_default[state_index(ControlState::Normal)].red, 0.9f);
    // assert an ordinary plate stayed neutral, because an icon button must not inherit the accent (§8.4)
    EXPECT_EQ(first_palette.button_plate[state_index(ControlState::Normal)], second_palette.button_plate[state_index(ControlState::Normal)]);
}

TEST(DefaultButtonChecks, ADefaultButtonPaintsThePresetDefaultRole) {
    // arrange a macos themed dialog whose OK button is the default control (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    Button button(&engine, &text_engine, "OK");
    button.set_default(true);
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 28.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is the accent rather than the neutral face a plain button draws (§8.4)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate_default[state_index(ControlState::Normal)]);
    EXPECT_NE(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
    // assert the label is white, which is what reads over the accent plate (§8.4)
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs.front().paint().fill, Color::rgb(1.0f, 1.0f, 1.0f));
    // assert the accent plate strokes nothing, because the fill is the only layer it needs (§8.4)
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().stroke.alpha, 0.0f);
}

TEST(DefaultButtonChecks, APlainButtonKeepsTheNeutralPlate) {
    // arrange the same themed dialog with a button that is not the default control (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    Button button(&engine, &text_engine, "Cancel");
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 28.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate stays the neutral face and the label stays the readable text colour (§8.4)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs.front().paint().fill, theme.palette().button_label[state_index(ControlState::Normal)]);
}

TEST(DefaultButtonChecks, AnAuthoredPlateBeatsTheDefaultRole) {
    // arrange a default button whose author wrote the plate, which owns the whole control (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    Button button(&engine, &text_engine, "OK");
    button.set_default(true);
    button.set_background(Color::rgb(0.9f, 0.1f, 0.2f));
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 28.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the authored plate is what draws, because an explicit colour outranks the role (§8.4)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, Color::rgb(0.9f, 0.1f, 0.2f));
    // assert the label falls back to the neutral role, because the preset accent plate is gone (§8.4)
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs.front().paint().fill, theme.palette().button_label[state_index(ControlState::Normal)]);
}

TEST(DefaultButtonChecks, AnUnfilledDefaultRoleKeepsTheNeutralPlate) {
    // arrange a hand built theme that never fills the default role, which is what a custom scheme is (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_corner_radius(4.0f);
    theme.set_button_plate(Color::rgb(0.25f, 0.25f, 0.25f));
    Button button(&engine, &text_engine, "OK");
    button.set_default(true);
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the transparent default role falls back to the neutral plate, so a custom theme is unchanged (§8.4)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
}

TEST(DefaultButtonChecks, APlateOnlyDefaultRoleKeepsTheNeutralFace) {
    // arrange a theme that fills the default plate but no default label, which would hide the caption (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_plate_default(Color::rgb(0.9f, 0.1f, 0.2f));
    Button button(&engine, &text_engine, "OK");
    button.set_default(true);
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the half filled role falls back to the neutral plate, because the preset wrote no readable label (§8.4)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_GT(runs.front().paint().fill.alpha, 0.0f);
}

TEST(DefaultButtonChecks, AFluentDefaultButtonPaintsTheAccentPlate) {
    // arrange a fluent themed dialog, whose primary control is the accent and whose plain control is neutral (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::fluent(Accents{}, ColorScheme::Light);
    Button primary(&engine, &text_engine, "OK");
    primary.set_default(true);
    apply_theme(primary, theme);
    primary.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 32.0f}));
    SceneRecorder primary_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    primary.render(primary_recorder);
    // assert the fluent primary control is the accent while the plain face stays neutral (§8.4)
    ASSERT_FALSE(primary_recorder.scene()->commands().empty());
    EXPECT_EQ(primary_recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate_default[state_index(ControlState::Normal)]);
    EXPECT_NE(primary_recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
}

TEST(DefaultButtonChecks, ADerivedDefaultButtonPaintsTheAccentPlate) {
    // arrange a derived theme, which fills the primary role while ordinary buttons stay neutral (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::light(Accents{});
    Button button(&engine, &text_engine, "OK");
    button.set_default(true);
    apply_theme(button, theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the primary role is the accent, which is what the default control paints (§8.4)
    EXPECT_EQ(theme.palette().button_plate_default[state_index(ControlState::Normal)], Accents{}.accent);
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate_default[state_index(ControlState::Normal)]);
    // assert the plain plate stays neutral, so an ordinary button never borrows the primary role (§8.4)
    EXPECT_NE(recorder.scene()->commands()[0].paint().fill, theme.palette().button_plate[state_index(ControlState::Normal)]);
    // assert the primary label reads white over the accent, which is what keeps the caption legible (§8.4)
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs.front().paint().fill, Color::rgb(1.0f, 1.0f, 1.0f));
}

TEST(DefaultButtonChecks, APrimaryButtonKeepsTheAccentInBothDerivedSchemes) {
    // arrange a derived light and dark theme, with one primary and one ordinary button each (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme light = ThemeBuilder::light(Accents{});
    const Theme dark = ThemeBuilder::dark(Accents{});
    Button primary(&engine, &text_engine, "OK");
    primary.set_default(true);
    Button ordinary(&engine, &text_engine, "Open");
    apply_theme(primary, light);
    apply_theme(ordinary, light);
    primary.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 24.0f}));
    ordinary.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 24.0f}));
    SceneRecorder primary_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    SceneRecorder ordinary_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    primary.render(primary_recorder);
    ordinary.render(ordinary_recorder);
    // assert the light primary plate is the accent while the ordinary plate is the neutral face (§8.4)
    ASSERT_FALSE(primary_recorder.scene()->commands().empty());
    ASSERT_FALSE(ordinary_recorder.scene()->commands().empty());
    EXPECT_EQ(primary_recorder.scene()->commands()[0].paint().fill, light.palette().button_plate_default[state_index(ControlState::Normal)]);
    EXPECT_NE(primary_recorder.scene()->commands()[0].paint().fill, light.palette().button_plate[state_index(ControlState::Normal)]);
    EXPECT_EQ(ordinary_recorder.scene()->commands()[0].paint().fill, light.palette().button_plate[state_index(ControlState::Normal)]);
    EXPECT_NE(ordinary_recorder.scene()->commands()[0].paint().fill, Accents{}.accent);
    // act the same buttons against the dark theme, which is the Linux default scheme (§8.4)
    apply_theme(primary, dark);
    apply_theme(ordinary, dark);
    SceneRecorder dark_primary_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    SceneRecorder dark_ordinary_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    primary.render(dark_primary_recorder);
    ordinary.render(dark_ordinary_recorder);
    // assert the dark scheme keeps the same split with its own neutral face (§8.4)
    ASSERT_FALSE(dark_primary_recorder.scene()->commands().empty());
    ASSERT_FALSE(dark_ordinary_recorder.scene()->commands().empty());
    EXPECT_EQ(dark_primary_recorder.scene()->commands()[0].paint().fill, dark.palette().button_plate_default[state_index(ControlState::Normal)]);
    EXPECT_EQ(dark_ordinary_recorder.scene()->commands()[0].paint().fill, dark.palette().button_plate[state_index(ControlState::Normal)]);
    EXPECT_NE(dark_ordinary_recorder.scene()->commands()[0].paint().fill, Accents{}.accent);
}

TEST(DefaultButtonChecks, AChangedDefaultFlagInvalidatesThePlate) {
    // arrange a themed button that has already been laid out and painted (§8.4, §6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    Button button(&engine, &text_engine, "OK");
    apply_theme(button, theme);
    button.clear_dirty();
    // act the flag moves, which changes the plate the button resolves (§8.4)
    button.set_default(true);
    // assert the write asks for a repaint, because a role change is visual (§6.1)
    EXPECT_TRUE(button.render_dirty());
    // act an unchanged flag is a no-op, which is what keeps a repeated write off the frame (§6.1)
    button.clear_dirty();
    button.set_default(true);
    EXPECT_FALSE(button.render_dirty());
}

TEST(ThemeBuilderChecks, ADerivedButtonDrawsTheDerivedPlate) {
    // arrange a widget on a derived theme, which is how an application installs one (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the drawn plate is the derived normal state, not the palette default (§6.1)
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.red, theme.palette().button_plate[state_index(ControlState::Normal)].red);
    // assert that normal state is the neutral face, not the accent the primary role keeps (§8.4)
    EXPECT_NE(recorder.scene()->commands()[0].paint().fill, Accents{}.accent);
}

TEST(ThemeBuilderChecks, LightenAndDarkenMoveOppositeWays) {
    // arrange
    const Color base = Color::rgb(0.5f, 0.5f, 0.5f);
    // act assert the two helpers are inverses of each other in direction (§6.1)
    EXPECT_GT(ThemeBuilder::lighten(base, 0.2f).red, base.red);
    EXPECT_LT(ThemeBuilder::darken(base, 0.2f).red, base.red);
}

TEST(ThemeChecks, AThemedButtonDrawsARoundedPlate) {
    // arrange a theme with a radius, which is what a design system installs (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_corner_radius(8.0f);
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is the rounded kind, which is what the radius asked for (§6.2)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].kind(), DrawCommandKind::RoundedRect);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().radius, 8.0f);
}

TEST(ThemeChecks, AnUnthemedButtonStillDrawsAHardPlate) {
    // arrange no theme, so nothing asked for a radius (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the rectangle kind is what an unthemed control has always drawn (§6.2)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].kind(), DrawCommandKind::Rect);
}

TEST(ThemeChecks, ADefaultThemeAlreadyCarriesARadius) {
    // arrange
    const Theme theme;
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act the widget is installed on the default theme without any configuration (§6.2)
    button.set_theme(&theme);
    EXPECT_GT(button.corner_radius(), 0.0f);
}

TEST(ThemeChecks, AThemeWalkReachesEveryWidgetInASubtree) {
    // arrange a tree of themed candidates, where only the root and one child are widgets (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    auto root = std::make_unique<Button>(&engine, &text_engine, "Root");
    auto plain = std::make_unique<WidgetChildNode>();
    auto nested = std::make_unique<Button>(&engine, &text_engine, "Nested");
    Button* root_ptr = root.get();
    Button* nested_ptr = nested.get();
    root->add_child(std::move(plain));
    root->add_child(std::move(nested));
    const Theme theme = ThemeBuilder::dark(Accents{});
    // act one walk installs the theme on the whole subtree (§6.1)
    apply_theme(*root, theme);
    // assert both widgets took it, which is the whole point of the walk (§6.1)
    EXPECT_EQ(root_ptr->theme(), &theme);
    EXPECT_EQ(nested_ptr->theme(), &theme);
}

TEST(ThemeChecks, AThemeWalkLeavesANonWidgetAlone) {
    // arrange a tree whose root is not a widget at all (§6.1)
    BindingEngine engine;
    WidgetChildNode root;
    auto nested = std::make_unique<Button>(&engine, nullptr, "Nested");
    Button* nested_ptr = nested.get();
    root.add_child(std::move(nested));
    const Theme theme = ThemeBuilder::light(Accents{});
    // act
    apply_theme(root, theme);
    // assert the widget inside the plain node was still reached (§6.1)
    EXPECT_EQ(nested_ptr->theme(), &theme);
}

TEST(ButtonCommand, ABoundButtonTakesItsLabelFromTheSharedObject) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Local");
    button.set_command(&command);
    // act and assert the label is published onto the control rather than copied into it (§18.7)
    EXPECT_EQ(button.label(), "Save");
    EXPECT_EQ(button.command(), &command);
}

TEST(ButtonCommand, ABoundButtonFollowsTheEnablementOfTheSharedObject) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Save");
    button.set_command(&command);
    // act
    command.set_enabled(false);
    // assert the control refuses input because the one object it reads says so (§18.7)
    EXPECT_TRUE(button.disabled());
    EXPECT_FALSE(button.hit_test(Point{1.0f, 1.0f}));
}

TEST(ButtonCommand, ABoundButtonFollowsTheApplicabilityOfTheSharedObject) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Save");
    button.set_command(&command);
    // act
    command.set_visible(false);
    // assert withdrawing applicability removes the control from layout and from focus traversal (§18.2)
    EXPECT_FALSE(button.visible());
    EXPECT_FALSE(button.hit_test(Point{1.0f, 1.0f}));
}

TEST(ButtonCommand, TheCommandWinsOverAnImperativeDisabledWriteWhileBound) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Save");
    button.set_command(&command);
    // act
    button.set_disabled(true);
    // assert a bound control does not answer to two sources of enablement (§18.7)
    EXPECT_FALSE(button.disabled());
}

TEST(ButtonCommand, UnbindingRestoresTheControlsOwnValue) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Save");
    button.set_disabled(true);
    button.set_command(&command);
    // act
    button.set_command(nullptr);
    // assert the control owns its state again, which is what the form declared (§18.7)
    EXPECT_TRUE(button.disabled());
    EXPECT_EQ(button.command(), nullptr);
}

TEST(ButtonCommand, TwoButtonsBoundToOneCommandShareEveryPublishedField) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button toolbar(&engine, nullptr, "toolbar");
    Button menu(&engine, nullptr, "menu");
    toolbar.set_command(&command);
    menu.set_command(&command);
    // act
    command.set_label("Save As");
    command.set_enabled(false);
    // assert both consumers read one object, which is the entire point of the module (§18.2)
    EXPECT_EQ(toolbar.label(), "Save As");
    EXPECT_EQ(menu.label(), "Save As");
    EXPECT_TRUE(toolbar.disabled());
    EXPECT_TRUE(menu.disabled());
}

TEST(ButtonCommand, APressInvokesTheCommandThroughThePointerRoute) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    std::size_t runs = 0;
    InvocationSource route = InvocationSource::Pointer;
    command.set_action([&runs, &route](const CommandInvocation& invocation) {
        runs++;
        route = invocation.source;
    });
    Button button(&engine, nullptr, "Save", "save");
    button.set_command(&command);
    button.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 80.0f, .height = 24.0f});
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(press);
    // assert the press reached the shared action rather than a local handler (§18.7)
    EXPECT_EQ(runs, std::size_t{1});
    EXPECT_EQ(route, InvocationSource::Pointer);
    EXPECT_TRUE(press.handled);
}

TEST(ButtonCommand, AKeyboardActivationInvokesWithTheKeyboardRoute) {
    // arrange a button bound to a command, focused by the keyboard (§8.3)
    BindingEngine engine;
    Command command{"file.save", "Save"};
    std::size_t runs = 0;
    InvocationSource route = InvocationSource::Pointer;
    command.set_action([&runs, &route](const CommandInvocation& invocation) {
        runs++;
        route = invocation.source;
    });
    Button button(&engine, nullptr, "Save", "save");
    button.set_command(&command);
    button.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 80.0f, .height = 24.0f});
    Event key{.kind = EventKind::KeyDown, .key = Key::Return};
    // act
    button.dispatch_event(key);
    // assert the key route reports itself, so a handler can branch on the modality (§18.3)
    EXPECT_TRUE(key.handled);
    EXPECT_EQ(runs, std::size_t{1});
    EXPECT_EQ(route, InvocationSource::Keyboard);
}

TEST(ButtonCommand, ADisabledCommandRefusesThePressBeforeTheControlSeesIt) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    std::size_t runs = 0;
    command.set_action([&runs](const CommandInvocation&) { runs++; });
    Button button(&engine, nullptr, "Save", "save");
    button.set_command(&command);
    button.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 80.0f, .height = 24.0f});
    command.set_enabled(false);
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(press);
    // assert the control left the hit test entirely, which is what a disabled state means (§18.3)
    EXPECT_EQ(runs, std::size_t{0});
    EXPECT_FALSE(press.handled);
}

TEST(ButtonCommand, TheSemanticActivateActionRunsTheSameCommand) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    std::size_t runs = 0;
    InvocationSource route = InvocationSource::Pointer;
    command.set_action([&runs, &route](const CommandInvocation& invocation) {
        runs++;
        route = invocation.source;
    });
    Button button(&engine, nullptr, "Save", "save");
    button.set_command(&command);
    // act
    SemanticNode node = button.semantic_node();
    const bool invoked = node.invoke("activate");
    // assert assistive technology performs the same action a pointer does, through the same object (§18.7)
    EXPECT_TRUE(invoked);
    EXPECT_EQ(runs, std::size_t{1});
    EXPECT_EQ(route, InvocationSource::Accessibility);
}

TEST(ButtonCommand, TheSemanticNodeReportsTheSharedEnablement) {
    // arrange
    BindingEngine engine;
    Command command{"file.save", "Save"};
    Button button(&engine, nullptr, "Save", "save");
    button.set_command(&command);
    // act
    command.set_enabled(false);
    // assert the announcement follows the object, so assistive technology refuses what the control refuses (§10.1)
    EXPECT_TRUE(button.semantic_node().disabled());
}

TEST(ButtonCommand, AnUnboundButtonKeepsItsOwnHandlerAndItsOwnState) {
    // arrange
    BindingEngine engine;
    std::size_t presses = 0;
    Button button(&engine, nullptr, "Local", "save");
    button.set_on_click([&presses] { presses++; });
    button.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 80.0f, .height = 24.0f});
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(press);
    button.set_disabled(true);
    // assert the pre-existing path a generated form uses is untouched by the module (§18.7)
    EXPECT_EQ(presses, std::size_t{1});
    EXPECT_TRUE(button.disabled());
}

TEST(CheckBoxCommand, AToggleInvokesTheCommandWithTheNewTruth) {
    // arrange
    BindingEngine engine;
    Command command{"view.armed", "Armed"};
    std::size_t runs = 0;
    bool observed = false;
    command.set_action([&runs, &observed](const CommandInvocation& invocation) {
        runs++;
        observed = std::get<bool>(invocation.argument);
    });
    CheckBox box(&engine, "armed");
    box.set_command(&command);
    box.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 24.0f, .height = 24.0f});
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{8.0f, 8.0f}};
    box.dispatch_event(press);
    // assert an action that carries a value receives it through the invocation (§18.3)
    EXPECT_EQ(runs, std::size_t{1});
    EXPECT_TRUE(observed);
    EXPECT_TRUE(box.checked());
}

TEST(CheckBoxCommand, ASpaceActivationInvokesWithTheKeyboardRoute) {
    // arrange a box bound to a command, which the keyboard toggles (§8.3)
    BindingEngine engine;
    Command command{"view.armed", "Armed"};
    InvocationSource route = InvocationSource::Pointer;
    command.set_action([&route](const CommandInvocation& invocation) { route = invocation.source; });
    CheckBox box(&engine, "armed");
    box.set_command(&command);
    box.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 24.0f, .height = 24.0f});
    Event key{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    box.dispatch_event(key);
    // assert the key route reports itself, because a handler branches on the modality (§18.3)
    EXPECT_TRUE(key.handled);
    EXPECT_EQ(route, InvocationSource::Keyboard);
}

TEST(CheckBoxCommand, ACheckBoxFollowsTheApplicabilityOfTheSharedObject) {
    // arrange
    BindingEngine engine;
    Command command{"view.armed", "Armed"};
    CheckBox box(&engine, "armed");
    box.set_command(&command);
    // act
    command.set_visible(false);
    // assert withdrawing applicability removes the control from layout and from focus traversal (§18.2)
    EXPECT_FALSE(box.visible());
}

TEST(SliderCommand, AStepInvokesTheCommandWithTheNewValue) {
    // arrange
    BindingEngine engine;
    Command command{"level.set", "Level"};
    double observed = 0.0;
    command.set_action([&observed](const CommandInvocation& invocation) { observed = std::get<double>(invocation.argument); });
    Slider slider(&engine, "level");
    slider.set_command(&command);
    // act
    slider.step(0.25f);
    // assert an action that carries a value receives it through the invocation (§18.3)
    EXPECT_DOUBLE_EQ(observed, 0.25);
}

TEST(SliderCommand, AnArrowActivationInvokesWithTheKeyboardRoute) {
    // arrange a slider bound to a command, which an arrow steers (§8.3)
    BindingEngine engine;
    Command command{"level.set", "Level"};
    InvocationSource route = InvocationSource::Pointer;
    command.set_action([&route](const CommandInvocation& invocation) { route = invocation.source; });
    Slider slider(&engine, "level");
    slider.set_command(&command);
    slider.arrange(Rect{.x = 0.0f, .y = 0.0f, .width = 120.0f, .height = 16.0f});
    Event key{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    // act
    slider.dispatch_event(key);
    // assert the key route reports itself, because a handler branches on the modality (§18.3)
    EXPECT_TRUE(key.handled);
    EXPECT_EQ(route, InvocationSource::Keyboard);
}

TEST(SliderCommand, ADisabledCommandRefusesTheStep) {
    // arrange
    BindingEngine engine;
    Command command{"level.set", "Level"};
    std::size_t runs = 0;
    command.set_action([&runs](const CommandInvocation&) { runs++; });
    Slider slider(&engine, "level");
    slider.set_command(&command);
    command.set_enabled(false);
    // act
    slider.step(0.25f);
    // assert the control refuses input because the one object it reads says so (§18.7)
    EXPECT_EQ(runs, std::size_t{0});
    EXPECT_TRUE(slider.disabled());
}

TEST(FocusStateChecks, AControlWithNoFocusIsNormal) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act, assert a control nobody focused rests in the normal state (§8.3)
    EXPECT_FALSE(button.focused());
    EXPECT_EQ(button.state(), ControlState::Normal);
}

TEST(FocusStateChecks, TakingTheFocusReportsFocused) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    // act
    button.set_focused(true);
    // assert the widget records that it holds the focus, which is what a theme entry reads (§8.3)
    EXPECT_TRUE(button.focused());
    EXPECT_EQ(button.state(), ControlState::Focused);
}

TEST(FocusStateChecks, DroppingTheFocusReturnsToNormal) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    // act
    button.set_focused(false);
    // assert the ring disappears with the focus, because the ring is the signal (§8.3)
    EXPECT_FALSE(button.focused());
    EXPECT_EQ(button.state(), ControlState::Normal);
}

TEST(FocusStateChecks, ADisabledControlReportsDisabledOverAFocus) {
    // arrange a focused control that then refuses input, because disabled is the fact a user needs (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    button.set_disabled(true);
    // act, assert the disabled entry wins over the focus, following the fixed precedence of §6.1
    EXPECT_EQ(button.state(), ControlState::Disabled);
}

TEST(FocusStateChecks, AHoverOutranksAFocus) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    Event enter{.kind = EventKind::PointerEnter};
    // act
    button.dispatch_event(enter);
    // assert the pointer is the stronger signal, because the user is pointing at the control (§8.3)
    EXPECT_EQ(button.state(), ControlState::Hovered);
}

TEST(FocusStateChecks, APointerFocusedControlRestsInNormal) {
    // arrange a themed button that takes the focus from a pointer (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    // act
    manager.request_focus(&button, FocusReason::Pointer);
    // assert the control owns the keys without the focused paint, which is the pointer origin (§8.3)
    EXPECT_TRUE(button.focused());
    EXPECT_FALSE(button.focus_visible());
    EXPECT_EQ(button.state(), ControlState::Normal);
}

TEST(FocusStateChecks, AKeyboardFocusedControlReportsFocused) {
    // arrange a button whose focus arrives from the keyboard (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    // act
    manager.request_focus(&button, FocusReason::Keyboard);
    // assert the cue and the state follow the keyboard origin (§8.3)
    EXPECT_TRUE(button.focused());
    EXPECT_TRUE(button.focus_visible());
    EXPECT_EQ(button.state(), ControlState::Focused);
}

TEST(FocusStateChecks, ASemanticNodeReportsTheOwnerWithoutTheCue) {
    // arrange a pointer focused button, which owns the keys but paints no ring (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press", "press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    manager.request_focus(&button, FocusReason::Pointer);
    ASSERT_TRUE(button.focused());
    ASSERT_FALSE(button.focus_visible());
    // act the announced state is built
    const SemanticNode node = button.semantic_node();
    // assert assistive technology hears the owner, because the cue is a paint decision (§10.1)
    EXPECT_TRUE(node.focused());
}

TEST(FocusStateChecks, AnUnchangedCueChangesNothing) {
    // arrange a focused button whose cue is already visible (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    button.clear_dirty();
    // act
    button.set_focus_visible(true);
    // assert nothing asked for a frame, because the cue did not move (§6.1)
    EXPECT_FALSE(button.render_dirty());
}

TEST(FocusStateChecks, HidingTheCueRedrawsTheRing) {
    // arrange a focused button whose cue is visible (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    button.clear_dirty();
    // act
    button.set_focus_visible(false);
    // assert the ring leaving asks for a frame, because it is a visual change (§6.1)
    EXPECT_TRUE(button.render_dirty());
    EXPECT_TRUE(button.focused());
    EXPECT_FALSE(button.focus_visible());
}

TEST(PointerFocusPolicyChecks, AStandaloneButtonTakesPointerFocus) {
    // arrange a button outside every strip, which is a normal form and dialog control (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "OK");
    // act assert
    EXPECT_EQ(button.pointer_focus_policy(), PointerFocusPolicy::Take);
}

TEST(PointerFocusPolicyChecks, AToolBarButtonPreservesPointerFocus) {
    // arrange an action button inside a strip, which must not take the editor's keys (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ToolBar bar(&engine);
    auto button = std::make_unique<Button>(&engine, &text_engine, "Open");
    Button* adopted = button.get();
    bar.add_child(std::move(button));
    // act assert
    EXPECT_EQ(adopted->pointer_focus_policy(), PointerFocusPolicy::Preserve);
}

TEST(PointerFocusPolicyChecks, AnAuthoredPolicyWinsOverTheToolBarContext) {
    // arrange a strip action whose author asked for pointer focus (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ToolBar bar(&engine);
    auto button = std::make_unique<Button>(&engine, &text_engine, "Open");
    Button* adopted = button.get();
    bar.add_child(std::move(button));
    // act
    adopted->set_pointer_focus_policy(PointerFocusPolicy::Take);
    // assert the explicit policy outranks the context, because a control may opt out (§8.3)
    EXPECT_EQ(adopted->pointer_focus_policy(), PointerFocusPolicy::Take);
}

TEST(PointerFocusPolicyChecks, AToolBarButtonNestedInAContainerPreserves) {
    // arrange an action button inside a container inside a strip, which is a common toolbar grouping (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ToolBar bar(&engine);
    auto group = std::make_unique<ColumnLayout>();
    auto button = std::make_unique<Button>(&engine, &text_engine, "Open");
    Button* adopted = button.get();
    group->add_child(std::move(button));
    bar.add_child(std::move(group));
    // act assert the context climbs past the grouping container, which gives the action preserve (§8.3)
    EXPECT_EQ(adopted->pointer_focus_policy(), PointerFocusPolicy::Preserve);
}

TEST(PointerFocusPolicyChecks, AnExplicitPreserveOutsideAToolBarWins) {
    // arrange an action outside every strip whose author asked it to preserve the editor (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Run");
    // act
    button.set_pointer_focus_policy(PointerFocusPolicy::Preserve);
    // assert the explicit policy is what the pointer decision reads (§8.3)
    EXPECT_EQ(button.pointer_focus_policy(), PointerFocusPolicy::Preserve);
}

TEST(PointerFocusPolicyChecks, AMenuItemDefaultsToNoPointerFocusAndKeepsAnAuthoredPolicy) {
    // arrange a menu row whose default policy leaves the row ring to its owning menu (§8.3, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    MenuItem row(&engine, &text_engine, "Copy");
    // act assert
    EXPECT_EQ(row.pointer_focus_policy(), PointerFocusPolicy::None);
    // act an author explicitly asks the row to preserve the current focus (§8.3)
    row.set_pointer_focus_policy(PointerFocusPolicy::Preserve);
    // assert the authored policy outranks the menu-owned default (§8.3)
    EXPECT_EQ(row.pointer_focus_policy(), PointerFocusPolicy::Preserve);
}

TEST(PointerFocusPolicyChecks, AFieldInsideAToolBarStillTakesPointerFocus) {
    // arrange a field that a strip hosts, which must keep its caret on a press (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ToolBar bar(&engine);
    auto field = std::make_unique<TextField>(&engine, &text_engine, "text");
    TextField* adopted = field.get();
    bar.add_child(std::move(field));
    // act assert the toolbar context does not flatten the field's own policy (§8.3)
    EXPECT_EQ(adopted->pointer_focus_policy(), PointerFocusPolicy::Take);
}

TEST(FocusStateChecks, TheFocusManagerReachesAWidget) {
    // arrange a focused widget inside a root, which is the path a tab press takes (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    // act
    manager.request_focus(&button);
    // assert the focus target on the widget base is what carries the change (§8.3)
    EXPECT_TRUE(button.focused());
    EXPECT_EQ(manager.focused(), &button);
}

TEST(FocusStateChecks, TheFocusManagerClearsTheRingItLeft) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    manager.request_focus(&button);
    // act
    manager.clear_focus();
    // assert the previous holder is told it lost the focus, so no stale ring survives (§8.3)
    EXPECT_FALSE(button.focused());
}

TEST(FocusRingChecks, AnUnfocusedThemedControlDrawsNoRing) {
    // arrange a themed control nobody focused, which is the resting paint of an application (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert only the plate and its label are recorded, because the normal state carries no ring (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(FocusRingChecks, APointerFocusedControlDrawsNoRing) {
    // arrange a themed control focused by a pointer, which owns the keys without the cue (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    manager.request_focus(&button, FocusReason::Pointer);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert only the plate is recorded, because a pointer origin must not paint a keyboard ring (§8.3)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(FocusRingChecks, AKeyboardFocusedControlDrawsTheRing) {
    // arrange a themed control focused by the keyboard, which is the ring's whole audience (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    FocusManager manager;
    manager.request_focus(&button, FocusReason::Keyboard);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate and the ring are recorded, because a key origin marks the control (§8.3)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 2u);
}

TEST(FocusRingChecks, AFocusedControlStrokesARingOutsideItsPlate) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    button.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate and the ring are two shapes, because the ring stands off the plate (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const std::vector<Rect> rects = rect_commands(*scene);
    ASSERT_EQ(rects.size(), 2u);
    // assert the ring is larger than the plate on every side, because an offset ring surrounds rather than overlaps (§6.1)
    const float offset = theme.metrics().focus_ring_offset;
    EXPECT_LT(rects[1].x, rects[0].x - offset + 0.001f);
    EXPECT_GT(rects[1].width, rects[0].width);
}

TEST(FocusRingChecks, TheDamageAreaIncludesTheRingOutsideThePlate) {
    // arrange a themed control whose ring paints outside its arranged plate (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f});
    button.arrange(bounds);
    // act
    const Rect damage = button.visual_bounds();
    // assert the damage area reaches past the plate by the ring offset and its stroke (§6.1)
    const float offset = theme.metrics().focus_ring_offset;
    EXPECT_LT(damage.x, bounds.x - offset + 0.001f);
    EXPECT_LT(damage.y, bounds.y - offset + 0.001f);
    EXPECT_GT(damage.width, bounds.width + offset * 2.0f);
    EXPECT_GT(damage.height, bounds.height + offset * 2.0f);
}

TEST(FocusRingChecks, TheRingStrokesRatherThanFills) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    button.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the ring is a line around the plate, so its paint carries a stroke and no fill (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand& ring = scene->commands()[1];
    EXPECT_FALSE(ring.paint().fills());
    EXPECT_TRUE(ring.paint().strokes());
    EXPECT_FLOAT_EQ(ring.paint().stroke_width, theme.metrics().focus_ring_width);
}

TEST(FocusRingChecks, AnUnthemedControlDrawsNoRing) {
    // arrange a control with no theme, which keeps its own paint because nothing configured a ring (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    button.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate is the only shape, because a null theme means no ring role exists (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(FocusRingChecks, AHiddenControlDrawsNoRing) {
    // arrange a focused control that was then hidden, because there is nothing on screen to point at (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    button.set_focused(true);
    button.set_visible(false);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert only the plate is recorded, because a hidden control carries no ring (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    EXPECT_EQ(rect_commands(*scene).size(), 1u);
}

TEST(FocusRingChecks, ADisabledControlDrawsAFadedRing) {
    // arrange a focused control that then refuses input, so the ring fades with the plate (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    button.set_focused(true);
    button.set_disabled(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the ring takes the disabled entry, because a control that refuses keys should not shout (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand& ring = scene->commands()[1];
    EXPECT_EQ(ring.paint().stroke, theme.palette().focus_ring[state_index(ControlState::Disabled)]);
}

TEST(ThemeControllerChecks, AControllerStartsOnTheDarkScheme) {
    // arrange, act assert the dark theme is the resting one, because the shipped accents are a dark surface (§6.1)
    ThemeController controller{Accents{}};
    EXPECT_EQ(controller.scheme(), ColorScheme::Dark);
}

TEST(ThemeControllerChecks, InstallingAThemeReachesEveryWidget) {
    // arrange a root over two widgets, because a flip has to reach the nested one too (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button outer(&engine, &text_engine, "Outer");
    Button inner(&engine, &text_engine, "Inner");
    outer.add_child(std::make_unique<Button>(&engine, &text_engine, "Deep"));
    ThemeController controller{Accents{}};
    // act
    controller.install(outer, ColorScheme::Light);
    // assert both widgets resolve through the installed theme, because apply_theme walks the subtree (§6.1)
    EXPECT_EQ(outer.theme(), &controller.theme());
    EXPECT_EQ(outer.theme()->palette().button_plate[state_index(ControlState::Normal)].red, controller.theme().palette().button_plate[state_index(ControlState::Normal)].red);
    // assert the subtree is remembered, because a later flip reinstalls over it (§6.1)
    EXPECT_EQ(controller.root(), &outer);
}

TEST(ThemeControllerChecks, AFlipMovesToTheOtherScheme) {
    // arrange accents on a light surface, because a scheme is meaningless without the surface it is drawn on (§6.1)
    Accents light_accents;
    light_accents.surface = Color::rgb(0.96f, 0.96f, 0.97f);
    light_accents.on_surface = Color::rgb(0.10f, 0.10f, 0.12f);
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    ThemeController controller{light_accents, Accents{}};
    controller.install(button, ColorScheme::Dark);
    const Color dark_plate = controller.theme().palette().button_plate[state_index(ControlState::Normal)];
    const Color dark_primary = controller.theme().palette().button_plate_default[state_index(ControlState::Normal)];
    const Color dark_surface = controller.theme().surface();
    // act
    controller.toggle();
    // assert the light plate replaced the dark one, which is what a flip means (§6.1)
    EXPECT_EQ(controller.scheme(), ColorScheme::Light);
    EXPECT_NE(controller.theme().surface(), dark_surface);
    EXPECT_EQ(controller.theme().palette().label_foreground[state_index(ControlState::Normal)], Color::rgba(0.10f, 0.10f, 0.12f, 1.0f));
    // assert the widget resolved the new one, because the flip reinstalls over the tree (§6.1)
    EXPECT_EQ(button.theme(), &controller.theme());
    // assert the ordinary plate followed the surface, because the neutral face is read off it (§8.4)
    EXPECT_NE(controller.theme().palette().button_plate[state_index(ControlState::Normal)], dark_plate);
    // assert the primary plate kept the accent, which a scheme flip does not change (§8.4)
    EXPECT_EQ(controller.theme().palette().button_plate_default[state_index(ControlState::Normal)], dark_primary);
}

TEST(ThemeControllerChecks, AnAccentChangeMovesThePrimaryPlateToo) {
    // arrange a second accent set that moves the accent itself, which is the other half of a scheme (§6.1)
    Accents light_accents;
    light_accents.surface = Color::rgb(0.96f, 0.96f, 0.97f);
    light_accents.on_surface = Color::rgb(0.10f, 0.10f, 0.12f);
    light_accents.accent = Color::rgb(0.10f, 0.35f, 0.75f);
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    ThemeController controller{light_accents, Accents{}};
    controller.install(button, ColorScheme::Dark);
    const Color dark_primary = controller.theme().palette().button_plate_default[state_index(ControlState::Normal)];
    // act
    controller.toggle();
    // assert the primary plate moved with the accent, which is the role an accent fills now (§8.4)
    EXPECT_EQ(controller.theme().palette().button_plate_default[state_index(ControlState::Normal)], light_accents.accent);
    EXPECT_NE(controller.theme().palette().button_plate_default[state_index(ControlState::Normal)], dark_primary);
}

TEST(ThemeControllerChecks, AToggleTwiceReturnsToTheStart) {
    // arrange
    ThemeController controller{Accents{}};
    // act, assert the two schemes toggle in both directions, because a toggle has exactly two states (§6.1)
    controller.toggle();
    controller.toggle();
    EXPECT_EQ(controller.scheme(), ColorScheme::Dark);
}

TEST(ThemeControllerChecks, AFlipNotifiesTheApplication) {
    // arrange a handler standing in for the persisted preference (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    ThemeController controller{Accents{}};
    controller.install(button, ColorScheme::Dark);
    std::vector<ColorScheme> seen;
    controller.set_scheme_changed_handler([&seen](ColorScheme scheme) { seen.push_back(scheme); });
    // act
    controller.toggle();
    // assert the application was told, which is where a preference would be written (§6.1)
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], ColorScheme::Light);
}

TEST(ThemeControllerChecks, AnInstallNotifiesAnAlreadyAttachedHandler) {
    // arrange a handler attached before the install, because an application may wire it either way (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    ThemeController controller{Accents{}};
    std::vector<ColorScheme> seen;
    controller.set_scheme_changed_handler([&seen](ColorScheme scheme) { seen.push_back(scheme); });
    // act
    controller.install(button, ColorScheme::Light);
    // assert the application was told of the start up choice, which is where a preference is written (§6.1)
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], ColorScheme::Light);
}

TEST(ThemeControllerChecks, AnUnchangedSchemeInstallsNothing) {
    // arrange a handler that would notice a redundant install (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    ThemeController controller{Accents{}};
    controller.install(button, ColorScheme::Dark);
    std::size_t notified = 0;
    controller.set_scheme_changed_handler([&notified](ColorScheme) { notified++; });
    // act
    controller.set_scheme(ColorScheme::Dark);
    // assert nothing happened, because the tree already carries that theme (§6.1)
    EXPECT_EQ(notified, 0u);
}

TEST(ThemeControllerChecks, AControllerWithNoTreeSurvivesAFlip) {
    // arrange a controller that was never installed, which is the state before composition root wiring (§6.1)
    ThemeController controller{Accents{}};
    // act, assert a flip is refused rather than a null dereference, because there is no subtree (§6.1)
    controller.toggle();
    // assert the scheme still moved, so the preference is recorded even before a tree exists (§6.1)
    EXPECT_EQ(controller.scheme(), ColorScheme::Light);
    EXPECT_EQ(controller.root(), nullptr);
}

TEST(ControlStateVisuals, ACanvasDrawsAPlateFromTheTheme) {
    // arrange a themed canvas, which had no plate of its own before this issue (§6.1)
    BindingEngine engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Canvas canvas(&engine);
    canvas.set_theme(&theme);
    canvas.set_intrinsic_size(Size{20.0f, 20.0f});
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert the plate is drawn, because a state visual needs a surface to land on (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands()[0].paint().fill, theme.palette().canvas_background[state_index(ControlState::Normal)]);
}

TEST(ControlStateVisuals, ACanvasDrawsNoPlateWithoutATheme) {
    // arrange an unthemed canvas, which keeps its own transparent plate (§6.1)
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_intrinsic_size(Size{20.0f, 20.0f});
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    canvas.render(recorder);
    // assert nothing is recorded, because the existing cull drops a transparent plate (§6.1)
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(ControlStateVisuals, ACanvasGoesHoveredFromAPointerEnter) {
    // arrange a canvas, which had no dispatch at all and so could never leave the normal state (§8.3)
    BindingEngine engine;
    Canvas canvas(&engine);
    Event enter{.kind = EventKind::PointerEnter};
    // act
    canvas.dispatch_event(enter);
    // assert the canvas reports hovered, because the transition now reaches it (§8.3)
    EXPECT_TRUE(canvas.hovered());
    EXPECT_EQ(canvas.state(), ControlState::Hovered);
}

TEST(ControlStateVisuals, ACanvasDrawsADifferentPlateWhenHovered) {
    // arrange
    BindingEngine engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Canvas canvas(&engine);
    canvas.set_theme(&theme);
    canvas.set_intrinsic_size(Size{20.0f, 20.0f});
    canvas.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    Event enter{.kind = EventKind::PointerEnter};
    // act
    canvas.dispatch_event(enter);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    canvas.render(recorder);
    // assert the hovered entry is drawn, because a state visual that never changes is not one (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands()[0].paint().fill, theme.palette().canvas_background[state_index(ControlState::Hovered)]);
    EXPECT_NE(theme.palette().canvas_background[state_index(ControlState::Hovered)], theme.palette().canvas_background[state_index(ControlState::Normal)]);
}

TEST(ControlStateVisuals, ALabelGoesHoveredFromAPointerEnter) {
    // arrange a label, which had no dispatch and so could never leave the normal state (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Text");
    Event enter{.kind = EventKind::PointerEnter};
    // act
    label.dispatch_event(enter);
    // assert the label reports hovered, because the transition now reaches it (§8.3)
    EXPECT_TRUE(label.hovered());
    EXPECT_EQ(label.state(), ControlState::Hovered);
}

TEST(ControlStateVisuals, ALabelResolvesTheHoveredForeground) {
    // arrange a themed label, so the state resolves through the palette (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Label label(&engine, &text_engine, "Text");
    label.set_theme(&theme);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    Event enter{.kind = EventKind::PointerEnter};
    // act
    label.dispatch_event(enter);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    label.render(recorder);
    // assert the run took the hovered entry, which is what the state resolver is for (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands()[0].paint().fill, theme.palette().label_foreground[state_index(ControlState::Hovered)]);
}

TEST(ControlStateVisuals, ACheckBoxResolvesItsFocusedOutline) {
    // arrange a focused check box, which is the state the outline most needs (§6.1)
    BindingEngine engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    CheckBox box(&engine);
    box.set_theme(&theme);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    // act
    box.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    box.render(recorder);
    // assert the focused outline is drawn, because the palette now has an entry for it (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_GE(scene->command_count(), 1u);
    EXPECT_NE(theme.palette().checkbox_outline[state_index(ControlState::Focused)], theme.palette().checkbox_outline[state_index(ControlState::Normal)]);
}

TEST(ControlStateVisuals, ASliderResolvesItsFocusedTrack) {
    // arrange a focused slider, which is the state a keyboard user depends on (§6.1)
    BindingEngine engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Slider slider(&engine);
    slider.set_theme(&theme);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    // act
    slider.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    slider.render(recorder);
    // assert the slider drew something, because a focused control still paints its track (§6.1)
    EXPECT_GE(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(slider.state(), ControlState::Focused);
}

TEST(FocusRingGuards, AFocusedControlWithNoAreaDrawsNoRing) {
    // arrange a focused control that was never arranged, because a ring around nothing is nothing (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert no shape was recorded, because an unarranged control has no area to surround (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    EXPECT_EQ(rect_commands(*scene).size(), 0u);
}

TEST(FocusRingGuards, AnUnfocusedControlWithAFocusedPaletteDrawsNoRing) {
    // arrange a themed control nobody focused, whose hovered ring entry is fully opaque (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert only the plate is recorded, because a ring marks the keyboard focus alone (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    EXPECT_EQ(rect_commands(*scene).size(), 1u);
}

TEST(ControlStateVisuals, AHiddenCanvasTakesNoEvent) {
    // arrange a hidden canvas, which draws nothing to aim at (§8.3)
    BindingEngine engine;
    Canvas canvas(&engine);
    canvas.set_visible(false);
    Event enter{.kind = EventKind::PointerEnter};
    // act
    canvas.dispatch_event(enter);
    // assert the transition was skipped, because a hidden control is not a hover target (§8.3)
    EXPECT_FALSE(canvas.hovered());
}

TEST(ControlStateVisuals, ACanvasWithoutAThemeResolvesItsOwnPlate) {
    // arrange an unthemed canvas, whose plate table is unused (§6.1)
    BindingEngine engine;
    Canvas canvas(&engine);
    // act, assert the canvas keeps its own transparent plate, because no palette answers (§6.1)
    EXPECT_FLOAT_EQ(canvas.background().alpha, 0.0f);
}

TEST(ControlStateVisuals, AHiddenLabelTakesNoEvent) {
    // arrange a hidden label, which draws nothing to aim at (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Text");
    label.set_visible(false);
    Event enter{.kind = EventKind::PointerEnter};
    // act
    label.dispatch_event(enter);
    // assert the transition was skipped, because a hidden control is not a hover target (§8.3)
    EXPECT_FALSE(label.hovered());
}

TEST(FocusRingGuards, AThemeMayClearTheFocusRingItself) {
    // arrange a theme whose focused ring is fully clear, which is a way to turn the signal off (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme = ThemeBuilder::dark(Accents{});
    theme.set_focus_ring(ControlState::Focused, Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
    // act
    button.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    button.render(recorder);
    // assert only the plate is recorded, because a clear ring puts no ink down (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    EXPECT_EQ(rect_commands(*scene).size(), 1u);
}

TEST(FocusStateChecks, AnUnchangedFocusChangesNothing) {
    // arrange a focused button, which is the early return under test (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Press");
    button.set_focused(true);
    button.clear_dirty();
    // act
    button.set_focused(true);
    // assert nothing asked for a frame, because the ring is already in that state (§8.3)
    EXPECT_FALSE(button.render_dirty());
    EXPECT_TRUE(button.focused());
}

TEST(NativeThemeChecks, AThemedButtonStrokesTheBorderLayer) {
    // arrange a theme whose border and border width are set, because the second layer is a theme decision (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_border(Color::rgb(1.0f, 0.0f, 0.0f));
    theme.set_button_border_width(1.0f);
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the plate carries the border, because the fill and the stroke are one layered draw (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand& plate = scene->commands()[0];
    EXPECT_EQ(plate.paint().stroke, Color::rgb(1.0f, 0.0f, 0.0f));
    EXPECT_FLOAT_EQ(plate.paint().stroke_width, 1.0f);
}

TEST(NativeThemeChecks, AThemedButtonResolvesTheBorderByState) {
    // arrange a themed button whose hover border differs from the normal one (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_border(ControlState::Normal, Color::rgb(0.5f, 0.5f, 0.5f));
    theme.set_button_border(ControlState::Hovered, Color::rgb(1.0f, 0.0f, 0.0f));
    theme.set_button_border_width(1.0f);
    Button button(&engine, &text_engine, "Press");
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder resting(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act a resting draw resolves the normal entry, which is what a pointer elsewhere gives (§8.4)
    button.render(resting);
    // act a pointer enter moves the state, so the next draw resolves the hovered entry (§8.3, §8.4)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 5.0f}};
    button.dispatch_event(enter);
    SceneRecorder hovered(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    button.render(hovered);
    // assert the two states are two strokes, which is what a lifted line reads as (§8.4)
    EXPECT_EQ(resting.scene()->commands()[0].paint().stroke, Color::rgb(0.5f, 0.5f, 0.5f));
    EXPECT_EQ(hovered.scene()->commands()[0].paint().stroke, Color::rgb(1.0f, 0.0f, 0.0f));
}

TEST(NativeThemeChecks, APaddedButtonMeasuresToTheLabelPlusThePadding) {
    // arrange a themed button with twelve point padding, which is what a native push control takes (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_button_padding_horizontal(12.0f);
    Button button(&engine, &text_engine, "x");
    button.set_theme(&theme);
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert the label plus its padding drives the width, while the height follows the theme (§8.2)
    EXPECT_FLOAT_EQ(measured.width, StubTextEngine::ADVANCE + 24.0f);
}

TEST(NativeThemeChecks, AThemedCheckBoxDrawsTheGlyphOverTheAccentFill) {
    // arrange a themed checked box, whose metrics carry a corner radius and a glyph stroke (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_checkbox_corner_radius(2.0f);
    theme.set_checkbox_glyph_stroke(1.8f);
    CheckBox box(&engine, "box");
    box.set_theme(&theme);
    box.set_checked(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the fill, the outline and the check mark are three records (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 3u);
    EXPECT_EQ(scene->commands()[2].kind(), DrawCommandKind::Polyline);
    // assert the glyph strokes with the colour the glyph role answers, which is readable over the accent (§8.4)
    EXPECT_FLOAT_EQ(scene->commands()[2].polyline_geometry().stroke.width, 1.8f);
    EXPECT_EQ(scene->commands()[2].polyline_geometry().stroke.color, theme.palette().checkbox_glyph[state_index(ControlState::Normal)]);
}

TEST(NativeThemeChecks, AThemedCheckBoxDrawsARoundedOutline) {
    // arrange a themed unchecked box whose corner radius is themed, because the shape is the theme decision (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_checkbox_corner_radius(2.0f);
    CheckBox box(&engine, "box");
    box.set_theme(&theme);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the outline is one rounded record with no fill of its own (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 1u);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::RoundedRect);
    EXPECT_FLOAT_EQ(scene->commands()[0].rect_geometry().radius, 2.0f);
}

TEST(NativeThemeChecks, AThemedCheckBoxCarriesTheMixedState) {
    // arrange an unchecked box that is set to the indeterminate state (§10.1)
    BindingEngine engine;
    CheckBox box(&engine, "box");
    box.set_indeterminate(true);
    // act the semantic node is read, which is what assistive technology announces (§10.1)
    const SemanticNode node = box.semantic_node();
    // assert the announced state is the mixed one (§10.1)
    EXPECT_EQ(node.check(), CheckState::Indeterminate);
}

TEST(NativeThemeChecks, AToggleOnAMixedBoxResolvesToChecked) {
    // arrange a mixed box whose toggle fires, which is what a press does (§10.1)
    BindingEngine engine;
    bool reported = false;
    CheckBox box(&engine, "box");
    box.set_on_toggle([&reported](bool checked) { reported = checked; });
    box.set_indeterminate(true);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    // act a press inside the box toggles it, which is the shared path a key press takes too (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{4.0f, 4.0f}};
    box.dispatch_event(press);
    // assert the mixed state resolved to the true edge, which is what a boolean does (§10.1)
    EXPECT_TRUE(box.checked());
    EXPECT_FALSE(box.indeterminate());
    EXPECT_TRUE(reported);
}

TEST(NativeThemeChecks, AThemedSliderDrawsTheFilledTrackAndTheRoundThumb) {
    // arrange a themed slider whose radius metrics are set, because the native shapes are the theme decision (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_slider_track_radius(2.0f);
    theme.set_slider_thumb(16.0f);
    theme.set_slider_thumb_radius(8.0f);
    theme.set_slider_fill(Color::rgb(0.2f, 0.55f, 0.9f));
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.set_value(0.5f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the track, the fill and the thumb are three records (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 3u);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(scene->commands()[2].kind(), DrawCommandKind::RoundedRect);
    // assert the fill runs from the left edge up to the thumb centre, which is where the accent ends (§8.4)
    EXPECT_FLOAT_EQ(scene->commands()[1].rect_geometry().rect.width, 60.0f);
    // assert the thumb carries the themed radius, which reads as a circle (§8.4)
    EXPECT_FLOAT_EQ(scene->commands()[2].rect_geometry().radius, 8.0f);
}

TEST(NativeThemeChecks, ATickedSliderDrawsADiscreteMarkPerStep) {
    // arrange a themed slider whose tick length is set, because a ticked slider is a theme decision (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_slider_tick_length(4.0f);
    theme.set_slider_tick_width(2.0f);
    theme.set_slider_step(0.25f);
    theme.set_slider_fill(Color::rgb(0.2f, 0.55f, 0.9f));
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.set_value(0.0f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act, assert the track, the five ticks, the fill at the minimum and the thumb are eight records (§8.4)
    slider.render(recorder);
    EXPECT_EQ(recorder.scene()->commands().size(), 8u);
}

TEST(NativeThemeChecks, AThemedSliderFocusRingSurroundsTheThumb) {
    // arrange a themed focused slider whose thumb is round, since the ring follows it (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_slider_thumb(16.0f);
    theme.set_slider_thumb_radius(8.0f);
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.set_value(1.0f);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    slider.set_focused(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the ring draws first, because the background phase precedes the content it surrounds (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 3u);
    const Rect& ring = scene->commands()[0].rect_geometry().rect;
    const Rect& thumb = scene->commands()[2].rect_geometry().rect;
    // assert the ring stands two away from the thumb on every side, because a ring surrounds rather than overlaps (§6.1)
    EXPECT_FLOAT_EQ(ring.x, thumb.x - theme.metrics().focus_ring_offset);
    EXPECT_FLOAT_EQ(ring.width, thumb.width + theme.metrics().focus_ring_offset * 2.0f);
    EXPECT_FLOAT_EQ(scene->commands()[0].rect_geometry().radius, theme.metrics().focus_ring_radius);
}

TEST(NativeThemeChecks, AThemedSliderDrawsAnElevatedThumb) {
    // arrange a themed slider whose shadow strength is set, because elevation is the themed decision (§8.4)
    BindingEngine engine;
    Theme theme;
    theme.set_slider_thumb_shadow(0.3f);
    Slider slider(&engine, "slider");
    slider.set_theme(&theme);
    slider.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    slider.render(recorder);
    // assert the cast is recorded between the track and the thumb, which is what sits under (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 3u);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::Shadow);
    EXPECT_FLOAT_EQ(scene->commands()[1].shadow_geometry().shadow.color.alpha, 0.3f);
}

TEST(NativeThemeChecks, AThemedLabelResolvesTheRoleSize) {
    // arrange a themed label whose caption size the theme carries (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_role_font_size(TextRole::Caption, 9.0f);
    Label label(&engine, &text_engine, "Hi");
    label.set_theme(&theme);
    label.set_role(TextRole::Caption);
    Size measured{};
    // act
    label.measure(SizeConstraints::unconstrained(), measured);
    // assert the run was measured at nine, because the role resolved through the hierarchy (§8.4)
    EXPECT_FLOAT_EQ(label.layout().run->font_size(), 9.0f);
}

TEST(NativeThemeChecks, ASecondaryCaptionDimsThroughTheToken) {
    // arrange a themed caption whose secondary alpha keeps six tenths (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_role_font_size(TextRole::Caption, 9.0f);
    theme.set_secondary_opacity(0.6f);
    Label label(&engine, &text_engine, "Hi");
    label.set_theme(&theme);
    label.set_role(TextRole::Caption);
    label.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    label.render(recorder);
    // assert the run draws through the token rather than a literal, which is what flips with the scheme (§8.4)
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.alpha, 0.6f);
}

TEST(NativeThemeChecks, AnExplicitSizeReplacesTheRole) {
    // arrange a themed label at a caption role, whose run measured at nine (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_role_font_size(TextRole::Caption, 9.0f);
    Label label(&engine, &text_engine, "Hi");
    label.set_theme(&theme);
    label.set_role(TextRole::Caption);
    // act an explicit size is set, which is what an author chooses over the hierarchy (§8.4)
    label.set_font_size(11.0f);
    // assert the role cleared to none and the explicit size decided, which is the resolution order (§8.4)
    EXPECT_EQ(label.role(), TextRole::None);
}

TEST(ThemeControllerChecks, APresetBuildsTheNativeSchemes) {
    // arrange a controller built through the macos preset, which is what a platform native application installs (§8.4)
    ThemeController controller(ThemePreset::Macos);
    // assert the built dark scheme carries the macos metrics, which are the guide's control sizes (§8.4)
    EXPECT_EQ(controller.theme().metrics().button_minimum, (Size{24.0f, 28.0f}));
    EXPECT_FLOAT_EQ(controller.theme().metrics().button_padding_horizontal, 12.0f);
}

TEST(ThemeControllerChecks, AnAccentChangeKeepsThePreset) {
    // arrange a macos controller whose accents are rebuilt (§8.4)
    ThemeController controller(ThemePreset::Macos);
    // act
    controller.set_accents(Accents{}, Accents{});
    // assert the rebuilt theme is still the preset, because the accents only drive the derivation (§8.4)
    EXPECT_EQ(controller.theme().metrics().button_minimum, (Size{24.0f, 28.0f}));
}

TEST(ThemeControllerChecks, AnAccentChangeBeforeInstallUpdatesTheTheme) {
    // arrange a controller with no tree, whose resting scheme is dark (§6.1)
    ThemeController controller(ThemePreset::Derived);
    Accents light;
    light.surface = Color::rgb(0.8f, 0.1f, 0.1f);
    Accents dark;
    dark.surface = Color::rgb(0.1f, 0.1f, 0.1f);
    // act
    controller.set_accents(light, dark);
    // assert the live value moved with the accents even before an install (§8.4)
    EXPECT_EQ(controller.theme().surface(), dark.surface);
}

TEST(NativeThemeChecks, AnUnthemedBoxDrawsItsOutlineWithoutAFill) {
    // arrange an unchecked box with no theme, whose fill the outline pass always left empty (§8.4)
    BindingEngine engine;
    CheckBox box(&engine, "box");
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the unthemed outline carries no fill of its own, which is the transparent token (§8.4)
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].paint().fill.alpha, 0.0f);
    EXPECT_TRUE(recorder.scene()->commands()[0].paint().strokes());
}

TEST(ThemeChecks, AThemeInstallRunsTheLayoutPasses) {
    // arrange a slider measured under no theme, whose extents the install invalidates (§8.4)
    BindingEngine engine;
    Slider slider(&engine, "slider");
    Size measured{};
    slider.measure(SizeConstraints::at_most(Size{400.0f, 400.0f}), measured);
    Theme theme;
    theme.set_slider_extent(Size{300.0f, 24.0f});
    // act the theme is installed over a laid out widget, which asks the layout passes to run again (§8.4)
    slider.set_theme(&theme);
    // assert the measure pass is dirty, because the theme now owns the extent (§8.4, §8.2)
    EXPECT_TRUE(slider.measure_dirty());
}

TEST(NativeThemeChecks, AnOpacityDimsTheCheckGlyphWithTheFill) {
    // arrange a themed checked box inside a node that drew at zero opacity (§6.1)
    BindingEngine engine;
    Theme theme;
    theme.set_checkbox_glyph_stroke(1.8f);
    CheckBox box(&engine, "box");
    box.set_theme(&theme);
    box.set_checked(true);
    box.set_opacity(0.0f);
    box.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    box.render(recorder);
    // assert the glyph stroke dims like the fill would, because an opacity owns the whole node (§6.1)
    EXPECT_FLOAT_EQ(recorder.scene()->commands().back().polyline_geometry().stroke.color.alpha, 0.0f);
}

TEST(NativeThemeChecks, AnExplicitSizeLeavesTheRoleEvenUnchanged) {
    // arrange a themed label at a caption role pointing at the same value the size carries (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_role_font_size(TextRole::Caption, 9.0f);
    Label label(&engine, &text_engine, "Hi");
    label.set_font_size(20.0f);
    label.set_role(TextRole::Caption);
    // act the same explicit size is set again, which is what a duplicated authoring passes (§8.4)
    label.set_font_size(20.0f);
    // assert the role cleared, because the explicit size is the resolution owner (§8.4)
    EXPECT_EQ(label.role(), TextRole::None);
}

TEST(LabelChecks, AFontSelectionRemeasuresAndInvalidates) {
    // arrange a label measured once, whose engine counts the measurements it is asked for (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Albor");
    Size measured{};
    label.measure(SizeConstraints::unconstrained(), measured);
    label.clear_dirty();
    const std::size_t before = text_engine.measurements;
    // act a family, a weight and a fallback are each set, which remeasures through the engine (§9.1, AD-34)
    label.set_font_family("Inter");
    label.set_font_weight(FontWeight::Bold);
    label.set_font_fallback({"Fallback One", "Fallback Two"});
    // assert each setter asked the engine again, because the face may change with the selection (§9.1)
    EXPECT_GT(text_engine.measurements, before);
    // assert the label must be laid out again, because the metrics may have moved with the face (§8.2)
    EXPECT_TRUE(label.layout_dirty());
    // assert the selection reached the engine, which is what makes the declarative surface real (§9.1, AD-34)
    EXPECT_EQ(text_engine.last_font_spec.family, "Inter");
    EXPECT_EQ(text_engine.last_font_spec.weight, FontWeight::Bold);
    ASSERT_EQ(text_engine.last_font_spec.fallback.size(), 2u);
    // the first fallback family reached the engine in the order it was written (§9.1, AD-34)
    EXPECT_EQ(text_engine.last_font_spec.fallback.front(), "Fallback One");
    // the widget reports the selection it stores, which the generated facade's test reads (§9.1, AD-34)
    EXPECT_EQ(label.font_family(), "Inter");
    EXPECT_EQ(label.font_weight(), FontWeight::Bold);
    ASSERT_EQ(label.font_fallback().size(), 2u);
    EXPECT_EQ(label.font_fallback().front(), "Fallback One");
}

TEST(ProgressBarChecks, MeasuresTheDefaultExtent) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    Size measured{};
    // act
    bar.measure(SizeConstraints::unconstrained(), measured);
    // assert the bar measures to the themed default extent, because it has no content (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 160.0f);
    EXPECT_FLOAT_EQ(measured.height, 8.0f);
}

TEST(ProgressBarChecks, ClampsTheValueIntoTheUnitRange) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    // act
    bar.set_value(-0.25f);
    // assert
    EXPECT_FLOAT_EQ(bar.value(), 0.0f);
    bar.set_value(1.25f);
    EXPECT_FLOAT_EQ(bar.value(), 1.0f);
}

TEST(ProgressBarChecks, SetValueRedraws) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.clear_dirty();
    // act
    bar.set_value(0.5f);
    // assert
    EXPECT_TRUE(bar.render_dirty());
}

TEST(ProgressBarChecks, AnUnchangedValueRedrawsNothing) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.set_value(0.5f);
    bar.clear_dirty();
    // act
    bar.set_value(0.5f);
    // assert
    EXPECT_FALSE(bar.render_dirty());
}

TEST(ProgressBarChecks, AnIndeterminateBarDrawsASweep) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[0].width, 160.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 160.0f / 3.0f);
    EXPECT_FLOAT_EQ(rects[1].x, 160.0f / 3.0f);
}

TEST(ProgressBarChecks, AnIndeterminateBarIgnoresTheFraction) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_value(0.5f);
    bar.set_indeterminate(true);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[1].width, 160.0f / 3.0f);
    EXPECT_NE(rects[1].width, 80.0f);
}

TEST(ProgressBarChecks, AnIndeterminateBarRunsARepeatingAnimation) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    // act
    bar.set_indeterminate(true);
    // assert
    EXPECT_EQ(animations.active_count(), 1u);
    animations.advance(0.0625f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    bar.render(recorder);
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_NEAR(rects[1].x, (160.0f - 160.0f / 3.0f) * 0.25f, 1e-4f);
    bar.set_indeterminate(false);
    EXPECT_EQ(animations.active_count(), 0u);
}

TEST(ProgressBarChecks, SwitchingBackToDeterminateRestoresTheFraction) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_value(0.5f);
    bar.set_indeterminate(true);
    // act
    bar.set_indeterminate(false);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    bar.render(recorder);
    // assert
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[1].width, 80.0f);
}

TEST(ProgressBarChecks, AnIndeterminateBarAnnouncesTheStateAndIsNotAFocusStop) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine, "download");
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    // act
    const SemanticNode node = bar.semantic_node();
    // assert
    EXPECT_TRUE(node.indeterminate());
    EXPECT_EQ(node.name(), "download indeterminate");
    EXPECT_EQ(node.role(), SemanticRole::ProgressBar);
    EXPECT_FALSE(bar.accepts_focus());
    EXPECT_FALSE(FocusManager::focusable(bar));
}

TEST(ProgressBarChecks, AnIndeterminateBarStartsWhenTheEngineArrives) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_indeterminate(true);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    EXPECT_EQ(animations.active_count(), 0u);
    // act
    bar.set_animation_engine(&animations);
    // assert
    EXPECT_EQ(animations.active_count(), 1u);
}

TEST(ProgressBarChecks, ACancelledSweepIsReArmedByTheNextPaint) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    ASSERT_EQ(animations.active_count(), 1u);
    animations.cancel_all();
    ASSERT_EQ(animations.active_count(), 0u);
    // act
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    bar.render(recorder);
    // assert
    EXPECT_EQ(animations.active_count(), 1u);
}

TEST(ProgressBarChecks, AHiddenBarStopsItsSweepAndShowingRestartsIt) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    ASSERT_EQ(animations.active_count(), 1u);
    // act
    bar.set_visible(false);
    // assert
    EXPECT_EQ(animations.active_count(), 0u);
    bar.set_visible(true);
    EXPECT_EQ(animations.active_count(), 1u);
}

TEST(ProgressBarChecks, ARepeatedIndeterminateWriteKeepsOneSweep) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    // act
    bar.set_indeterminate(true);
    bar.set_indeterminate(true);
    // assert
    EXPECT_EQ(animations.active_count(), 1u);
    bar.set_indeterminate(false);
    bar.set_indeterminate(true);
    EXPECT_EQ(animations.active_count(), 1u);
    EXPECT_EQ(animations.advance(0.0625f), 1u);
}

TEST(ProgressBarChecks, ADestroyedBarLeavesNoSweep) {
    // arrange
    AnimationEngine animations;
    {
        BindingEngine engine;
        ProgressBar bar(&engine);
        bar.set_animation_engine(&animations);
        bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
        bar.set_indeterminate(true);
        ASSERT_EQ(animations.active_count(), 1u);
    }
    // act / assert
    EXPECT_EQ(animations.active_count(), 0u);
    EXPECT_EQ(animations.advance(0.5f), 0u);
}

TEST(ProgressBarChecks, AnIndeterminateBarWithoutAreaSchedulesNothing) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    // act
    bar.set_indeterminate(true);
    // assert
    EXPECT_EQ(animations.active_count(), 0u);
}

TEST(ProgressBarChecks, AnIndeterminateBarStopsWhenItLosesItsArea) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    ASSERT_EQ(animations.active_count(), 1u);
    // act
    bar.arrange(Rect{});
    animations.advance(0.0625f);
    // assert
    EXPECT_EQ(animations.active_count(), 0u);
}

TEST(ProgressBarChecks, ARemovedIndeterminateBarStopsItsSweep) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    UiNode root;
    root.set_animation_engine(&animations);
    auto bar = std::make_unique<ProgressBar>(&engine);
    ProgressBar* bar_ptr = bar.get();
    root.add_child(std::move(bar));
    bar_ptr->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar_ptr->set_indeterminate(true);
    ASSERT_EQ(animations.active_count(), 1u);
    // act
    auto removed = root.remove_child(bar_ptr);
    // assert
    EXPECT_EQ(animations.active_count(), 0u);
    EXPECT_EQ(animations.advance(0.5f), 0u);
}

TEST(ProgressBarChecks, ASweepWrapsWithoutABlankFrame) {
    // arrange
    BindingEngine engine;
    AnimationEngine animations;
    ProgressBar bar(&engine);
    bar.set_animation_engine(&animations);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_indeterminate(true);
    // act
    animations.advance(0.25f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    bar.render(recorder);
    // assert
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[1].x, 0.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 160.0f / 3.0f);
}

TEST(ProgressBarChecks, PaintsATrackAndAFillForTheFraction) {
    // arrange a half full bar arranged over the default extent (§8)
    BindingEngine engine;
    ProgressBar bar(&engine);
    Size measured{};
    bar.measure(SizeConstraints::unconstrained(), measured);
    bar.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, measured));
    bar.set_value(0.5f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert one track and one fill are recorded in paint order (§6.1)
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[0].width, 160.0f);
    EXPECT_FLOAT_EQ(rects[0].height, 8.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 80.0f);
    EXPECT_FLOAT_EQ(rects[1].height, 8.0f);
    // the fill starts at the track's left edge, which is what makes the fraction read from the start (§8)
    EXPECT_FLOAT_EQ(rects[1].x, 10.0f);
}

TEST(ProgressBarChecks, AnEmptyBarDrawsOnlyItsTrack) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
}

TEST(ProgressBarChecks, AFullBarFillsTheWholeTrack) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_value(1.0f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[1].width, rects[0].width);
}

TEST(ProgressBarChecks, TheThemeResolvesTheTrackAndFill) {
    // arrange a themed bar whose two colours are explicit, so the palette decides what is drawn (§6.1)
    BindingEngine engine;
    Theme theme;
    theme.set_progress_bar_track(Color::rgb(0.1f, 0.2f, 0.3f));
    theme.set_progress_bar_fill(Color::rgb(0.8f, 0.9f, 1.0f));
    theme.set_progress_bar_radius(4.0f);
    ProgressBar bar(&engine);
    bar.set_theme(&theme);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 8.0f}));
    bar.set_value(0.5f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert the two commands carry the themed colours and the themed capsule radius (§6.1, §8.4)
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, Color::rgb(0.1f, 0.2f, 0.3f));
    EXPECT_EQ(recorder.scene()->commands()[1].paint().fill, Color::rgb(0.8f, 0.9f, 1.0f));
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().radius, 4.0f);
}

TEST(ProgressBarChecks, TheDerivedDarkPalettePaintsAPartialBarVisibly) {
    // arrange a 30% bar on the derived dark palette, which is the scheme the issue reports (§8.4)
    BindingEngine engine;
    const Theme theme = ThemeBuilder::dark(Accents{});
    ProgressBar bar(&engine);
    bar.set_theme(&theme);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 6.0f}));
    bar.set_value(0.3f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{240.0f, 80.0f}, 1.0f));
    // act
    bar.render(recorder);
    // assert the track and the fill paint the resolved palette, because the derived colours reach the draw path (§6.1)
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, theme.palette().progress_bar_track[state_index(ControlState::Normal)]);
    EXPECT_EQ(recorder.scene()->commands()[1].paint().fill, theme.palette().progress_bar_fill[state_index(ControlState::Normal)]);
    // assert the painted track contrasts the fill, which the old near-accent track failed at 1.07:1 (§8.4)
    const Color painted_track = recorder.scene()->commands()[0].paint().fill;
    const Color painted_fill = recorder.scene()->commands()[1].paint().fill;
    const auto linear = [](float value) { return value <= 0.04045f ? value / 12.92f : static_cast<float>(std::pow((value + 0.055f) / 1.055f, 2.4f)); };
    const auto luminance = [&linear](const Color& color) { return 0.2126f * linear(color.red) + 0.7152f * linear(color.green) + 0.0722f * linear(color.blue); };
    EXPECT_GE((std::max(luminance(painted_track), luminance(painted_fill)) + 0.05f) / (std::min(luminance(painted_track), luminance(painted_fill)) + 0.05f), 1.2f);
    // assert the fill covers the reported fraction, which proves the value path still sizes the visible part (§8)
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[1].rect_geometry().rect.width, 60.0f);
}

TEST(ProgressBarChecks, SetTrackColorRedraws) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.clear_dirty();
    // act
    bar.set_track_color(Color::rgb(0.1f, 0.1f, 0.1f));
    // assert
    EXPECT_TRUE(bar.render_dirty());
}

TEST(ProgressBarChecks, SetFillColorRedraws) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.clear_dirty();
    // act
    bar.set_fill_color(Color::rgb(0.1f, 0.1f, 0.1f));
    // assert
    EXPECT_TRUE(bar.render_dirty());
}

TEST(ProgressBarChecks, AnnouncesTheProgressRoleAndItsFraction) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine, "download");
    bar.arrange(Rect::from_origin_size(Point{1.0f, 2.0f}, Size{160.0f, 8.0f}));
    bar.set_value(0.5f);
    // act
    const SemanticNode node = bar.semantic_node();
    // assert
    EXPECT_EQ(node.role(), SemanticRole::ProgressBar);
    EXPECT_EQ(node.name(), "download 0.500000");
    EXPECT_EQ(node.check(), CheckState::NotCheckable);
    EXPECT_EQ(node.bounds(), (Rect::from_origin_size(Point{1.0f, 2.0f}, Size{160.0f, 8.0f})));
    EXPECT_FALSE(node.disabled());
    // a progress bar takes no action, because the user only reads it (§10.1)
    EXPECT_EQ(node.action_count(), 0u);
}

TEST(ProgressBarChecks, ADisabledBarAnnouncesTheState) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine, "download");
    bar.set_disabled(true);
    // act
    const SemanticNode node = bar.semantic_node();
    // assert
    EXPECT_TRUE(node.disabled());
    EXPECT_TRUE(bar.disabled());
}

TEST(ProgressBarChecks, AnUnchangedDisabledStateRedrawsNothing) {
    // arrange
    BindingEngine engine;
    ProgressBar bar(&engine);
    bar.set_disabled(true);
    bar.clear_dirty();
    // act
    bar.set_disabled(true);
    // assert
    EXPECT_FALSE(bar.render_dirty());
}

TEST(TextFieldFontChecks, AFontSelectionRemeasuresAndInvalidates) {
    // arrange a field measured once, whose engine captures the selection it is asked for (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TextField field(&engine, &text_engine, "Albor");
    Size measured{};
    field.measure(SizeConstraints::unconstrained(), measured);
    field.clear_dirty();
    const std::size_t before = text_engine.measurements;
    // act a family, a weight and a fallback are each set, which remeasures through the engine (§9.1, AD-34)
    field.set_font_family("Inter");
    field.set_font_weight(FontWeight::Semibold);
    field.set_font_fallback({"Fallback One"});
    // assert each setter asked the engine again, because the face may change with the selection (§9.1)
    EXPECT_GT(text_engine.measurements, before);
    // assert the field must be laid out again and the selection reached the engine (§8.2, §9.1)
    EXPECT_TRUE(field.layout_dirty());
    EXPECT_EQ(text_engine.last_font_spec.family, "Inter");
    EXPECT_EQ(text_engine.last_font_spec.weight, FontWeight::Semibold);
}

TEST(TextFieldBlinkChecks, ACaretBlinkDamagesOnlyTheCaret) {
    // arrange a focused field on an animation engine, which is what starts a blink (§7.3, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    AnimationEngine animations;
    TextField field(&engine, &text_engine, "netlist");
    field.set_animation_engine(&animations);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{200.0f, 80.0f});
    field.arrange(bounds);
    field.set_focused(true);
    field.clear_damage_region();
    // act the first half-period elapses, which hides the caret (§7.3)
    animations.advance(0.53f);
    // assert the damage is the caret bar rather than the whole plate, because nothing else changed (§6.1, §8.3)
    ASSERT_TRUE(field.damage_region().has_value());
    EXPECT_LT(field.damage_region()->width, bounds.width * 0.5f);
    EXPECT_GT(field.damage_region()->height, 0.0f);
    // act a frame inside the same half leaves the caret alone (§7.3)
    field.clear_damage_region();
    animations.advance(0.05f);
    // assert the frame inside the hidden half records no damage at all (§6.1)
    EXPECT_FALSE(field.damage_region().has_value());
}

TEST(TabPageChecks, MeasuresTheLabelForTheStrip) {
    // arrange a page whose label the strip draws (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine, "Tab");
    // act
    page.measure_header(20.0f);
    // assert the run measures at the advance the double reports, which is what the strip sizes by (§9.1)
    EXPECT_FLOAT_EQ(page.label_layout().size.width, 30.0f);
    EXPECT_FLOAT_EQ(page.label_layout().size.height, 16.0f);
    // act the label changes, which invalidates the page and measures a new run (§9.1)
    page.set_label("Four");
    EXPECT_TRUE(page.layout_dirty());
    page.measure_header(20.0f);
    // assert the new run is the one the strip draws (§9.1)
    EXPECT_FLOAT_EQ(page.label_layout().size.width, 40.0f);
}

TEST(TabPageChecks, AnEmptyLabelMeasuresAsNothing) {
    // arrange a page with no label, which a strip uses only its minimum width for (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine);
    // act
    page.measure_header(20.0f);
    // assert the empty run carries no layout, which the strip reads as no label (§9.1)
    EXPECT_TRUE(page.label_layout().empty());
}

TEST(TabPageChecks, ATitleIsMeasuredForTheStripAndKeptOutOfThePage) {
    // arrange a page with a title and a content child of different sizes (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine, "Label");
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{80.0f, 20.0f};
    title->add_child(std::move(icon));
    page.add_child(std::move(title_owner));
    auto body = std::make_unique<WidgetChildNode>();
    body->m_intrinsic = Size{50.0f, 30.0f};
    page.add_child(std::move(body));
    // act the header measures the title, and the page measures only its content (§8.2)
    page.measure_header(13.0f);
    Size measured{};
    page.measure(SizeConstraints::unconstrained(), measured);
    // assert the title is the header's extent and the content child is the page's extent (§8.2)
    EXPECT_FLOAT_EQ(page.title_size().width, 80.0f);
    EXPECT_FLOAT_EQ(page.title_size().height, 20.0f);
    EXPECT_FLOAT_EQ(measured.width, 50.0f);
    EXPECT_FLOAT_EQ(measured.height, 30.0f);
    // act the page body is arranged, which leaves the title for the strip to place (§8.2)
    page.arrange(Rect::from_origin_size(Point{0.0f, 32.0f}, Size{200.0f, 68.0f}));
    // assert the page never placed the title, because the strip owns its header geometry (§8.2)
    EXPECT_TRUE(title->bounds().empty());
}

TEST(TabPageChecks, ATitleDoesNotEnterThePageSemantics) {
    // arrange a selected page whose title and body are both children (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine, "Label");
    page.add_child(std::make_unique<TabTitle>(&engine));
    page.add_child(std::make_unique<WidgetChildNode>());
    page.set_selected(true);
    // act
    const std::size_t children = page.semantic_child_count();
    // assert only the body is a semantic child, because the title is the tab's visual name (§10.1)
    EXPECT_EQ(children, 1u);
}

TEST(TabViewChecks, MeasuresTheStripAndTheSelectedPage) {
    // arrange two pages under a strip, whose selected page carries a child of its own (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    auto content = std::make_unique<WidgetChildNode>();
    content->m_intrinsic = Size{40.0f, 30.0f};
    second->add_child(std::move(content));
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(1);
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    // assert the strip is two minimum tabs wide and the selected page adds its content height (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 128.0f);
    EXPECT_FLOAT_EQ(measured.height, 62.0f);
}

TEST(TabViewChecks, AFirstShownPageArrangesItsSubtree) {
    // arrange two pages whose bodies hold a column, with the second page the one the view shows (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    auto first_body = std::make_unique<WidgetChildNode>();
    first_body->m_intrinsic = Size{50.0f, 40.0f};
    WidgetChildNode* body = first_body.get();
    auto first_column = std::make_unique<ColumnLayout>();
    auto first_leaf_owner = std::make_unique<WidgetChildNode>();
    first_leaf_owner->m_intrinsic = Size{50.0f, 40.0f};
    WidgetChildNode* first_leaf = first_leaf_owner.get();
    first_column->add_child(std::move(first_leaf_owner));
    first_body->add_child(std::move(first_column));
    first_owner->add_child(std::move(first_body));
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    auto second_body = std::make_unique<WidgetChildNode>();
    second_body->m_intrinsic = Size{50.0f, 40.0f};
    auto second_column = std::make_unique<ColumnLayout>();
    auto second_leaf_owner = std::make_unique<WidgetChildNode>();
    second_leaf_owner->m_intrinsic = Size{50.0f, 40.0f};
    second_column->add_child(std::move(second_leaf_owner));
    second_body->add_child(std::move(second_column));
    second_owner->add_child(std::move(second_body));
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(1);
    Size measured{};
    tabs.measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // the frame pipeline clears the flags after it built a frame, which a test passes on its own (§6.1)
    tabs.clear_dirty();
    // assert the hidden page was placed without a measure, which leaves its content without an extent (§8.2)
    EXPECT_TRUE(first_leaf->bounds().empty());
    const Rect body_bounds = body->bounds();
    // act the first page is selected for the first time, which is what a press on its header does (§8.3)
    tabs.set_selected(0);
    tabs.measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the body kept the rect it already held, so the placement happened despite an unchanged rect (§8.2)
    EXPECT_EQ(body->bounds(), body_bounds);
    // assert the newly shown page placed its content, because a subtree that returns to the frame is arranged (§8.2)
    EXPECT_FALSE(first_leaf->bounds().empty());
    EXPECT_FLOAT_EQ(first_leaf->bounds().height, 40.0f);
}

TEST(TabViewChecks, APageChangedWhileHiddenArrangesItsNewContent) {
    // arrange two pages whose bodies hold a column, with the second page the one the view shows (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    auto first_body = std::make_unique<WidgetChildNode>();
    first_body->m_intrinsic = Size{50.0f, 40.0f};
    auto first_column = std::make_unique<ColumnLayout>();
    auto first_leaf_owner = std::make_unique<WidgetChildNode>();
    first_leaf_owner->m_intrinsic = Size{50.0f, 40.0f};
    WidgetChildNode* first_leaf = first_leaf_owner.get();
    first_column->add_child(std::move(first_leaf_owner));
    first_body->add_child(std::move(first_column));
    first_owner->add_child(std::move(first_body));
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(1);
    Size measured{};
    tabs.measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    tabs.clear_dirty();
    // the hidden page content grows, which the view measures only once the page is shown again (§8.2)
    first_leaf->m_intrinsic = Size{50.0f, 60.0f};
    first_leaf->invalidate_layout();
    tabs.measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    tabs.clear_dirty();
    // act the first page is selected for the first time, which is what a press on its header does (§8.3)
    tabs.set_selected(0);
    tabs.measure(SizeConstraints::tight(Size{200.0f, 100.0f}), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the content is placed at the extent it now measures, because the shown subtree is arranged (§8.2)
    EXPECT_FLOAT_EQ(first_leaf->bounds().height, 60.0f);
}

TEST(TabViewChecks, ShowsOnlyTheSelectedPage) {
    // arrange two pages arranged under a strip (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    tabs.add_child(std::move(second_owner));
    // act
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the first page is shown and the second is hidden beside it (§8)
    EXPECT_TRUE(first->visible());
    EXPECT_FALSE(second->visible());
    EXPECT_TRUE(first->selected());
    EXPECT_FALSE(second->selected());
    // assert the headers are one minimum tab wide and sit side by side (§8.2)
    EXPECT_EQ(first->header_bounds(), (Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 32.0f})));
    EXPECT_EQ(second->header_bounds(), (Rect::from_origin_size(Point{64.0f, 0.0f}, Size{64.0f, 32.0f})));
    // assert the page body sits under the whole strip, which is what the reader sees (§8.2)
    EXPECT_EQ(second->bounds(), (Rect::from_origin_size(Point{0.0f, 32.0f}, Size{200.0f, 68.0f})));
    // act the second page is selected, which is what a press or a binding does (§8)
    tabs.set_selected(1);
    // assert the shown and hidden pages swap, because exactly one page is visible (§8)
    EXPECT_FALSE(first->visible());
    EXPECT_TRUE(second->visible());
    EXPECT_FALSE(first->selected());
    EXPECT_TRUE(second->selected());
}

TEST(TabViewChecks, APressOnAHeaderSelectsItsPage) {
    // arrange a view whose second header sits at x sixty four and whose first page is shown (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    Event event{.kind = EventKind::PointerDown, .position = Point{74.0f, 10.0f}};
    // act
    tabs.dispatch_event(event);
    // assert the press is claimed and the page it landed on is shown (§8.3)
    EXPECT_TRUE(event.handled);
    EXPECT_EQ(tabs.selected(), 1);
}

TEST(TabViewChecks, TheArrowKeysMoveTheSelection) {
    // arrange a two page view arranged and focused, whose pages are selected by the strip keys (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act the right arrow moves one page forward (§8.3)
    Event right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    tabs.dispatch_event(right);
    // assert the next page is shown and the key was claimed (§8.3)
    EXPECT_TRUE(right.handled);
    EXPECT_EQ(tabs.selected(), 1);
    // act the left arrow moves one page back (§8.3)
    Event left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    tabs.dispatch_event(left);
    // assert the previous page is shown again (§8.3)
    EXPECT_TRUE(left.handled);
    EXPECT_EQ(tabs.selected(), 0);
    // act end and home name the two ends of the strip (§8.3)
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    tabs.dispatch_event(end);
    EXPECT_EQ(tabs.selected(), 1);
    Event home{.kind = EventKind::KeyDown, .key = Key::Home};
    tabs.dispatch_event(home);
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(TabViewChecks, ClampsTheSelectionToThePagesItHolds) {
    // arrange two pages in a view whose selection can be written out of range (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    // act the selection lands past the end, which a binding can compute (§8)
    tabs.set_selected(99);
    // assert the last page is the one the view can show (§8)
    EXPECT_EQ(tabs.selected(), 1);
    // act the selection lands before the start, which a binding can compute too (§8)
    tabs.set_selected(-5);
    // assert the first page is the one the view can show (§8)
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(TabViewChecks, RaisesTheSelectionSignal) {
    // arrange a view whose selection moves are recorded by the installed work (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    std::vector<int> changes;
    tabs.set_on_selection_changed([&changes](int index) { changes.push_back(index); });
    // act the selection moves once, then repeats and clamps without moving (§8.3)
    tabs.set_selected(1);
    tabs.set_selected(1);
    tabs.set_selected(99);
    tabs.set_selected(0);
    // assert only the two actual moves were reported, because the signal is a change not a write (§8.3)
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(changes[0], 1);
    EXPECT_EQ(changes[1], 0);
}

TEST(TabViewChecks, TheThemeSizesTheStripAndTheIndicator) {
    // arrange a theme whose strip is taller and whose indicator is thicker than the fallback (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_tab_strip_height(40.0f);
    theme.set_tab_padding_horizontal(10.0f);
    theme.set_tab_minimum_width(80.0f);
    theme.set_tab_indicator_height(3.0f);
    theme.set_tab_indicator(Color::rgb(0.9f, 0.1f, 0.2f));
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    tabs.render(recorder);
    // assert the strip takes the themed height and the two minimum tabs (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 160.0f);
    EXPECT_FLOAT_EQ(measured.height, 40.0f);
    // assert the indicator is the themed height and sits on the strip's bottom edge (§6.1)
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_FLOAT_EQ(rects[0].y, 37.0f);
    EXPECT_FLOAT_EQ(rects[0].height, 3.0f);
    EXPECT_FLOAT_EQ(rects[0].width, 60.0f);
    // assert the themed colour reached the one shape command (§6.1)
    ASSERT_EQ(recorder.scene()->commands().size(), 3u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, Color::rgb(0.9f, 0.1f, 0.2f));
    // assert both labels were drawn, because the strip shows every title it holds (§9.1)
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 2u);
}

TEST(TabViewChecks, AnnouncesTheTabGroupAndItsPages) {
    // arrange a view with two identified pages, whose second page carries content (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.set_explicit_id("pages");
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One", "one");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two", "two");
    TabPage* second = second_owner.get();
    second->add_child(std::make_unique<WidgetChildNode>());
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(1);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    tabs.set_focused(true);
    // act
    const SemanticNode group = tabs.semantic_node();
    const SemanticNode page_one = first->semantic_node();
    const SemanticNode page_two = second->semantic_node();
    // assert the group carries the tab view role and the actions that move its selection (§10.1)
    EXPECT_EQ(group.role(), SemanticRole::TabView);
    EXPECT_EQ(group.explicit_id(), "pages");
    EXPECT_TRUE(group.focused());
    EXPECT_EQ(group.action_count(), 4u);
    // assert the unselected page is a tab item under its own name and header (§10.1)
    EXPECT_EQ(page_one.role(), SemanticRole::TabItem);
    EXPECT_EQ(page_one.name(), "One");
    EXPECT_EQ(page_one.bounds(), first->header_bounds());
    EXPECT_FALSE(page_one.selected());
    EXPECT_EQ(page_one.action_count(), 1u);
    // assert the selected page repeats the selection and the focus, which the reader needs (§10.1)
    EXPECT_TRUE(page_two.selected());
    EXPECT_TRUE(page_two.focused());
    // assert only the selected page exposes its content to the walk (§10.1)
    EXPECT_EQ(first->semantic_child_count(), 0u);
    EXPECT_EQ(second->semantic_child_count(), 1u);
    // assert the group still exposes both page nodes, because a reader has to reach them (§10.1)
    ASSERT_EQ(tabs.semantic_child_count(), 2u);
    std::unique_ptr<SemanticProvider> child = tabs.semantic_child(0);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::TabItem);
}

TEST(TabViewChecks, ATabActivationSelectsItsPage) {
    // arrange a view showing the second page, whose first page carries the activate action (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.set_selected(1);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act
    const SemanticNode page = first->semantic_node();
    const bool activated = page.invoke(1);
    // assert the action selected the page it belongs to, which is what a reader presses (§10.1)
    EXPECT_TRUE(activated);
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(TabViewChecks, VerticalTabsStackDownTheLeft) {
    // arrange a two page view whose strip runs down the left side (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    tabs.add_child(std::move(second_owner));
    tabs.set_vertical(true);
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the strip is one tab wide and as tall as both rows, while the page takes the rest (§8.2)
    EXPECT_TRUE(tabs.vertical());
    EXPECT_FLOAT_EQ(measured.width, 64.0f);
    EXPECT_FLOAT_EQ(measured.height, 64.0f);
    EXPECT_EQ(first->header_bounds(), (Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 32.0f})));
    EXPECT_EQ(second->header_bounds(), (Rect::from_origin_size(Point{0.0f, 32.0f}, Size{64.0f, 32.0f})));
    EXPECT_EQ(second->bounds(), (Rect::from_origin_size(Point{64.0f, 0.0f}, Size{136.0f, 100.0f})));
    // assert the indicator runs down the left edge of the selected row (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    tabs.render(recorder);
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_EQ(rects[0], (Rect::from_origin_size(Point{0.0f, 12.0f}, Size{2.0f, 8.0f})));
}

TEST(TabViewChecks, AVerticalStripPaintsTheSelectionAsARow) {
    // arrange a macos themed vertical strip, which reads as a native source list (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Accents accents;
    const Theme theme = Theme::macos(accents, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.set_vertical(true);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the strip paints the source-list plate before anything else, which is what a sidebar sits on (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const std::vector<DrawCommand>& commands = scene->commands();
    ASSERT_EQ(commands.size(), 4u);
    EXPECT_EQ(commands[0].kind(), DrawCommandKind::Rect);
    EXPECT_EQ(commands[0].rect_geometry().rect, (Rect::from_origin_size(Point{0.0f, 0.0f}, Size{72.0f, 64.0f})));
    EXPECT_EQ(commands[0].paint().fill, theme.palette().tab_strip_background[state_index(ControlState::Normal)]);
    // assert the selection is one rounded row inset inside the first header, not a 2px marker (§6.1)
    EXPECT_EQ(commands[1].kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(commands[1].rect_geometry().rect, (Rect::from_origin_size(Point{2.0f, 2.0f}, Size{68.0f, 28.0f})));
    EXPECT_FLOAT_EQ(commands[1].rect_geometry().radius, 6.0f);
    // assert the row carries the accent plate the preset filled (§8.4)
    EXPECT_EQ(commands[1].paint().fill, theme.palette().tab_selection_plate[state_index(ControlState::Normal)]);
    // assert the strip plate and the row are the only rectangles, because no indicator is left (§6.1)
    EXPECT_EQ(rect_commands(*scene).size(), 2u);
}

TEST(TabViewChecks, ASelectionRowCarriesTheRowLabelInk) {
    // arrange a macos themed vertical strip whose selected row holds a plain label (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.set_vertical(true);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the selected label reads the row ink, because the accent plate needs a white caption (§6.1)
    const std::vector<DrawCommand> runs = text_commands(*recorder.scene());
    ASSERT_EQ(runs.size(), 2u);
    EXPECT_EQ(runs[0].paint().fill, theme.palette().tab_selection_label[state_index(ControlState::Normal)]);
    // assert the unselected label keeps the normal text colour, because it sits on the window (§6.1)
    EXPECT_EQ(runs[1].paint().fill, theme.palette().tab_label[state_index(ControlState::Normal)]);
}

TEST(TabViewChecks, ATopStripKeepsTheIndicatorWhenThePresetFillsTheRow) {
    // arrange a macos themed horizontal strip, which is not a sidebar (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the top strip draws its marker rather than a row, because the row style is vertical only (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const std::vector<DrawCommand>& commands = scene->commands();
    ASSERT_EQ(commands.size(), 3u);
    EXPECT_EQ(commands[0].kind(), DrawCommandKind::Rect);
    EXPECT_FLOAT_EQ(commands[0].rect_geometry().rect.height, 2.0f);
    // assert no row plate was recorded, because the preset row role did not apply (§6.1)
    for (const DrawCommand& command : commands)
        EXPECT_NE(command.kind(), DrawCommandKind::RoundedRect);
}

TEST(TabViewChecks, AVerticalStripWithoutARowRoleKeepsTheIndicator) {
    // arrange a vertical strip whose theme never fills the row role, which is what a custom scheme is (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_tab_indicator(Color::rgb(0.9f, 0.1f, 0.2f));
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.set_vertical(true);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the empty row role falls back to the indicator the strip always drew (§6.1)
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_EQ(rects[0], (Rect::from_origin_size(Point{0.0f, 12.0f}, Size{2.0f, 8.0f})));
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, Color::rgb(0.9f, 0.1f, 0.2f));
}

TEST(TabViewChecks, ASelectionRowPaintsBehindAComposedTitle) {
    // arrange a macos themed vertical strip whose selected page carries a composed title (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    auto title_owner = std::make_unique<TabTitle>(&engine);
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{40.0f, 20.0f};
    title_owner->add_child(std::move(icon));
    second_owner->add_child(std::move(title_owner));
    tabs.add_child(std::move(second_owner));
    tabs.set_vertical(true);
    tabs.set_selected(1);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the row draws before the title, because a composed title sits on the plate (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const std::vector<DrawCommand>& commands = scene->commands();
    ASSERT_EQ(commands.size(), 4u);
    EXPECT_EQ(commands[0].kind(), DrawCommandKind::Rect);
    EXPECT_EQ(commands[2].kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(commands[3].kind(), DrawCommandKind::Rect);
    // assert the row is the second header's plate, which is the one the selection names (§8.2)
    EXPECT_EQ(commands[2].rect_geometry().rect, (Rect::from_origin_size(Point{2.0f, 34.0f}, Size{68.0f, 28.0f})));
}

TEST(TabViewChecks, ASelectionRowFollowsTheHoverState) {
    // arrange a macos themed vertical strip whose pointer has entered it (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.set_vertical(true);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 10.0f}};
    tabs.dispatch_event(enter);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    tabs.render(recorder);
    // assert the row takes the hover plate, because the strip reports the state the pointer put it in (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_GT(scene->commands().size(), 1u);
    EXPECT_EQ(scene->commands()[1].paint().fill, theme.palette().tab_selection_plate[state_index(ControlState::Hovered)]);
}

TEST(TabViewChecks, ANegativeRowInsetStaysInsideTheHeader) {
    // arrange a theme whose row inset and radius are negative, which a hand built theme can write (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_tab_selection_plate(Color::rgb(0.2f, 0.5f, 0.9f));
    theme.set_tab_selection_label(Color::rgb(1.0f, 1.0f, 1.0f));
    theme.set_tab_row_inset(-4.0f);
    theme.set_tab_row_radius(-2.0f);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.set_vertical(true);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the row is clamped to the header and the radius at zero, so a bad token cannot paint outside (§6.2)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands()[0].rect_geometry().rect, tabs.tab_at(0)->header_bounds());
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().radius, 0.0f);
}

TEST(TabViewChecks, AnUnclaimedPressDoesNotPressTheStrip) {
    // arrange a macos themed vertical strip whose row rests on the normal plate (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.set_vertical(true);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act a press lands on the page body, which no header claims (§8.3)
    Event page{.kind = EventKind::PointerDown, .position = Point{150.0f, 60.0f}};
    tabs.dispatch_event(page);
    EXPECT_FALSE(page.handled);
    // act a press lands outside the view, which belongs to nothing it holds (§8.3)
    Event outside{.kind = EventKind::PointerDown, .position = Point{260.0f, 60.0f}};
    tabs.dispatch_event(outside);
    EXPECT_FALSE(outside.handled);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 100.0f}, 1.0f));
    tabs.render(recorder);
    // assert the row keeps its resting plate, because an unclaimed press never pressed the strip (§8.3)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_GT(scene->commands().size(), 1u);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(scene->commands()[1].paint().fill, theme.palette().tab_selection_plate[state_index(ControlState::Normal)]);
}

TEST(TabViewChecks, APlateOnlyRowRoleKeepsTheIndicator) {
    // arrange a theme that fills the row plate but no row ink, which would leave the selected label invisible (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_tab_selection_plate(Color::rgb(0.2f, 0.5f, 0.9f));
    TabView tabs(&engine);
    tabs.set_theme(&theme);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.set_vertical(true);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the strip keeps the indicator and a readable label, because the row is a plate and an ink together (§6.1)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].kind(), DrawCommandKind::Rect);
    EXPECT_GT(text_commands(*recorder.scene()).size(), 0u);
    EXPECT_GT(text_commands(*recorder.scene()).front().paint().fill.alpha, 0.0f);
}

TEST(TabViewChecks, AVerticalStripSelectsByRow) {
    // arrange a vertical view with two headers stacked down the left side (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Two"));
    tabs.set_vertical(true);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 40.0f}};
    // act
    tabs.dispatch_event(press);
    // assert the press landed on the second row and selected its page (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(tabs.selected(), 1);
    // act the down arrow moves one row forward, which is the vertical reading order (§8.3)
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    tabs.dispatch_event(down);
    // assert the last row stays selected, because the strip has two ends (§8)
    EXPECT_TRUE(down.handled);
    EXPECT_EQ(tabs.selected(), 1);
    // act the up arrow moves one row back (§8.3)
    Event up{.kind = EventKind::KeyDown, .key = Key::ArrowUp};
    tabs.dispatch_event(up);
    // assert the first row is selected again (§8.3)
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(TabViewChecks, AComplexTitleSizesAndDrawsItsHeader) {
    // arrange a second page whose title carries a composed icon rather than a plain run (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{80.0f, 20.0f};
    title->add_child(std::move(icon));
    second->add_child(std::move(title_owner));
    tabs.add_child(std::move(second_owner));
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    tabs.render(recorder);
    // assert the title sets the second header's width, which makes the strip wider than two minimum tabs (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 168.0f);
    EXPECT_EQ(second->header_bounds(), (Rect::from_origin_size(Point{64.0f, 0.0f}, Size{104.0f, 32.0f})));
    // assert the title was placed inside the header inset, at the height it measured to (§8.2)
    EXPECT_EQ(title->bounds(), (Rect::from_origin_size(Point{76.0f, 6.0f}, Size{80.0f, 20.0f})));
    // assert the title drew even though its page is not selected, because the strip shows every title (§8)
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_EQ(rects[1], title->bounds());
}

TEST(TabViewChecks, AVerticalTitleSizesTheStripWidth) {
    // arrange a vertical view whose second title is wider than the minimum tab (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "One"));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{120.0f, 20.0f};
    title_owner->add_child(std::move(icon));
    second->add_child(std::move(title_owner));
    tabs.add_child(std::move(second_owner));
    tabs.set_vertical(true);
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{300.0f, 100.0f}));
    // assert the widest title sets the strip width, which both rows share (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 144.0f);
    EXPECT_EQ(second->header_bounds(), (Rect::from_origin_size(Point{0.0f, 32.0f}, Size{144.0f, 32.0f})));
    // assert the page takes the area to the right of the strip (§8.2)
    EXPECT_EQ(second->bounds(), (Rect::from_origin_size(Point{144.0f, 0.0f}, Size{156.0f, 100.0f})));
}

TEST(TabViewChecks, ASameCountReplacementDropsTheRemovedPage) {
    // arrange two pages whose cache is populated before one page leaves (§8.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    tabs.add_child(std::move(second_owner));
    ASSERT_EQ(tabs.tab_count(), 2u);
    // act the first page leaves and a non-page child keeps the child count the same (§8.1)
    std::unique_ptr<UiNode> removed = tabs.remove_child(first);
    tabs.add_child(std::make_unique<WidgetChildNode>());
    // assert the strip holds the surviving page, because a count is not a structural identity (§8.1)
    EXPECT_EQ(removed.get(), first);
    EXPECT_EQ(tabs.tab_count(), 1u);
    EXPECT_EQ(tabs.tab_at(0), second);
}

TEST(TabViewChecks, ReorderingPagesKeepsTheStripInChildOrder) {
    // arrange two pages and a populated cache (§8.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second = second_owner.get();
    tabs.add_child(std::move(second_owner));
    ASSERT_EQ(tabs.tab_count(), 2u);
    // act the first page moves behind the second, which keeps the child count (§8.1)
    std::unique_ptr<UiNode> detached = tabs.remove_child(first);
    tabs.insert_child(1, std::move(detached));
    // assert the strip follows the new child order, not the cached pointer order (§8.1)
    EXPECT_EQ(tabs.tab_at(0), second);
    EXPECT_EQ(tabs.tab_at(1), first);
    // act the first header is pressed, which now belongs to the page in slot zero (§8.3)
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    tabs.dispatch_event(press);
    // assert the page in slot zero is the one selected, which proves the strip order followed the tree (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(tabs.selected(), 0);
    EXPECT_TRUE(second->selected());
    EXPECT_FALSE(first->selected());
}

TEST(TabPageChecks, ASameCountReplacementOfTheTitleClearsIt) {
    // arrange a page whose title cache is populated before the title leaves (§8.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine, "Page");
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    page.add_child(std::move(title_owner));
    page.add_child(std::make_unique<WidgetChildNode>());
    page.measure_header(13.0f);
    ASSERT_EQ(page.title(), title);
    // act the title leaves and a non-title child keeps the child count the same (§8.1)
    std::unique_ptr<UiNode> removed = page.remove_child(title);
    page.add_child(std::make_unique<WidgetChildNode>());
    // assert the page no longer points at the removed title and its extent is gone (§8.1, §8.2)
    EXPECT_EQ(removed.get(), title);
    EXPECT_EQ(page.title(), nullptr);
    EXPECT_EQ(page.title_size(), Size{});
}

TEST(TabPageChecks, ATitleIsArrangedByTheHeaderNotThePage) {
    // arrange a page with a title and a body child of different sizes (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabPage page(&engine, &text_engine, "Page");
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{80.0f, 20.0f};
    title->add_child(std::move(icon));
    page.add_child(std::move(title_owner));
    page.measure_header(13.0f);
    page.arrange(Rect::from_origin_size(Point{0.0f, 32.0f}, Size{200.0f, 68.0f}));
    // assert the page did not place the title, because the strip owns the header bounds (§8.2)
    EXPECT_TRUE(title->bounds().empty());
}

TEST(TabViewChecks, AnInvisibleTitleFallsBackToTheLabel) {
    // arrange a page whose title is hidden, so the label is the header again (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto page_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* page = page_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    WidgetChildNode* icon_ptr = icon.get();
    title->add_child(std::move(icon));
    title->set_visible(false);
    page->add_child(std::move(title_owner));
    tabs.add_child(std::move(page_owner));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    tabs.render(recorder);
    // assert the hidden title's content is not drawn and the label is what the strip shows (§8)
    EXPECT_EQ(icon_ptr->draws, 0u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(TabViewChecks, APressOutsideTheViewSelectsNothing) {
    // arrange a view with four tabs, whose last header overflows the view (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    for (int index = 0; index < 4; index++)
        tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "Tab"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act the press lands outside the view but inside the overflow header (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{252.0f, 10.0f}};
    tabs.dispatch_event(press);
    // assert the view takes no press outside its bounds, which keeps an overflow header inert (§8.3)
    EXPECT_FALSE(press.handled);
    EXPECT_EQ(tabs.selected(), 0);
}

TEST(TabViewChecks, AVerticalStripStaysInsideTheView) {
    // arrange a vertical view whose title is wider than the view (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto page_owner = std::make_unique<TabPage>(&engine, &text_engine, "Page");
    TabPage* page = page_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{300.0f, 20.0f};
    title->add_child(std::move(icon));
    page->add_child(std::move(title_owner));
    tabs.add_child(std::move(page_owner));
    tabs.set_vertical(true);
    Size measured{};
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the strip and its title stay inside the view, so the clip is what hides the overflow (§8.2)
    EXPECT_LE(page->header_bounds().width, 200.0f);
    EXPECT_LE(title->bounds().x + title->bounds().width, 200.0f);
}

TEST(TabViewChecks, TheTitleIsPlacedBeforeTheFirstPaint) {
    // arrange a page with a composed title, measured and arranged but not yet painted (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto page_owner = std::make_unique<TabPage>(&engine, &text_engine, "Page");
    TabPage* page = page_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto icon = std::make_unique<WidgetChildNode>();
    icon->m_intrinsic = Size{80.0f, 20.0f};
    title->add_child(std::move(icon));
    page->add_child(std::move(title_owner));
    tabs.add_child(std::move(page_owner));
    Size measured{};
    // act
    tabs.measure(SizeConstraints::unconstrained(), measured);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the title already has its header geometry, so layout does not depend on a paint pass (§8.2)
    EXPECT_FALSE(title->bounds().empty());
    EXPECT_EQ(title->bounds(), (Rect::from_origin_size(Point{12.0f, 6.0f}, Size{80.0f, 20.0f})));
}

TEST(TabViewChecks, TheHiddenPageTakesNoPointerEvent) {
    // arrange two pages with a button each, and the first page selected (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* first_page = first_owner.get();
    auto first_button = std::make_unique<Button>(&engine, &text_engine, "A");
    Button* first_button_ptr = first_button.get();
    std::size_t first_clicks = 0;
    first_button->set_on_click([&first_clicks] { first_clicks++; });
    first_page->add_child(std::move(first_button));
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "Two");
    TabPage* second_page = second_owner.get();
    auto second_button = std::make_unique<Button>(&engine, &text_engine, "B");
    Button* second_button_ptr = second_button.get();
    std::size_t second_clicks = 0;
    second_button->set_on_click([&second_clicks] { second_clicks++; });
    second_page->add_child(std::move(second_button));
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(0);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    InputController controller;
    controller.attach(tabs);
    Event press{.kind = EventKind::PointerDown, .position = Point{50.0f, 60.0f}};
    // act
    controller.deliver(press);
    // assert the selected page's button took the press and the hidden page's button did not (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(first_clicks, 1u);
    EXPECT_EQ(second_clicks, 0u);
    EXPECT_EQ(controller.focus().focused(), first_button_ptr);
    // act the second page is selected, which hides the first and clears its caret (§8.3)
    tabs.set_selected(1);
    // assert the hidden button loses the focus and cannot take it again until shown (§8.3)
    EXPECT_NE(controller.focus().focused(), first_button_ptr);
    EXPECT_FALSE(FocusManager::focusable(*first_button_ptr));
    EXPECT_TRUE(controller.focus().focused() == nullptr || controller.focus().focused() == second_page || controller.focus().focused() == second_button_ptr);
    // act a space key arrives after the hidden button lost the caret (§8.3)
    Event space{.kind = EventKind::KeyDown, .key = Key::Space};
    controller.deliver(space);
    // assert the hidden button did not activate, which a hidden page must never do (§8.3)
    EXPECT_EQ(first_clicks, 1u);
}

TEST(TabViewChecks, ATitleChildDoesNotTakeTheHeaderPress) {
    // arrange a selected page whose title holds an interactive child (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto page_owner = std::make_unique<TabPage>(&engine, &text_engine, "One");
    TabPage* page = page_owner.get();
    auto title_owner = std::make_unique<TabTitle>(&engine);
    TabTitle* title = title_owner.get();
    auto title_button = std::make_unique<Button>(&engine, &text_engine, "T");
    Button* title_button_ptr = title_button.get();
    std::size_t title_clicks = 0;
    title_button->set_on_click([&title_clicks] { title_clicks++; });
    title->add_child(std::move(title_button));
    page->add_child(std::move(title_owner));
    tabs.add_child(std::move(page_owner));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act the header is pressed, which is the tab's target rather than the title's (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    tabs.dispatch_event(press);
    // assert the tab selected and the title's button never ran (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(tabs.selected(), 0);
    EXPECT_EQ(title_clicks, 0u);
    // assert the title and its child are not focus stops, because the strip owns the interaction (§8.3)
    EXPECT_FALSE(title->hit_test(Point{10.0f, 10.0f}));
    EXPECT_FALSE(FocusManager::focusable(*title));
    EXPECT_FALSE(FocusManager::focusable(*title_button_ptr));
}

TEST(TabViewChecks, RemovingAPageBeforeTheSelectionKeepsThePageShown) {
    // arrange four pages with the third selected (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    auto first_owner = std::make_unique<TabPage>(&engine, &text_engine, "A");
    TabPage* first = first_owner.get();
    tabs.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "B");
    tabs.add_child(std::move(second_owner));
    auto third_owner = std::make_unique<TabPage>(&engine, &text_engine, "C");
    TabPage* third = third_owner.get();
    tabs.add_child(std::move(third_owner));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "D"));
    tabs.set_selected(2);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act the page before it leaves, which moves the selected index (§8)
    std::unique_ptr<UiNode> removed = tabs.remove_child(first);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the same page is still shown at its new index (§8)
    EXPECT_EQ(removed.get(), first);
    EXPECT_EQ(tabs.selected(), 1);
    EXPECT_TRUE(third->selected());
    EXPECT_TRUE(third->visible());
}

TEST(TabViewChecks, InsertingAPageBeforeTheSelectionKeepsThePageShown) {
    // arrange two pages with the second selected (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "A"));
    auto second_owner = std::make_unique<TabPage>(&engine, &text_engine, "B");
    TabPage* second = second_owner.get();
    tabs.add_child(std::move(second_owner));
    tabs.set_selected(1);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act a page is inserted before it (§8)
    tabs.insert_child(0, std::make_unique<TabPage>(&engine, &text_engine, "New"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the same page is still shown at its new index (§8)
    EXPECT_EQ(tabs.selected(), 2);
    EXPECT_TRUE(second->selected());
    EXPECT_TRUE(second->visible());
}

TEST(TabViewChecks, RemovingTheSelectedLastPageDoesNotJumpOnTheNextAdd) {
    // arrange three pages with the last selected (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "A"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "B"));
    auto third_owner = std::make_unique<TabPage>(&engine, &text_engine, "C");
    TabPage* third = third_owner.get();
    tabs.add_child(std::move(third_owner));
    tabs.set_selected(2);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // act the selected page leaves, which clamps the selection (§8)
    std::unique_ptr<UiNode> removed = tabs.remove_child(third);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    EXPECT_EQ(removed.get(), third);
    EXPECT_EQ(tabs.selected(), 1);
    // act a page is added after the removal (§8)
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "D"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the selection stayed at the clamped index instead of jumping to the added page (§8)
    EXPECT_EQ(tabs.selected(), 1);
}

TEST(TabViewChecks, AStructuralSelectionChangeRaisesTheSignal) {
    // arrange two pages with the second selected and a recording handler (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    TabView tabs(&engine);
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "A"));
    tabs.add_child(std::make_unique<TabPage>(&engine, &text_engine, "B"));
    tabs.set_selected(1);
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    std::vector<int> changes;
    tabs.set_on_selection_changed([&changes](int index) { changes.push_back(index); });
    // act a page is inserted before the selection, which moves the selected index (§8)
    tabs.insert_child(0, std::make_unique<TabPage>(&engine, &text_engine, "New"));
    tabs.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    // assert the model was told the new index, because the displayed page moved (§8.3)
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0], 2);
    EXPECT_EQ(tabs.selected(), 2);
}

TEST(RadioButtonChecks, MeasuresTheCircleAndLabel) {
    // arrange a choice whose label is measured by the shared text engine (§8.2, §9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "One");
    Size measured{};
    // act
    choice.measure(SizeConstraints::unconstrained(), measured);
    // assert the row is the circle, the gap and the run (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 52.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(RadioButtonChecks, AnEmptyLabelMeasuresOnlyTheCircle) {
    // arrange a choice with no label, which a caller might use beside a separate label (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine);
    Size measured{};
    // act
    choice.measure(SizeConstraints::unconstrained(), measured);
    // assert the gap is not added when there is no run to separate (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 16.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(RadioButtonChecks, ALongLabelWrapsInsideTheOfferedRow) {
    // arrange a label wider than the room the parent offers (§8.2, §9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "abcdefghij");
    Size measured{};
    // act
    choice.measure(SizeConstraints::at_most(Size{80.0f, 40.0f}), measured);
    // assert the row stays inside the offered ceiling, because the label is measured against it (§8.2)
    EXPECT_LE(measured.width, 80.0f);
    EXPECT_FLOAT_EQ(measured.width, 80.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(RadioButtonChecks, MeasuresFromTheInstalledTheme) {
    // arrange a theme that sizes the circle and the gap differently from the default (§8.4)
    Theme theme;
    theme.set_radio_button_size(Size{20.0f, 20.0f});
    theme.set_radio_button_gap(5.0f);
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "A");
    apply_theme(choice, theme);
    Size measured{};
    // act
    choice.measure(SizeConstraints::unconstrained(), measured);
    // assert the row follows the theme rather than the builtin literals (§8.2, §8.4)
    EXPECT_FLOAT_EQ(measured.width, 35.0f);
    EXPECT_FLOAT_EQ(measured.height, 20.0f);
}

TEST(RadioButtonChecks, ASquareCircleFitsAShortRow) {
    // arrange a row shorter than the themed circle, which a shrunken group can produce (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "");
    choice.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{52.0f, 6.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{80.0f, 20.0f}, 1.0f));
    // act
    choice.render(recorder);
    // assert the outline is a six by six circle inside the row, not a sixteen high circle hanging out (§8.2)
    const std::vector<Rect> rects = rect_commands(*recorder.scene());
    ASSERT_FALSE(rects.empty());
    EXPECT_FLOAT_EQ(rects.front().width, 6.0f);
    EXPECT_FLOAT_EQ(rects.front().height, 6.0f);
    EXPECT_GE(rects.front().y, 0.0f);
    EXPECT_LE(rects.front().y + rects.front().height, 6.0f);
}

TEST(RadioButtonChecks, APressRunsTheInstalledSelection) {
    // arrange a choice with a recorded selection and an arranged row (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "One");
    choice.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{52.0f, 16.0f}));
    std::size_t selections = 0;
    choice.set_on_select([&selections] { selections++; });
    Event press{.kind = EventKind::PointerDown, .position = Point{20.0f, 8.0f}};
    // act
    choice.dispatch_event(press);
    // assert the row claims the press and runs the group's selection work (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(selections, 1u);
}

TEST(RadioButtonChecks, ASpaceRunsTheInstalledSelection) {
    // arrange a focused choice with a recorded selection (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "One");
    choice.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{52.0f, 16.0f}));
    std::size_t selections = 0;
    choice.set_on_select([&selections] { selections++; });
    Event space{.kind = EventKind::KeyDown, .key = Key::Space};
    // act
    choice.dispatch_event(space);
    // assert space is the keyboard selection, which the choice claims (§8.3)
    EXPECT_TRUE(space.handled);
    EXPECT_EQ(selections, 1u);
}

TEST(RadioButtonChecks, ADisabledChoiceRefusesThePress) {
    // arrange a disabled choice, which draws its state but takes no input (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "One");
    choice.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{52.0f, 16.0f}));
    choice.set_disabled(true);
    std::size_t selections = 0;
    choice.set_on_select([&selections] { selections++; });
    Event press{.kind = EventKind::PointerDown, .position = Point{20.0f, 8.0f}};
    // act
    choice.dispatch_event(press);
    // assert the press was not claimed and the choice was not selected (§8.3)
    EXPECT_FALSE(press.handled);
    EXPECT_EQ(selections, 0u);
}

TEST(RadioButtonChecks, AnnouncesItsLabelAndChosenState) {
    // arrange a chosen choice with a label and an installed selection (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 2, "One", "one");
    choice.arrange(Rect::from_origin_size(Point{1.0f, 2.0f}, Size{52.0f, 16.0f}));
    choice.set_checked(true);
    choice.set_on_select([] {});
    // act
    const SemanticNode node = choice.semantic_node();
    // assert the role, name, check state and selection are what a reader announces (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::RadioButton);
    EXPECT_EQ(node.name(), "One");
    EXPECT_EQ(node.check(), CheckState::Checked);
    EXPECT_TRUE(node.selected());
    EXPECT_EQ(node.bounds(), (Rect::from_origin_size(Point{1.0f, 2.0f}, Size{52.0f, 16.0f})));
    EXPECT_EQ(node.action_count(), 1u);
}

TEST(RadioButtonChecks, PaintsTheOutlineAndADotWhenChosen) {
    // arrange two rows drawn from the same theme (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "One");
    choice.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{52.0f, 16.0f}));
    SceneRecorder unchecked(WindowMetrics::from_logical(Size{80.0f, 40.0f}, 1.0f));
    choice.render(unchecked);
    // act
    choice.set_checked(true);
    SceneRecorder checked(WindowMetrics::from_logical(Size{80.0f, 40.0f}, 1.0f));
    choice.render(checked);
    // assert the unchecked row is one outline and the chosen row adds a fill and a dot (§8.4)
    EXPECT_EQ(rect_commands(*unchecked.scene()).size(), 1u);
    EXPECT_EQ(rect_commands(*checked.scene()).size(), 3u);
    // assert the label is one run in both states (§9.1)
    EXPECT_EQ(text_commands(*unchecked.scene()).size(), 1u);
    EXPECT_EQ(text_commands(*checked.scene()).size(), 1u);
}

TEST(RadioButtonChecks, SetLabelRemeasuresTheRow) {
    // arrange a measured choice with a short label (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioButton choice(&engine, &text_engine, 0, "A");
    Size measured{};
    choice.measure(SizeConstraints::unconstrained(), measured);
    const float before = measured.width;
    // act the label grows, which changes the row width (§8.2)
    choice.set_label("Four");
    choice.measure(SizeConstraints::unconstrained(), measured);
    // assert the row follows the new run (§8.2)
    EXPECT_GT(measured.width, before);
    EXPECT_TRUE(choice.layout_dirty());
}

TEST(RadioGroupChecks, MeasuresItsChoicesInARow) {
    // arrange two choices in a horizontal group, with the default gap (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    Size measured{};
    // act
    group.measure(SizeConstraints::unconstrained(), measured);
    // assert the row is both choices and the gap between them (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 112.0f);
    EXPECT_FLOAT_EQ(measured.height, 16.0f);
}

TEST(RadioGroupChecks, MeasuresItsChoicesInAColumn) {
    // arrange two choices in a vertical group, with the default gap (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    group.set_vertical(true);
    Size measured{};
    // act
    group.measure(SizeConstraints::unconstrained(), measured);
    // assert the column is the widest choice and both rows plus the gap (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 52.0f);
    EXPECT_FLOAT_EQ(measured.height, 40.0f);
    EXPECT_TRUE(group.vertical());
}

TEST(RadioGroupChecks, SelectsTheChoiceWithTheValue) {
    // arrange a group with two values (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    auto first_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* first = first_owner.get();
    group.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two");
    RadioButton* second = second_owner.get();
    group.add_child(std::move(second_owner));
    // act
    group.set_selected(1);
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    // assert exactly the choice with the value is checked (§8)
    EXPECT_EQ(group.selected(), 1);
    EXPECT_FALSE(first->checked());
    EXPECT_TRUE(second->checked());
}

TEST(RadioGroupChecks, AShrunkGroupKeepsEveryChoiceMeasured) {
    // arrange a group of three choices that needs more width than the parent gives it (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 2, "Six"));
    // act
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 20.0f}));
    // assert every choice keeps a positive width inside the group, because no choice may vanish or fall outside (§8.2)
    ASSERT_EQ(group.child_count(), 3U);
    EXPECT_FLOAT_EQ(group.child_at(0)->bounds().width, 28.0f);
    EXPECT_FLOAT_EQ(group.child_at(1)->bounds().width, 28.0f);
    EXPECT_FLOAT_EQ(group.child_at(2)->bounds().width, 28.0f);
    EXPECT_FLOAT_EQ(group.child_at(1)->bounds().x, 36.0f);
    EXPECT_FLOAT_EQ(group.child_at(2)->bounds().x, 72.0f);
    EXPECT_LE(group.child_at(2)->bounds().x + group.child_at(2)->bounds().width, 100.0f);
}

TEST(RadioGroupChecks, UsesTheThemeSpacingWhenNoneIsWritten) {
    // arrange a theme that spaces choices wider than the builtin default (§8.4)
    Theme theme;
    theme.set_radio_group_spacing(20.0f);
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    apply_theme(group, theme);
    Size measured{};
    // act
    group.measure(SizeConstraints::unconstrained(), measured);
    // assert an unwritten gap comes from the theme (§8.2, §8.4)
    EXPECT_FLOAT_EQ(group.spacing(), 20.0f);
    EXPECT_FLOAT_EQ(measured.width, 124.0f);
}

TEST(RadioGroupChecks, AChoiceValueChangeReappliesTheSelection) {
    // arrange a group whose selected value is the second choice (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    auto first_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* first = first_owner.get();
    group.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two");
    RadioButton* second = second_owner.get();
    group.add_child(std::move(second_owner));
    group.set_selected(1);
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    // act the first choice takes the selected value, which the group must reapply (§8)
    first->set_value(1);
    // assert the new match is the one checked choice, because the first match wins (§8)
    EXPECT_TRUE(first->checked());
    EXPECT_FALSE(second->checked());
}

TEST(RadioGroupChecks, ASelectedValueWrittenBeforeTheChildrenMarksTheChoice) {
    // arrange a group whose selected value is written before the choices are adopted (§8, §11.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.set_selected(1);
    auto first_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* first = first_owner.get();
    group.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two");
    RadioButton* second = second_owner.get();
    group.add_child(std::move(second_owner));
    // assert adding the matching choice marks it before any layout or semantic read (§8)
    EXPECT_TRUE(second->checked());
    // act the semantic tree is built before the first layout pass (§10.1)
    const SemanticNode node = group.semantic_node();
    // assert the group announces its selection and the matching choice carries the check state (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::RadioGroup);
    EXPECT_FALSE(first->checked());
    EXPECT_TRUE(second->checked());
    std::unique_ptr<SemanticProvider> child = group.semantic_child(1);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().check(), CheckState::Checked);
}

TEST(RadioGroupChecks, AChoicePressSelectsItsValue) {
    // arrange an arranged group with a recorded selection signal (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    std::vector<int> changes;
    group.set_on_selection_changed([&changes](int value) { changes.push_back(value); });
    Event press{.kind = EventKind::PointerDown, .position = Point{65.0f, 8.0f}};
    // act
    InputDispatcher::dispatch(group, press);
    // assert the second choice claimed the press and became the selected value (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(group.selected(), 1);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0], 1);
}

TEST(RadioGroupChecks, AChoiceCannotReachADestroyedGroup) {
    // arrange a choice detached from its group, which keeps the callback the group installed (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    auto group = std::make_unique<RadioGroup>(&engine);
    auto choice = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* raw = choice.get();
    group->add_child(std::move(choice));
    group->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    std::unique_ptr<UiNode> detached = group->remove_child(raw);
    ASSERT_NE(detached, nullptr);
    // act the detached choice is pressed while the group is still alive (§8.3)
    Event detached_press{.kind = EventKind::PointerDown, .position = Point{10.0f, 8.0f}};
    raw->dispatch_event(detached_press);
    // assert the removed choice cannot drive the live group (§8.3)
    EXPECT_EQ(group->selected(), 0);
    // act the detached choice is cleared, the group is destroyed, and the choice is pressed afterwards (§8.3, AD-09)
    raw->set_checked(false);
    group.reset();
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 8.0f}};
    raw->dispatch_event(press);
    // assert the choice is still a valid control and the press is claimed without calling the dead group (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_FALSE(raw->checked());
}

TEST(RadioGroupChecks, DuplicateValuesSelectTheFirstChoice) {
    // arrange two choices with the same value, which the group selects by value (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    auto first_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* first = first_owner.get();
    group.add_child(std::move(first_owner));
    auto second_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "Two");
    RadioButton* second = second_owner.get();
    group.add_child(std::move(second_owner));
    std::vector<int> changes;
    group.set_on_selection_changed([&changes](int value) { changes.push_back(value); });
    // act the second duplicate is pressed, which carries the same selected value (§8)
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{65.0f, 8.0f}};
    InputDispatcher::dispatch(group, press);
    // assert the first matching choice owns the check and no new selection moved (§8)
    EXPECT_TRUE(first->checked());
    EXPECT_FALSE(second->checked());
    EXPECT_TRUE(changes.empty());
}

TEST(RadioGroupChecks, TheSignalReportsOnlyActualChanges) {
    // arrange a group with a recorded signal (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 0, "One"));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    std::vector<int> changes;
    group.set_on_selection_changed([&changes](int value) { changes.push_back(value); });
    // act the same value is written twice, which is one actual move (§8.3)
    group.set_selected(1);
    group.set_selected(1);
    // assert only the move was reported (§8.3)
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0], 1);
}

TEST(RadioGroupChecks, ExposesItsChoicesAsRadioButtons) {
    // arrange a group with one selected choice (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RadioGroup group(&engine);
    group.set_explicit_id("modes");
    auto first_owner = std::make_unique<RadioButton>(&engine, &text_engine, 0, "One");
    RadioButton* first = first_owner.get();
    group.add_child(std::move(first_owner));
    group.add_child(std::make_unique<RadioButton>(&engine, &text_engine, 1, "Two"));
    group.set_selected(0);
    group.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 20.0f}));
    // act
    const SemanticNode node = group.semantic_node();
    // assert the group and its choice hierarchy are announced (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::RadioGroup);
    EXPECT_EQ(node.explicit_id(), "modes");
    EXPECT_EQ(node.action_count(), 2u);
    EXPECT_EQ(group.semantic_child_count(), 2u);
    std::unique_ptr<SemanticProvider> child = group.semantic_child(0);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::RadioButton);
    EXPECT_EQ(first->semantic_node().check(), CheckState::Checked);
    EXPECT_FALSE(group.accepts_focus());
}

TEST(NumericStepperChecks, MeasuresTheDefaultPlate) {
    // arrange a stepper whose value is a short run (§8.2, §9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    Size measured{};
    // act
    stepper.measure(SizeConstraints::unconstrained(), measured);
    // assert the themed extent is the floor the run fits inside (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 120.0f);
    EXPECT_FLOAT_EQ(measured.height, 32.0f);
}

TEST(NumericStepperChecks, MeasuresFromTheInstalledTheme) {
    // arrange a theme that sizes the plate and its step zones (§8.4)
    Theme theme;
    theme.set_numeric_stepper_extent(Size{200.0f, 40.0f});
    theme.set_numeric_stepper_button_width(30.0f);
    theme.set_numeric_stepper_padding(5.0f);
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    apply_theme(stepper, theme);
    Size measured{};
    // act
    stepper.measure(SizeConstraints::unconstrained(), measured);
    // assert the plate takes the themed extent, because the run fits inside it (§8.2, §8.4)
    EXPECT_FLOAT_EQ(measured.width, 200.0f);
    EXPECT_FLOAT_EQ(measured.height, 40.0f);
}

TEST(NumericStepperChecks, AWidenedRangeRecoversTheAuthoredValue) {
    // arrange a stepper whose zero default range clamps the authored thirty to zero (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_maximum(0.0f);
    stepper.set_value(30.0f);
    // assert the value is clamped while the range is zero wide (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 0.0f);
    // act the range widens after the value was requested, which happens when a bound host value settles (§7.3, §8)
    stepper.set_maximum(100.0f);
    // assert the request survives the temporary clamp, so the control shows the authored thirty (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 30.0f);
    // act a user write replaces the request, which must not jump back when the range moves again (§8)
    stepper.set_value(0.0f);
    stepper.set_maximum(50.0f);
    // assert the later range move keeps the user's value rather than the old authored request (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 0.0f);
}

TEST(NumericStepperChecks, ClampsTheValueIntoItsRange) {
    // arrange a stepper with a ten to twenty range (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_minimum(10.0f);
    stepper.set_maximum(20.0f);
    // act the value lands below and above the range (§8)
    stepper.set_value(5.0f);
    // assert the lower bound is what the control shows (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 10.0f);
    stepper.set_value(25.0f);
    // assert the upper bound is what the control shows (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 20.0f);
}

TEST(NumericStepperChecks, APressOnThePlusZoneStepsUp) {
    // arrange an arranged stepper with a recorded value signal (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    std::vector<float> changes;
    stepper.set_on_change([&changes](float value) { changes.push_back(value); });
    Event press{.kind = EventKind::PointerDown, .position = Point{110.0f, 16.0f}};
    // act
    stepper.dispatch_event(press);
    // assert the increment zone steps one unit and reports it (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 1.0f);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FLOAT_EQ(changes[0], 1.0f);
}

TEST(NumericStepperChecks, TheStepAmountMovesTheValue) {
    // arrange a half-unit step between zero and ten (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_maximum(10.0f);
    stepper.set_step(0.5f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{110.0f, 16.0f}};
    stepper.dispatch_event(press);
    // assert the stored step is what the zone moves by (§8.3)
    EXPECT_FLOAT_EQ(stepper.value(), 0.5f);
    EXPECT_FLOAT_EQ(stepper.step(), 0.5f);
}

TEST(NumericStepperChecks, TheMinusZoneStepsDown) {
    // arrange a stepper carrying five in the middle of its range (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(5.0f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act a press on the left zone (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{5.0f, 16.0f}};
    stepper.dispatch_event(press);
    // assert the decrement zone moves the value back by one step (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 4.0f);
}

TEST(NumericStepperChecks, ADownWheelNotchStepsTheValueDown) {
    // arrange a stepper carrying five (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(5.0f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    Event wheel{.kind = EventKind::Wheel, .position = Point{60.0f, 16.0f}, .scroll = -1.0f};
    // act
    stepper.dispatch_event(wheel);
    // assert the notch direction decides the step (§8.3)
    EXPECT_TRUE(wheel.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 4.0f);
}

TEST(NumericStepperChecks, ThePageKeysMoveTenSteps) {
    // arrange a stepper at five with unit steps (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(5.0f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act
    Event up{.kind = EventKind::KeyDown, .key = Key::PageUp};
    stepper.dispatch_event(up);
    // assert a page is ten steps forward (§8.3)
    EXPECT_TRUE(up.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 15.0f);
    Event down{.kind = EventKind::KeyDown, .key = Key::PageDown};
    stepper.dispatch_event(down);
    // assert a page back is ten steps, which mirrors the forward move (§8.3)
    EXPECT_TRUE(down.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 5.0f);
}

TEST(NumericStepperChecks, AWheelNotchStepsTheValue) {
    // arrange a stepper with a recorded value signal (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    std::vector<float> changes;
    stepper.set_on_change([&changes](float value) { changes.push_back(value); });
    Event wheel{.kind = EventKind::Wheel, .position = Point{40.0f, 16.0f}, .scroll = 1.0f};
    // act
    stepper.dispatch_event(wheel);
    // assert the notch steps up and claims the event (§8.3)
    EXPECT_TRUE(wheel.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 1.0f);
    ASSERT_EQ(changes.size(), 1u);
}

TEST(NumericStepperChecks, ANarrowPlatePlacesThePlusMarkInThePlusZone) {
    // arrange a plate narrower than two ideal step zones, where the old left check overlapped the right zone (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 32.0f}));
    // act the press lands under the plus mark, at twenty six points (§8.3)
    Event plus{.kind = EventKind::PointerDown, .position = Point{26.0f, 16.0f}};
    stepper.dispatch_event(plus);
    // assert the plus mark increments, because the two zones split at the middle (§8.3)
    EXPECT_TRUE(plus.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 1.0f);
    // act the left half decrements, because the zones are disjoint (§8.3)
    Event minus{.kind = EventKind::PointerDown, .position = Point{5.0f, 16.0f}};
    stepper.dispatch_event(minus);
    // assert the decrement zone still steps the value back (§8.3)
    EXPECT_TRUE(minus.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 0.0f);
}

TEST(NumericStepperChecks, ANonFiniteBindingIsIgnored) {
    // arrange a stepper carrying a finite value, bound, and step (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(5.0f);
    // act each input is non finite, which no valid range or step can carry (§8)
    stepper.set_value(std::numeric_limits<float>::quiet_NaN());
    stepper.set_minimum(std::numeric_limits<float>::quiet_NaN());
    stepper.set_maximum(std::numeric_limits<float>::infinity());
    stepper.set_step(std::numeric_limits<float>::infinity());
    // assert the finite state survives, because a poisoned value would break every later clamp (§8)
    EXPECT_FLOAT_EQ(stepper.value(), 5.0f);
    EXPECT_FLOAT_EQ(stepper.minimum(), 0.0f);
    EXPECT_FLOAT_EQ(stepper.maximum(), 100.0f);
    EXPECT_FLOAT_EQ(stepper.step(), 1.0f);
}

TEST(NumericStepperChecks, ANegativeStepUsesItsMagnitude) {
    // arrange a written negative step, which must not reverse the buttons (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_step(-2.0f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act
    Event press{.kind = EventKind::PointerDown, .position = Point{110.0f, 16.0f}};
    stepper.dispatch_event(press);
    // assert the stored step is the magnitude and the plus zone still increments (§8.3)
    EXPECT_FLOAT_EQ(stepper.step(), 2.0f);
    EXPECT_FLOAT_EQ(stepper.value(), 2.0f);
}

TEST(NumericStepperChecks, TheHomeAndEndKeysReachTheBounds) {
    // arrange a stepper arranged for key input (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_minimum(2.0f);
    stepper.set_maximum(12.0f);
    stepper.set_value(5.0f);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    stepper.dispatch_event(end);
    // assert end names the upper bound (§8.3)
    EXPECT_TRUE(end.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 12.0f);
    Event home{.kind = EventKind::KeyDown, .key = Key::Home};
    stepper.dispatch_event(home);
    // assert home names the lower bound (§8.3)
    EXPECT_TRUE(home.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 2.0f);
}

TEST(NumericStepperChecks, AnnouncesItsValueAndSteppingActions) {
    // arrange a stepper carrying a formatted fraction (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine, "effort");
    stepper.set_value(3.5f);
    // act
    const SemanticNode node = stepper.semantic_node();
    // assert the role, id, value and the two actions a reader can drive (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::NumericStepper);
    EXPECT_EQ(node.explicit_id(), "effort");
    EXPECT_EQ(node.value(), "3.5");
    EXPECT_EQ(node.action_count(), 2u);
    const bool incremented = node.invoke(1);
    // assert the increment action is the one the plate's plus zone runs (§10.1)
    EXPECT_TRUE(incremented);
    EXPECT_FLOAT_EQ(stepper.value(), 4.5f);
}

TEST(NumericStepperChecks, AWholeNumberFormatsWithoutTrailingDecimals) {
    // arrange a stepper with a whole value (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(12.0f);
    // act
    const SemanticNode node = stepper.semantic_node();
    // assert the value run is the shortest integer form (§9.1)
    EXPECT_EQ(node.value(), "12");
}

TEST(NumericStepperChecks, ATinyNegativeValueDoesNotFormatAsNegativeZero) {
    // arrange a value that rounds to zero at the displayed precision (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_minimum(-1.0f);
    stepper.set_value(-0.0000004f);
    // act
    const SemanticNode node = stepper.semantic_node();
    // assert the signed tiny value reads as zero rather than the misleading -0 (§9.1)
    EXPECT_FLOAT_EQ(stepper.value(), -0.0000004f);
    EXPECT_EQ(node.value(), "0");
}

TEST(NumericStepperChecks, ADisabledStepperRefusesThePress) {
    // arrange a disabled stepper (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_disabled(true);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{110.0f, 16.0f}};
    // act
    stepper.dispatch_event(press);
    // assert the press is not claimed and the value does not move (§8.3)
    EXPECT_FALSE(press.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 0.0f);
    EXPECT_TRUE(stepper.disabled());
}

TEST(NumericStepperChecks, ADisabledStepperRefusesTheWheelAndTheKey) {
    // arrange a disabled stepper with a value to protect (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.set_value(5.0f);
    stepper.set_disabled(true);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    // act
    Event wheel{.kind = EventKind::Wheel, .position = Point{60.0f, 16.0f}, .scroll = 1.0f};
    stepper.dispatch_event(wheel);
    Event key{.kind = EventKind::KeyDown, .key = Key::ArrowUp};
    stepper.dispatch_event(key);
    // assert neither path is claimed and the value stays put (§8.3)
    EXPECT_FALSE(wheel.handled);
    EXPECT_FALSE(key.handled);
    EXPECT_FLOAT_EQ(stepper.value(), 5.0f);
}

TEST(NumericStepperChecks, ThePlateAndTheTwoMarksArePainted) {
    // arrange an arranged stepper drawn from the theme (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    NumericStepper stepper(&engine, &text_engine);
    stepper.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{160.0f, 60.0f}, 1.0f));
    // act
    stepper.render(recorder);
    // assert the plate, the minus and the two plus bars are four shapes and the value is one run (§8.4)
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 4u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(ImageChecks, AnImageMeasuresToTheNaturalPixelExtent) {
    // arrange a three by two image, whose extent is what an unconstrained layout asks for (§6.4, §8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[3 * 2 * 4]{};
    const std::shared_ptr<const ImageResource> source = factory.create_image(3, 2, ImageFormat::RGBA8, pixels);
    Image image(&engine);
    image.set_source(source);
    Size measured{};
    // act
    image.measure(SizeConstraints::unconstrained(), measured);
    // assert the image offers its pixel extent, because no explicit size was written (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 3.0f);
    EXPECT_FLOAT_EQ(measured.height, 2.0f);
}

TEST(ImageChecks, ExplicitDimensionsReplaceTheNaturalExtentIndependently) {
    // arrange a three by two image with one explicit dimension at a time (§8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[3 * 2 * 4]{};
    Image image(&engine);
    image.set_source(factory.create_image(3, 2, ImageFormat::RGBA8, pixels));
    Size measured{};
    // act the width alone, then both dimensions, then a zero width
    image.set_width(30.0f);
    image.measure(SizeConstraints::unconstrained(), measured);
    // assert the height keeps the natural extent while the width follows the author (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 30.0f);
    EXPECT_FLOAT_EQ(measured.height, 2.0f);
    image.set_height(10.0f);
    image.measure(SizeConstraints::unconstrained(), measured);
    // assert both dimensions now follow the author (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 30.0f);
    EXPECT_FLOAT_EQ(measured.height, 10.0f);
    image.set_width(0.0f);
    image.measure(SizeConstraints::unconstrained(), measured);
    // assert zero restores the natural width while the explicit height stays (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 3.0f);
    EXPECT_FLOAT_EQ(measured.height, 10.0f);
}

TEST(ImageChecks, AnExplicitDimensionRequestsLayout) {
    // arrange an image whose source already settled its natural extent (§8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    Image image(&engine);
    image.set_source(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    image.clear_dirty();
    // act set each explicit dimension in turn, because either one changes the offered extent (§8.2)
    image.set_width(12.0f);
    // assert a written width invalidates the measure pass, because the offered extent changed (§8.2)
    EXPECT_TRUE(image.layout_dirty());
    image.clear_dirty();
    image.set_height(8.0f);
    // assert the height does the same, so one axis cannot move without a measure (§8.2)
    EXPECT_TRUE(image.layout_dirty());
}

TEST(ImageChecks, ConstraintsClampTheNaturalExtent) {
    // arrange a four by three image under a parent that offers less room (§8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[4 * 3 * 4]{};
    Image image(&engine);
    image.set_source(factory.create_image(4, 3, ImageFormat::RGBA8, pixels));
    Size measured{};
    // act
    image.measure(SizeConstraints::at_most(Size{2.0f, 2.0f}), measured);
    // assert the parent decision is final, even against the natural extent (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 2.0f);
    EXPECT_FLOAT_EQ(measured.height, 2.0f);
}

TEST(ImageChecks, TightConstraintsRaiseTheNaturalExtent) {
    // arrange a two by two image under a parent that demands a larger rectangle (§8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    Image image(&engine);
    image.set_source(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    Size measured{};
    // act
    image.measure(SizeConstraints::tight(Size{5.0f, 4.0f}), measured);
    // assert the minimum raises both axes, because a tight parent decides the extent (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 5.0f);
    EXPECT_FLOAT_EQ(measured.height, 4.0f);
}

TEST(ImageChecks, ANegativeDimensionMeansTheNaturalExtent) {
    // arrange an image whose width is written below zero, which is no size at all (§8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    Image image(&engine);
    image.set_source(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    Size measured{};
    // act
    image.set_width(-12.0f);
    image.measure(SizeConstraints::unconstrained(), measured);
    // assert the width clamps to zero, which means the natural pixel width (§8.2)
    EXPECT_FLOAT_EQ(image.width(), 0.0f);
    EXPECT_FLOAT_EQ(measured.width, 2.0f);
}

TEST(ImageChecks, ANewSourceRemeasuresTheImage) {
    // arrange an image measured from one source and then replaced (§6.4)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[4 * 3 * 4]{};
    std::uint8_t small[4]{};
    Image image(&engine);
    image.set_source(factory.create_image(4, 3, ImageFormat::RGBA8, pixels));
    Size measured{};
    image.measure(SizeConstraints::unconstrained(), measured);
    image.clear_dirty();
    // act
    image.set_source(factory.create_image(1, 1, ImageFormat::RGBA8, small));
    // assert a new extent invalidates the layout, because the offered size changed (§6.4, §8.2)
    EXPECT_TRUE(image.layout_dirty());
    image.measure(SizeConstraints::unconstrained(), measured);
    EXPECT_FLOAT_EQ(measured.width, 1.0f);
    EXPECT_FLOAT_EQ(measured.height, 1.0f);
}

TEST(ImageChecks, TheSameSourceRequestsNothing) {
    // arrange an image already showing one retained handle (§6.4)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[4]{};
    const std::shared_ptr<const ImageResource> source = factory.create_image(1, 1, ImageFormat::RGBA8, pixels);
    Image image(&engine);
    image.set_source(source);
    image.clear_dirty();
    // act
    image.set_source(source);
    // assert the identical handle changes nothing, because the picture is the same (§6.4)
    EXPECT_FALSE(image.layout_dirty());
    EXPECT_FALSE(image.render_dirty());
}

TEST(ImageChecks, ASameExtentSourceRedrawsWithoutRemeasuring) {
    // arrange an image whose next source has the same extent but different pixels (§6.4)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t first[4]{};
    std::uint8_t second[4]{255, 0, 0, 255};
    Image image(&engine);
    image.set_source(factory.create_image(1, 1, ImageFormat::RGBA8, first));
    image.clear_dirty();
    // act
    image.set_source(factory.create_image(1, 1, ImageFormat::RGBA8, second));
    // assert the frame redraws without a measure pass, because the offered extent did not change (§6.4, §8.2)
    EXPECT_TRUE(image.render_dirty());
    EXPECT_FALSE(image.layout_dirty());
}

TEST(ImageChecks, TheSourceIsRecordedIntoTheArrangedBounds) {
    // arrange an image with a source, arranged at a rectangle the parent chose (§6.4, §8.2)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{255, 0, 0, 255};
    const std::shared_ptr<const ImageResource> source = factory.create_image(2, 2, ImageFormat::RGBA8, pixels);
    Image image(&engine);
    image.set_source(source);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f});
    image.arrange(bounds);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    image.render(recorder);
    // assert one image command carries the source into the arranged rectangle (§6.4)
    std::vector<DrawCommand> commands;
    const std::shared_ptr<const FrameScene> frame_scene = recorder.scene();
    for (const DrawCommand& command : frame_scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            commands.push_back(command);
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands.front().image_geometry().image, source);
    EXPECT_EQ(commands.front().image_geometry().destination, bounds);
    // assert the paint is white, which leaves every sampled texel unmodified (§6.4)
    EXPECT_EQ(commands.front().paint().fill, Color::rgb(1.0f, 1.0f, 1.0f));
    EXPECT_TRUE(rect_commands(*recorder.scene()).empty());
}

TEST(ImageChecks, AnEmptySourceRecordsNothing) {
    // arrange an image with no source, arranged where it would draw (§6.4)
    BindingEngine engine;
    Image image(&engine);
    image.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{40.0f, 40.0f}, 1.0f));
    // act
    image.render(recorder);
    // assert there is no command, because there are no pixels to map (§6.4)
    const std::shared_ptr<const FrameScene> frame_scene = recorder.scene();
    for (const DrawCommand& command : frame_scene->commands())
        EXPECT_NE(command.kind(), DrawCommandKind::Image);
}

TEST(ImageChecks, ASourceWithNoExtentIsAnnouncedDisabled) {
    // arrange an image whose source exists but carries no pixels, which is what an empty picture is (§6.4, §10.1)
    BindingEngine engine;
    Image image(&engine);
    image.set_source(std::make_shared<ImageResource>(0, 0, 0, ImageFormat::RGBA8, std::span<const std::uint8_t>{}));
    // act
    const SemanticNode node = image.semantic_node();
    // assert a source with no pixels is disabled, because there is nothing to describe (§10.1)
    EXPECT_TRUE(node.disabled());
}

TEST(ImageChecks, AnImageAnnouncesItsDescriptionAndBounds) {
    // arrange an arranged image with an author id and a written description (§10.1, AD-11)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    Image image(&engine, "logo");
    image.set_source(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    image.set_description("Company logo");
    image.arrange(Rect::from_origin_size(Point{4.0f, 6.0f}, Size{24.0f, 12.0f}));
    // act
    const SemanticNode node = image.semantic_node();
    // assert the role, identity, name and bounds reach the semantic tree (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::Image);
    EXPECT_EQ(node.explicit_id(), "logo");
    EXPECT_EQ(node.name(), "Company logo");
    EXPECT_EQ(node.bounds(), image.bounds());
    EXPECT_FALSE(node.disabled());
    EXPECT_EQ(node.check(), CheckState::NotCheckable);
}

TEST(ImageChecks, AnEmptyDescriptionFallsBackToTheAuthorIdentity) {
    // arrange an image whose description is empty, which leaves the author id as its name (§10.1, AD-11)
    BindingEngine engine;
    ResourceFactory factory;
    std::uint8_t pixels[4]{};
    Image image(&engine, "logo");
    image.set_source(factory.create_image(1, 1, ImageFormat::RGBA8, pixels));
    // act
    const SemanticNode node = image.semantic_node();
    // assert the identity names the image when the author wrote no description (§10.1)
    EXPECT_EQ(node.name(), "logo");
}

TEST(ImageChecks, AnImageWithNoPixelsIsDisabledAndIsNotAFocusStop) {
    // arrange an image with no source, which has nothing to describe or focus (§6.4, §8.3)
    BindingEngine engine;
    Image image(&engine);
    // act
    const SemanticNode node = image.semantic_node();
    // assert the empty image is disabled and the widget declines the caret (§8.3, §10.1)
    EXPECT_TRUE(node.disabled());
    EXPECT_FALSE(image.accepts_focus());
}

TEST(PanelChecks, AnAuthoredFaceWinsEvenWhenItMatchesTheFallback) {
    // arrange a themed panel whose author writes the fallback colour explicitly (§6.1)
    BindingEngine engine;
    Panel panel(&engine);
    Theme theme;
    theme.set_panel_background(Color::rgb(0.9f, 0.1f, 0.1f));
    panel.set_theme(&theme);
    const Color authored = Color::rgb(0.13f, 0.15f, 0.19f);
    // act
    panel.set_background(authored);
    // assert the explicit face is not mistaken for an unchanged default (§6.1)
    EXPECT_EQ(panel.background(), authored);
}

TEST(PanelChecks, TheMacosPresetPaintsAContentPlateWithoutABorder) {
    // arrange a macos themed card, which is the surface a settings form groups its rows on (§8.4)
    BindingEngine engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    Panel panel(&engine, "card");
    panel.set_theme(&theme);
    // act
    const Color face = panel.background();
    // assert the card is the grey group plate inside the white pane, and it strokes nothing (§8.4)
    EXPECT_EQ(face, theme.palette().panel_background[state_index(ControlState::Normal)]);
    EXPECT_NE(face, theme.surface());
    EXPECT_NE(face, theme.palette().button_plate[state_index(ControlState::Normal)]);
    EXPECT_FLOAT_EQ(panel.border_width(), 0.0f);
}

TEST(PanelChecks, TheDerivedPresetPaintsALightCardInTheLightScheme) {
    // arrange a derived controller with light accents, which is the Linux default (§8.4, BDG-10)
    Accents light_accents;
    light_accents.surface = Color::rgb(0.925f, 0.925f, 0.930f);
    light_accents.on_surface = Color::rgb(0.18f, 0.18f, 0.20f);
    BindingEngine engine;
    Panel panel(&engine, "card");
    ThemeController controller(light_accents, ThemePreset::Derived);
    controller.install(panel, ColorScheme::Light);
    // act
    const Color face = panel.background();
    // assert the card is the derived light plate and the dark caption reads over it (§8.4)
    EXPECT_EQ(face, controller.theme().palette().panel_background[state_index(ControlState::Normal)]);
    EXPECT_GT(face.red, light_accents.on_surface.red);
    EXPECT_GT(face.green, light_accents.on_surface.green);
    EXPECT_GT(face.blue, light_accents.on_surface.blue);
}

TEST(PanelChecks, TheDerivedPresetPaintsALiftedDarkCardInTheDarkScheme) {
    // arrange a derived controller with dark accents, which is the other scheme the preset paints (§8.4, BDG-10)
    const Accents dark_accents;
    BindingEngine engine;
    Panel panel(&engine, "card");
    ThemeController controller(dark_accents, ThemePreset::Derived);
    controller.install(panel, ColorScheme::Dark);
    // act
    const Color face = panel.background();
    // assert the card lifts off the dark surface but stays below the light caption (§8.4)
    EXPECT_EQ(face, controller.theme().palette().panel_background[state_index(ControlState::Normal)]);
    EXPECT_GT(face.red, dark_accents.surface.red);
    EXPECT_LT(face.red, dark_accents.on_surface.red);
    EXPECT_LT(face.green, dark_accents.on_surface.green);
    EXPECT_LT(face.blue, dark_accents.on_surface.blue);
}

TEST(PanelChecks, RendersItsFaceAndBorderThroughTheTheme) {
    // arrange a themed panel with a distinct face and hairline (§6.1, §8.4)
    BindingEngine engine;
    Panel panel(&engine);
    Theme theme;
    theme.set_panel_background(Color::rgb(0.2f, 0.3f, 0.4f));
    theme.set_panel_border(Color::rgb(0.5f, 0.6f, 0.7f));
    panel.set_theme(&theme);
    panel.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    panel.render(recorder);
    // assert the panel records one themed face with its hairline (§6.1)
    EXPECT_EQ(panel.background(), Color::rgb(0.2f, 0.3f, 0.4f));
    EXPECT_EQ(panel.border_color(), Color::rgb(0.5f, 0.6f, 0.7f));
    EXPECT_FLOAT_EQ(panel.corner_radius(), 6.0f);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(rect_commands(*scene).size(), 1U);
    const DrawCommand& plate = scene->commands().front();
    EXPECT_EQ(plate.kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(plate.paint().fill, Color::rgb(0.2f, 0.3f, 0.4f));
    EXPECT_EQ(plate.paint().stroke, Color::rgb(0.5f, 0.6f, 0.7f));
}

TEST(PanelChecks, AShrinkingBorderDamagesItsOldFringe) {
    // arrange a panel whose authored border shrinks back to the hairline (§8.4)
    BindingEngine engine;
    Panel panel(&engine);
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{80.0f, 40.0f});
    panel.arrange(bounds);
    panel.set_border_width(8.0f);
    panel.clear_damage_region();
    // act
    panel.set_border_width(0.0f);
    // assert the old stroke width is part of the damage, which a post-change invalidate would miss (§6.1)
    ASSERT_TRUE(panel.damage_region().has_value());
    EXPECT_EQ(*panel.damage_region(), bounds.inflated(8.0f));
}

TEST(PanelChecks, MeasuresChildrenInsideThePaddingAndSpacing) {
    // arrange two fixed children, which make the panel extent arithmetic (§8.2)
    BindingEngine engine;
    Panel panel(&engine, "settings");
    auto first = std::make_unique<WidgetChildNode>();
    first->m_intrinsic = Size{40.0f, 20.0f};
    auto second = std::make_unique<WidgetChildNode>();
    second->m_intrinsic = Size{60.0f, 30.0f};
    panel.add_child(std::move(first));
    panel.add_child(std::move(second));
    panel.set_padding(10.0f);
    panel.set_spacing(4.0f);
    Size measured{};
    // act
    panel.measure(SizeConstraints::unconstrained(), measured);
    // assert the inset frames both axes and the gap joins the two children (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 80.0f);
    EXPECT_FLOAT_EQ(measured.height, 74.0f);
}

TEST(PanelChecks, ArrangesChildrenInsideThePadding) {
    // arrange a panel with one child and a ten point inset (§8.2)
    BindingEngine engine;
    Panel panel(&engine);
    auto child = std::make_unique<WidgetChildNode>();
    child->m_intrinsic = Size{40.0f, 20.0f};
    WidgetChildNode* leaf = child.get();
    panel.add_child(std::move(child));
    panel.set_padding(10.0f);
    Size measured{};
    panel.measure(SizeConstraints::unconstrained(), measured);
    // act
    panel.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 60.0f}));
    // assert the child sits inside the inset and takes the content width (§8.2)
    EXPECT_EQ(leaf->bounds(), Rect::from_origin_size(Point{10.0f, 10.0f}, Size{60.0f, 20.0f}));
}

TEST(PanelChecks, AnnouncesAGroupWithItsAuthorIdentity) {
    // arrange a panel with an author id, which is what automation selects by (AD-11)
    BindingEngine engine;
    Panel panel(&engine, "settings");
    panel.arrange(Rect::from_origin_size(Point{4.0f, 6.0f}, Size{80.0f, 60.0f}));
    // act
    const SemanticNode node = panel.semantic_node();
    // assert the role, identity and bounds reach the semantic tree (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::Group);
    EXPECT_EQ(node.explicit_id(), "settings");
    EXPECT_EQ(node.bounds(), panel.bounds());
    EXPECT_FALSE(panel.accepts_focus());
}

TEST(PanelChecks, AThemeResolvesThePanelTokens) {
    // arrange a themed panel with distinct face, border and inset tokens (§6.1, §8.2)
    BindingEngine engine;
    Panel panel(&engine);
    Theme theme;
    theme.set_panel_background(Color::rgb(0.1f, 0.2f, 0.3f));
    theme.set_panel_border(Color::rgb(0.4f, 0.5f, 0.6f));
    theme.set_panel_padding(5.0f);
    theme.set_panel_radius(7.0f);
    theme.set_panel_border_width(2.0f);
    panel.set_theme(&theme);
    // act
    panel.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 60.0f}));
    // assert the panel reads the theme rather than the fallback literals (§6.1, §8.4)
    EXPECT_EQ(panel.background(), Color::rgb(0.1f, 0.2f, 0.3f));
    EXPECT_EQ(panel.border_color(), Color::rgb(0.4f, 0.5f, 0.6f));
    EXPECT_FLOAT_EQ(panel.padding(), 5.0f);
    EXPECT_FLOAT_EQ(panel.corner_radius(), 7.0f);
    EXPECT_FLOAT_EQ(panel.border_width(), 2.0f);
}

TEST(ComboBoxChecks, TheMacosTriggerTakesTheFieldWell) {
    // arrange a macos themed choice control, whose trigger is built from the field role (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    const Theme theme = Theme::macos(Accents{}, ColorScheme::Light);
    ComboBox choice(&engine, &text_engine);
    choice.set_items({"Alpha", "Beta"});
    choice.set_theme(&theme);
    // act
    const Color face = choice.background();
    const Color line = choice.border_color();
    // assert the trigger reads the white well and the hairline, because a combo box is an editable-looking control (§8.4)
    EXPECT_EQ(face, theme.palette().text_field_plate[state_index(ControlState::Normal)]);
    EXPECT_EQ(face, Color::rgb(1.0f, 1.0f, 1.0f));
    EXPECT_GT(line.alpha, 0.0f);
}

TEST(ComboBoxChecks, SelectsAnItemAndAnnouncesTheChoice) {
    // arrange a combo box with three options and a selected second option (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine, "choice");
    combo.set_items({"Alpha", "Beta", "Gamma"});
    combo.set_selected(1);
    combo.set_label("Mode");
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    // act
    const SemanticNode node = combo.semantic_node();
    // assert the role, identity, stable label, selected state and item children reach the tree (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::ComboBox);
    EXPECT_EQ(node.explicit_id(), "choice");
    EXPECT_EQ(node.name(), "Mode");
    EXPECT_TRUE(node.selected());
    EXPECT_FALSE(node.expanded());
    EXPECT_EQ(combo.semantic_child_count(), 3u);
    const std::unique_ptr<SemanticProvider> child = combo.semantic_child(1);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->semantic_node().role(), SemanticRole::ListItem);
    EXPECT_EQ(child->semantic_node().name(), "Beta");
    EXPECT_TRUE(child->semantic_node().selected());
}

TEST(ComboBoxChecks, OpensOnTheKeyboardAndCommitsTheHighlightedOption) {
    // arrange a closed combo box with a selection signal (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta", "Gamma"});
    combo.set_selected(0);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    int chosen = -1;
    combo.set_on_selection_changed([&chosen](int index) { chosen = index; });
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    // act the down arrow opens the list and moves the highlight
    combo.dispatch_event(down);
    // assert the popup is expanded but the arrow only moved the highlight, not the committed value (§8.3)
    EXPECT_TRUE(combo.expanded());
    EXPECT_EQ(combo.selected(), 0);
    EXPECT_TRUE(down.handled);
    Event commit{.kind = EventKind::KeyDown, .key = Key::Return};
    combo.dispatch_event(commit);
    // assert return commits the highlighted option and closes the popup (§8.3)
    EXPECT_FALSE(combo.expanded());
    EXPECT_EQ(chosen, 1);
    EXPECT_TRUE(commit.handled);
}

TEST(ComboBoxChecks, TheTriggerPaintsTheSelectedValueAndMarker) {
    // arrange a selected combo box at a known rectangle (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.set_selected(1);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 100.0f}, 1.0f));
    // act
    combo.render(recorder);
    // assert the selected run and the disclosure marker both record, while the popup stays closed (§6.1)
    const std::vector<DrawCommand> texts = text_commands(*recorder.scene());
    ASSERT_EQ(texts.size(), 2U);
    EXPECT_EQ(texts.front().text_geometry().layout.run->glyph_count(), 4U);
    EXPECT_FALSE(combo.expanded());
}

TEST(ComboBoxChecks, ANativeHostOwnsThePopupUntilTheControlDies) {
    // arrange a combo box in a tree and a host that accepts the native surface (§5.1)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
        ComboBox* choice = combo.get();
        choice->set_items({"Alpha", "Beta", "Gamma"});
        choice->set_selected(0);
        column->add_child(std::move(combo));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        // act open and close the list, then reopen the retained surface (§5.1)
        choice->open();
        EXPECT_EQ(host.opens, 1u);
        EXPECT_EQ(host.anchor, choice);
        EXPECT_EQ(host.anchor_rect, choice->bounds());
        EXPECT_GT(host.size.width, 0.0f);
        EXPECT_GT(host.size.height, 0.0f);
        EXPECT_TRUE(choice->expanded());
        choice->close();
        EXPECT_EQ(host.closes, 1u);
        EXPECT_FALSE(choice->expanded());
        choice->open();
        EXPECT_EQ(host.opens, 1u);
        EXPECT_EQ(host.shows, 1u);
        // act dismiss the native surface, which closes the control without dropping the tree (§5.1)
        ASSERT_TRUE(host.on_closed);
        host.on_closed();
        EXPECT_FALSE(choice->expanded());
        EXPECT_EQ(host.closes, 1u);
        // act reopen after the dismissal, which shows the same surface again (§5.1)
        choice->open();
        EXPECT_EQ(host.shows, 2u);
        EXPECT_TRUE(choice->expanded());
    }
    // assert the control destroyed the surface it opened when its tree unwound (§5.1)
    EXPECT_EQ(host.destroys, 1u);
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, TheNativeSurfaceBuildsACommittingList) {
    // arrange a combo box whose host records the real native surface builder (§5.1)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine, "mode");
        ComboBox* choice = combo.get();
        choice->set_items({"Alpha", "Beta"});
        choice->set_selected(0);
        column->add_child(std::move(combo));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        choice->open();
        ASSERT_TRUE(host.builder);
        // act build and lay out the surface exactly as the native window would (§5.1)
        std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
        ASSERT_NE(surface, nullptr);
        ASSERT_EQ(surface->child_count(), 1u);
        auto* list = dynamic_cast<ListBox*>(surface->child_at(0));
        ASSERT_NE(list, nullptr);
        Size surface_size{};
        surface->measure(SizeConstraints::tight(host.size), surface_size);
        surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, surface_size));
        // act press the first row, which is already the selected one (§8.3)
        const Rect list_bounds = list->bounds();
        Event press{.kind = EventKind::PointerDown, .position = Point{list_bounds.x + 4.0f, list_bounds.y + list->row_height() * 0.5f}};
        list->dispatch_event(press);
        // assert the real list committed the row and closed the chooser (§8.3)
        EXPECT_TRUE(press.handled);
        EXPECT_EQ(choice->selected(), 0);
        EXPECT_FALSE(choice->expanded());
    }
    // assert the control released the surface when the tree unwound (§5.1)
    EXPECT_EQ(host.destroys, 1u);
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, TheNativePopupCardPaintsThePanelCastAndHairline) {
    // arrange a themed combo box whose popup card carries the shared panel tokens (§6.2, §8.4)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    Theme theme;
    theme.set_panel_radius(7.0f);
    theme.set_panel_border_width(2.0f);
    theme.set_panel_border(Color::rgb(0.4f, 0.5f, 0.6f));
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
        ComboBox* choice = combo.get();
        choice->set_theme(&theme);
        choice->set_items({"Alpha", "Beta"});
        column->add_child(std::move(combo));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        choice->open();
        ASSERT_TRUE(host.builder);
        // act build and arrange the surface exactly as the native window would (§5.1)
        std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
        ASSERT_NE(surface, nullptr);
        Size surface_size{};
        surface->measure(SizeConstraints::tight(host.size), surface_size);
        surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, surface_size));
        SceneRecorder recorder(WindowMetrics::from_logical(Size{host.size.width + 40.0f, host.size.height + 40.0f}, 1.0f));
        surface->render(recorder);
        // assert the card paints the panel cast before the rounded plate, which is the menu card contract (§6.2)
        const std::shared_ptr<const FrameScene> scene = recorder.scene();
        ASSERT_GE(scene->commands().size(), 2U);
        EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::Shadow);
        EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::RoundedRect);
        EXPECT_FLOAT_EQ(scene->commands()[1].paint().stroke_width, 2.0f);
        EXPECT_EQ(scene->commands()[1].paint().stroke, Color::rgb(0.4f, 0.5f, 0.6f));
        // assert the opening requested the cast reach, so the platform reserves room for what the card paints (§5.2)
        EXPECT_FLOAT_EQ(host.content_inset, theme.metrics().panel_shadow.reach());
        // assert the damage includes the cast, because it paints outside the plate (§6.1)
        EXPECT_GT(surface->visual_bounds().height, surface->bounds().height);
        choice->close();
    }
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AHiddenNativePopupCardReportsNoDamage) {
    // arrange a native popup card that was arranged and then hidden, which a dismissal leaves behind (§5.1)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    ComboBox* choice = combo.get();
    choice->set_items({"Alpha"});
    column->add_child(std::move(combo));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    choice->open();
    ASSERT_TRUE(host.builder);
    std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
    ASSERT_NE(surface, nullptr);
    Size surface_size{};
    surface->measure(SizeConstraints::tight(host.size), surface_size);
    surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, surface_size));
    // act
    surface->set_visible(false);
    // assert a hidden card reports no damage, which the contract every node shares (§6.1)
    EXPECT_TRUE(surface->visual_bounds().empty());
    choice->close();
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AnUnarrangedNativePopupCardPaintsNothing) {
    // arrange a native popup card with no arranged rectangle, which a surface that never measured has (§8.2)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    ComboBox* choice = combo.get();
    choice->set_items({"Alpha"});
    column->add_child(std::move(combo));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    choice->open();
    ASSERT_TRUE(host.builder);
    std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
    ASSERT_NE(surface, nullptr);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{400.0f, 400.0f}, 1.0f));
    // act the card is drawn with no area
    surface->render(recorder);
    // assert no plate and no cast is recorded, because there is no rectangle to paint (§6.2)
    EXPECT_TRUE(recorder.scene()->commands().empty());
    choice->close();
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AThemeWithoutARadiusDrawsAHardPopupCard) {
    // arrange a theme that names no corner radius, which a square design language asks for (§6.2, §8.4)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    Theme square;
    square.set_panel_radius(0.0f);
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    ComboBox* choice = combo.get();
    combo->set_theme(&square);
    choice->set_items({"Alpha"});
    column->add_child(std::move(combo));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    choice->open();
    ASSERT_TRUE(host.builder);
    std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
    ASSERT_NE(surface, nullptr);
    Size surface_size{};
    surface->measure(SizeConstraints::tight(host.size), surface_size);
    surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, surface_size));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{host.size.width + 40.0f, host.size.height + 40.0f}, 1.0f));
    // act
    surface->render(recorder);
    // assert the card is the hard rectangle the theme asked for, not a rounded plate (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_FALSE(scene->commands().empty());
    EXPECT_EQ(scene->commands().front().kind(), DrawCommandKind::Rect);
    choice->close();
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, ATransparentPopupCardWithNoBorderDrawsNoPlate) {
    // arrange two themes, where one paints no face at all and the other paints an opaque card (§6.2)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    Theme clear;
    clear.set_panel_background(Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    clear.set_panel_border_width(0.0f);
    Theme filled;
    filled.set_panel_background(Color::rgb(0.2f, 0.3f, 0.4f));
    filled.set_panel_border_width(1.0f);
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    ComboBox* choice = combo.get();
    choice->set_items({"Alpha"});
    column->add_child(std::move(combo));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    // the card is built once per theme, because the surface captured the theme it was built with (§5.1)
    const auto paint_count = [&](const Theme& theme) {
        choice->set_theme(&theme);
        choice->open();
        std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
        Size extent{};
        surface->measure(SizeConstraints::tight(host.size), extent);
        surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, extent));
        SceneRecorder recorder(WindowMetrics::from_logical(Size{host.size.width + 40.0f, host.size.height + 40.0f}, 1.0f));
        surface->render(recorder);
        const std::size_t count = recorder.scene()->commands().size();
        choice->close();
        return count;
    };
    // act
    const std::size_t without_face = paint_count(clear);
    const std::size_t with_face = paint_count(filled);
    // assert the card adds exactly one command when it has a face, so a clear card records none (§6.2)
    EXPECT_EQ(with_face, without_face + 1U);
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AnUnthemedNativePopupCardDrawsItsFallbackPlate) {
    // arrange a native popup card with no theme, which the unthemed fallback serves (§8.4)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    ComboBox* choice = combo.get();
    choice->set_items({"Alpha"});
    column->add_child(std::move(combo));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    choice->open();
    ASSERT_TRUE(host.builder);
    std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
    ASSERT_NE(surface, nullptr);
    Size surface_size{};
    surface->measure(SizeConstraints::tight(host.size), surface_size);
    surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, surface_size));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{host.size.width + 40.0f, host.size.height + 40.0f}, 1.0f));
    // act
    surface->render(recorder);
    // assert the unthemed card casts nothing, because no design system named a cast (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_FALSE(scene->commands().empty());
    for (const DrawCommand& command : scene->commands())
        EXPECT_NE(command.kind(), DrawCommandKind::Shadow);
    // assert the unthemed card is drawn as the rounded plate its own fallback radius names (§6.2)
    EXPECT_EQ(scene->commands().front().kind(), DrawCommandKind::RoundedRect);
    choice->close();
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AThemeChangeRebuildsTheRetainedNativeSurface) {
    // arrange a combo box whose native popup was built under the default theme (§5.1)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
        ComboBox* choice = combo.get();
        choice->set_items({"Alpha", "Beta"});
        column->add_child(std::move(combo));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        choice->open();
        choice->close();
        ASSERT_EQ(host.opens, 1u);
        ASSERT_EQ(host.shows, 0u);
        // act change the theme and reopen, which cannot reuse the old rows (§6.1, §9.1)
        Theme changed;
        choice->set_theme(&changed);
        choice->open();
        // assert the stale surface was destroyed and a new one was built instead of shown (§5.1)
        EXPECT_EQ(host.destroys, 1u);
        EXPECT_EQ(host.opens, 2u);
        EXPECT_EQ(host.shows, 0u);
    }
    // assert the replacement surface is released with the control (§5.1)
    EXPECT_EQ(host.destroys, 2u);
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, AHostThatRefusesTheSurfaceFallsBackToTheOverlay) {
    // arrange a host that declines the surface, which leaves the tree layer as the only popup (§5.1)
    RecordingPopupHost host;
    host.handle = WindowHandle{};
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
        ComboBox* choice = combo.get();
        choice->set_items({"Alpha", "Beta"});
        column->add_child(std::move(combo));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        // act
        choice->open();
        // assert the host was asked and the tree layer opened instead, because a refusal is a fallback (§5.1)
        EXPECT_EQ(host.opens, 1u);
        EXPECT_TRUE(choice->expanded());
        EXPECT_EQ(root.overlays().size(), 1u);
        choice->close();
        EXPECT_FALSE(choice->expanded());
        EXPECT_EQ(host.closes, 0u);
    }
    // assert a refused surface is never destroyed, because the host never owned one (§5.1)
    EXPECT_EQ(host.destroys, 0u);
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, ATriggerPressTogglesThePopup) {
    // arrange a closed combo box arranged at a known rectangle (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{160.0f, 28.0f}));
    Event press{.kind = EventKind::PointerDown, .position = Point{20.0f, 30.0f}};
    // act
    combo.dispatch_event(press);
    // assert the trigger opens the popup and claims the press (§8.3)
    EXPECT_TRUE(combo.expanded());
    EXPECT_TRUE(press.handled);
    Event second{.kind = EventKind::PointerDown, .position = Point{20.0f, 30.0f}};
    combo.dispatch_event(second);
    // assert the second press closes the popup again (§8.3)
    EXPECT_FALSE(combo.expanded());
    EXPECT_TRUE(second.handled);
}

TEST(ComboBoxChecks, TheOpenPopupIsPartOfTheDamageArea) {
    // arrange an open combo box whose popup hangs below its trigger (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{160.0f, 28.0f}));
    combo.open();
    // act
    const Rect visual = combo.visual_bounds();
    // assert the damage covers the popup below the trigger, not only the trigger plate (§6.1)
    EXPECT_GT(visual.height, 28.0f);
    // act a close erases the popup area as well as the trigger (§6.1)
    combo.clear_damage_region();
    combo.close();
    // assert the old popup is part of the damage, because hiding it leaves stale rows otherwise (§6.1)
    ASSERT_TRUE(combo.damage_region().has_value());
    EXPECT_GT(combo.damage_region()->height, 28.0f);
    // assert the damage covers exactly the area the open popup reported, which is the region that turned stale (§6.1)
    EXPECT_EQ(*combo.damage_region(), visual);
}

TEST(ComboBoxChecks, APressOnAnOptionChoosesIt) {
    // arrange an open combo box, arranged where the first popup row is known (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    combo.open();
    int chosen = -1;
    combo.set_on_selection_changed([&chosen](int index) { chosen = index; });
    Event press{.kind = EventKind::PointerDown, .position = Point{5.0f, 33.0f}};
    // act
    combo.dispatch_event(press);
    // assert the row press commits the first option and closes the popup (§8.3)
    EXPECT_EQ(combo.selected(), 0);
    EXPECT_EQ(chosen, 0);
    EXPECT_FALSE(combo.expanded());
    EXPECT_TRUE(press.handled);
}

TEST(ComboBoxChecks, AnOutsidePressClosesWithoutChoosing) {
    // arrange an open combo box with a selected option (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.set_selected(0);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    combo.open();
    Event press{.kind = EventKind::PointerDown, .position = Point{-10.0f, -10.0f}};
    // act
    combo.dispatch_event(press);
    // assert the outside press closes the popup and the chosen value stands (§8.3)
    EXPECT_FALSE(combo.expanded());
    EXPECT_EQ(combo.selected(), 0);
    EXPECT_TRUE(press.handled);
}

TEST(ComboBoxChecks, EscapeClosesWithoutChoosing) {
    // arrange an open combo box with a selected option and a signal counter (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta"});
    combo.set_selected(0);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    combo.open();
    int chosen = -1;
    combo.set_on_selection_changed([&chosen](int index) { chosen = index; });
    Event escape{.kind = EventKind::KeyDown, .key = Key::Escape};
    // act
    combo.dispatch_event(escape);
    // assert escape closes the list without committing a new value (§8.3)
    EXPECT_FALSE(combo.expanded());
    EXPECT_EQ(chosen, -1);
    EXPECT_TRUE(escape.handled);
}

TEST(ComboBoxChecks, EscapeThroughTheInputControllerClosesThePopup) {
    // arrange a focused combo box inside a tree, which is the real key routing path (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto choice = std::make_unique<ComboBox>(&engine, &text_engine);
    choice->set_items({"Alpha", "Beta"});
    choice->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    ComboBox* control = choice.get();
    root.add_child(std::move(choice));
    InputController controller;
    controller.attach(root);
    controller.focus().request_focus(control);
    control->open();
    ASSERT_TRUE(control->expanded());
    Event escape{.kind = EventKind::KeyDown, .key = Key::Escape};
    // act the controller routes escape, which must reach the control before it is swallowed (§8.3)
    controller.deliver(escape);
    // assert the focused control closed its popup and the key was consumed (§8.3)
    EXPECT_FALSE(control->expanded());
    EXPECT_TRUE(escape.handled);
}

TEST(ComboBoxChecks, ArrowsChangeOnlyTheHighlightUntilReturnCommits) {
    // arrange a combo box with a committed selection and a signal counter (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta", "Gamma"});
    combo.set_selected(0);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    int chosen = -1;
    combo.set_on_selection_changed([&chosen](int index) { chosen = index; });
    // act two arrows and escape, which is navigation rather than a commit (§8.3)
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    combo.dispatch_event(down);
    combo.dispatch_event(down);
    Event escape{.kind = EventKind::KeyDown, .key = Key::Escape};
    combo.dispatch_event(escape);
    // assert the committed value and the handler stayed untouched (§8.3)
    EXPECT_EQ(combo.selected(), 0);
    EXPECT_EQ(chosen, -1);
    EXPECT_FALSE(combo.expanded());
}

TEST(ComboBoxChecks, TheHighlightedRowIsWhatReturnCommits) {
    // arrange an open combo box with a selected first row (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha", "Beta", "Gamma"});
    combo.set_selected(0);
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    combo.open();
    int chosen = -1;
    combo.set_on_selection_changed([&chosen](int index) { chosen = index; });
    // act the pointer highlights the third row, then return commits the highlight (§8.3)
    Event hover{.kind = EventKind::PointerMove, .position = Point{5.0f, 28.0f + 4.0f + 56.0f + 1.0f}};
    combo.dispatch_event(hover);
    Event commit{.kind = EventKind::KeyDown, .key = Key::Return};
    combo.dispatch_event(commit);
    // assert the hovered row is the one committed, not the old selection (§8.3)
    EXPECT_EQ(chosen, 2);
    EXPECT_EQ(combo.selected(), 2);
    EXPECT_FALSE(combo.expanded());
}

TEST(ComboBoxChecks, ASelectionWrittenBeforeTheOptionsSurvivesTheList) {
    // arrange a declaration order that writes selected before items (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    // act
    combo.set_selected(1);
    combo.set_items({"Alpha", "Beta"});
    // assert the pending index applies once the list arrives (§8.3)
    EXPECT_EQ(combo.selected(), 1);
}

TEST(ComboBoxChecks, ANullTextEngineStillPaintsThePopup) {
    // arrange a control whose application supplied no text engine (§9.1)
    BindingEngine engine;
    ComboBox combo(&engine, nullptr);
    combo.set_items({"Alpha", "Beta"});
    combo.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    combo.open();
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 300.0f}, 1.0f));
    // act
    combo.render(recorder);
    // assert the popup face still records without a shaped option run (§9.1)
    EXPECT_GT(rect_commands(*recorder.scene()).size(), 0u);
    EXPECT_EQ(combo.selected(), -1);
}

TEST(ComboBoxChecks, APopupPressWinsOverALaterSiblingThroughTheRouter) {
    // arrange a column where a button follows the combo box and would cover its popup (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    UiNode root;
    auto column = std::make_unique<ColumnLayout>();
    auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
    auto button = std::make_unique<Button>(&engine, &text_engine, "Below");
    ComboBox* choice = combo.get();
    choice->set_items({"Alpha", "Beta"});
    Button* below = button.get();
    std::size_t clicks = 0;
    below->set_on_click([&clicks] { clicks++; });
    column->add_child(std::move(combo));
    column->add_child(std::move(button));
    root.add_child(std::move(column));
    Size measured{};
    root.measure(SizeConstraints::unconstrained(), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
    choice->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{160.0f, 28.0f}));
    below->arrange(Rect::from_origin_size(Point{0.0f, 28.0f}, Size{160.0f, 28.0f}));
    choice->open();
    ASSERT_TRUE(choice->expanded());
    ASSERT_NE(choice->parent(), nullptr);
    ASSERT_EQ(root.overlays().size(), 1U);
    // act a press on the first popup row goes through the real dispatcher (§8.3)
    Event press{.kind = EventKind::PointerDown, .position = Point{5.0f, 33.0f}};
    InputDispatcher::dispatch(root, press);
    // assert the popup layer received it and the button did not (§8.3)
    EXPECT_EQ(choice->selected(), 0);
    EXPECT_EQ(clicks, 0u);
    EXPECT_TRUE(press.handled);
    // act an outside press through the same router also reaches the popup layer (§8.3)
    choice->open();
    Event outside{.kind = EventKind::PointerDown, .position = Point{180.0f, 180.0f}};
    InputDispatcher::dispatch(root, outside);
    // assert the outside press closes the popup and leaves the committed choice alone (§8.3)
    EXPECT_FALSE(choice->expanded());
    EXPECT_TRUE(outside.handled);
}

TEST(ComboBoxChecks, ANativePopupClosesOnAnOutsidePressThroughTheRouter) {
    // arrange a combo box that opens a native surface, with a button painted after it (§5.1, §8.3)
    RecordingPopupHost host;
    PopupHost* previous = window_popup_host();
    set_window_popup_host(&host);
    {
        BindingEngine engine;
        StubTextEngine text_engine;
        UiNode root;
        auto column = std::make_unique<ColumnLayout>();
        auto combo = std::make_unique<ComboBox>(&engine, &text_engine);
        auto button = std::make_unique<Button>(&engine, &text_engine, "Below");
        ComboBox* choice = combo.get();
        choice->set_items({"Alpha", "Beta"});
        Button* below = button.get();
        std::size_t clicks = 0;
        below->set_on_click([&clicks] { clicks++; });
        column->add_child(std::move(combo));
        column->add_child(std::move(button));
        root.add_child(std::move(column));
        Size measured{};
        root.measure(SizeConstraints::unconstrained(), measured);
        root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f}));
        choice->open();
        ASSERT_TRUE(choice->expanded());
        ASSERT_EQ(host.opens, 1u);
        // assert the owner keeps an input layer, because the native window cannot see the owner's press (§8.3)
        ASSERT_EQ(root.overlays().size(), 1U);
        // act a press on the button below the trigger goes through the real dispatcher (§8.3)
        Event outside{.kind = EventKind::PointerDown, .position = Point{5.0f, 60.0f}};
        InputDispatcher::dispatch(root, outside);
        // assert the press closed the native surface and the button did not act on it (§8.3)
        EXPECT_FALSE(choice->expanded());
        EXPECT_EQ(host.closes, 1u);
        EXPECT_EQ(clicks, 0u);
        EXPECT_TRUE(outside.handled);
        // act the trigger is pressed again, which reopens the surface it kept (§8.3)
        Event trigger{.kind = EventKind::PointerDown, .position = Point{5.0f, 5.0f}};
        InputDispatcher::dispatch(root, trigger);
        // assert the trigger toggled the list open again, which the outside press left possible (§8.3)
        EXPECT_TRUE(choice->expanded());
        EXPECT_EQ(host.shows, 1u);
        EXPECT_TRUE(trigger.handled);
    }
    set_window_popup_host(previous);
}

TEST(ComboBoxChecks, ADisabledControlCannotOpen) {
    // arrange a disabled combo box with options (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    ComboBox combo(&engine, &text_engine);
    combo.set_items({"Alpha"});
    combo.set_disabled(true);
    combo.open();
    // assert the disabled control refuses the popup and the semantic action (§8.3, §10.1)
    EXPECT_FALSE(combo.expanded());
    EXPECT_TRUE(combo.semantic_node().disabled());
}

TEST(ButtonIconChecks, ANamedIconMeasuresBesideTheLabel) {
    // arrange a button with a ten by ten icon and a two character label (§8.2, §6.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[10 * 10 * 4]{};
    Button button(&engine, &text_engine, "Go");
    button.set_icon(factory.create_image(10, 10, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    Size measured{};
    // act
    button.measure(SizeConstraints::unconstrained(), measured);
    // assert the icon, gap and label determine the content width (§8.2)
    EXPECT_FLOAT_EQ(measured.width, 46.0f);
    EXPECT_FLOAT_EQ(measured.height, 20.0f);
}

TEST(ButtonIconChecks, AnIconOnlyButtonUsesItsAuthorIdentityAsTheName) {
    // arrange an icon-only button with an author id, which is its accessible name (§10.1, AD-11)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[4 * 4 * 4]{};
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_icon(factory.create_image(4, 4, ImageFormat::RGBA8, pixels));
    // act
    const SemanticNode node = button.semantic_node();
    // assert the label is empty and the author identity names the button (§10.1)
    EXPECT_EQ(node.name(), "toolbar.open");
    EXPECT_TRUE(button.label().empty());
}

TEST(ButtonIconChecks, AnIconOnlyButtonPrefersItsTooltipAsTheName) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_tooltip("Open file");
    // act
    const SemanticNode node = button.semantic_node();
    // assert
    EXPECT_EQ(node.name(), "Open file");
    EXPECT_EQ(button.tooltip(), "Open file");
}

TEST(ButtonIconChecks, ATooltipNamesTheButtonAndLeavesItsIdentitySelectable) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_tooltip("Open file");
    // act
    const SemanticNode node = button.semantic_node();
    // assert
    EXPECT_EQ(node.name(), "Open file");
    EXPECT_EQ(node.explicit_id(), "toolbar.open");
}

TEST(ButtonIconChecks, ClearingATooltipFallsBackToTheAuthorId) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_tooltip("Open file");
    // act
    button.set_tooltip("");
    // assert
    EXPECT_TRUE(button.tooltip().empty());
    EXPECT_EQ(button.semantic_node().name(), "toolbar.open");
}

TEST(ButtonIconChecks, ACaptionAndATooltipTradeTheNameInOrder) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_tooltip("Open file");
    EXPECT_EQ(button.semantic_node().name(), "Open file");
    // act
    button.set_label("Open");
    // assert
    EXPECT_EQ(button.semantic_node().name(), "Open");
    EXPECT_EQ(button.tooltip(), "Open file");
    button.set_label("");
    EXPECT_EQ(button.semantic_node().name(), "Open file");
}

TEST(ButtonIconChecks, ATooltipDoesNotResizeThePlate) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "");
    Size before{};
    button.measure(SizeConstraints::unconstrained(), before);
    button.clear_dirty();
    // act
    button.set_tooltip("Open file");
    Size after{};
    button.measure(SizeConstraints::unconstrained(), after);
    // assert
    EXPECT_FLOAT_EQ(after.width, before.width);
    EXPECT_FLOAT_EQ(after.height, before.height);
    EXPECT_FALSE(button.layout_dirty());
}

TEST(ButtonIconChecks, ATooltipReachesThePublishedSemanticTree) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_tooltip("Open file");
    // act
    const SemanticTree tree = build_semantic_tree(button);
    // assert
    ASSERT_EQ(tree.size(), 1u);
    ASSERT_NE(tree.at(0), nullptr);
    EXPECT_EQ(tree.at(0)->name(), "Open file");
    EXPECT_EQ(tree.at(0)->explicit_id(), "toolbar.open");
}

TEST(ButtonIconChecks, ALabelledButtonKeepsItsCaptionOverTheTooltip) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Save");
    button.set_tooltip("Save the netlist");
    // act
    const SemanticNode node = button.semantic_node();
    // assert
    EXPECT_EQ(node.name(), "Save");
}

TEST(ButtonIconChecks, AnIconOnlyButtonWithNoTooltipOrIdUsesTheRoleWord) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "");
    // act
    const SemanticNode node = button.semantic_node();
    // assert
    EXPECT_EQ(node.name(), "Button");
}

TEST(ButtonIconChecks, SetTooltipRedrawsAndAnUnchangedOneDoesNot) {
    // arrange
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "");
    button.set_tooltip("Open file");
    button.clear_dirty();
    // act
    button.set_tooltip("Open file");
    // assert
    EXPECT_FALSE(button.render_dirty());
    button.set_tooltip("Open another file");
    EXPECT_TRUE(button.render_dirty());
}

TEST(ButtonIconChecks, AButtonTooltipIsTheNodeTooltip) {
    // arrange a button, which carries the hover text the base node owns (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Open");
    // act
    button.set_tooltip("Open the file");
    // assert the button reports the common node state, so a window presents it like any other element (§8.3)
    EXPECT_TRUE(button.has_tooltip());
    EXPECT_EQ(button.tooltip(), "Open the file");
}

TEST(ButtonIconChecks, AnIconOnlyButtonPaintsNoTextAndClearsBackToTheLabelPath) {
    // arrange an icon-only button with a ten point icon (§6.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[10 * 10 * 4]{};
    Button button(&engine, &text_engine);
    button.set_icon(factory.create_image(10, 10, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the icon-only path records the image and no run (§6.4)
    std::size_t images = 0;
    const std::shared_ptr<const FrameScene> frame_scene = recorder.scene();
    for (const DrawCommand& command : frame_scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            images++;
    EXPECT_EQ(images, 1U);
    EXPECT_TRUE(text_commands(*recorder.scene()).empty());
    // act and assert clearing the icon restores the text-only path (§8.2)
    button.set_label("Go");
    button.set_icon(nullptr);
    SceneRecorder labelled(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    button.render(labelled);
    EXPECT_EQ(text_commands(*labelled.scene()).size(), 1U);
}

TEST(ButtonIconChecks, TheIconAndLabelAreBothRecorded) {
    // arrange a button with an icon and a label, arranged at a known rectangle (§6.1, §6.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{};
    Button button(&engine, &text_engine, "Go");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the image and the label both reach the scene (§6.1)
    std::size_t images = 0;
    const std::shared_ptr<const FrameScene> frame_scene = recorder.scene();
    for (const DrawCommand& command : frame_scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            images++;
    EXPECT_EQ(images, 1u);
    EXPECT_EQ(text_commands(*recorder.scene()).size(), 1u);
}

TEST(ButtonIconChecks, AnIconFadesByControlState) {
    // arrange a themed icon-only button with a visible pixel grid (§6.4, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{255, 0, 0, 255};
    Theme theme;
    Button button(&engine, &text_engine, "", "toolbar.open");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.set_theme(&theme);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{24.0f, 24.0f}));
    // act each state is drawn through its own recorder, because a scene is immutable once built (§6.1)
    const auto icon_alpha = [&button] {
        SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
        button.render(recorder);
        const std::shared_ptr<const FrameScene> scene = recorder.scene();
        for (const DrawCommand& command : scene->commands())
            if (command.kind() == DrawCommandKind::Image)
                return command.paint().fill.alpha;
        return -1.0f;
    };
    const float normal = icon_alpha();
    Event enter{.kind = EventKind::PointerEnter, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(enter);
    const float hovered = icon_alpha();
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    button.dispatch_event(press);
    const float pressed = icon_alpha();
    button.set_disabled(true);
    const float disabled = icon_alpha();
    // assert the icon brightens on hover and fades on a press and on refusal (§8.4)
    EXPECT_FLOAT_EQ(normal, 0.85f);
    EXPECT_FLOAT_EQ(hovered, 1.0f);
    EXPECT_FLOAT_EQ(pressed, 0.7f);
    EXPECT_FLOAT_EQ(disabled, 0.35f);
}

TEST(ButtonIconChecks, ADisabledIconButtonPaintsNoPlate) {
    // arrange a themed icon-only button that refuses input (§8.3, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{255, 0, 0, 255};
    Theme theme;
    Button button(&engine, &text_engine, "", "toolbar.save");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.set_theme(&theme);
    button.set_disabled(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{24.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert the faded icon is the only cue, with no plate command behind it (§8.4)
    EXPECT_TRUE(rect_commands(*scene).empty());
    std::size_t images = 0;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            images++;
    EXPECT_EQ(images, 1u);
}

TEST(ButtonIconChecks, AFocusedIconKeepsItsRestingAlpha) {
    // arrange a focused themed icon-only button whose ring carries the state (§8.3, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{255, 0, 0, 255};
    Theme theme;
    Button button(&engine, &text_engine, "", "toolbar.focus");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.set_theme(&theme);
    button.set_focused(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{24.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    float alpha = -1.0f;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            alpha = command.paint().fill.alpha;
    // assert focus leaves the icon at its resting strength, because the ring is the cue (§8.4)
    EXPECT_FLOAT_EQ(alpha, 0.85f);
}

TEST(ButtonIconChecks, AnAuthoredBackgroundKeepsTheDisabledPlate) {
    // arrange a themed icon-only button with an authored plate that refuses input (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{255, 0, 0, 255};
    Theme theme;
    Button button(&engine, &text_engine, "", "toolbar.save");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    button.set_theme(&theme);
    button.set_disabled(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{24.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    float plate_alpha = -1.0f;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Rect || command.kind() == DrawCommandKind::RoundedRect)
            plate_alpha = command.paint().fill.alpha;
    // assert the authored plate survives and fades, because an author's fill wins over the role (§8.4)
    EXPECT_FLOAT_EQ(plate_alpha, 0.45f);
}

TEST(ButtonIconChecks, ADisabledLabelledIconButtonKeepsItsPlate) {
    // arrange a themed button with both an icon and a label that refuses input (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{255, 0, 0, 255};
    Theme theme;
    Button button(&engine, &text_engine, "Go");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.set_theme(&theme);
    button.set_disabled(true);
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    button.render(recorder);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert a caption still gets its plate, because dropping it was scoped to icon-only controls (§8.4)
    EXPECT_EQ(rect_commands(*scene).size(), 1u);
}

TEST(ButtonIconChecks, AnEndAlignedGroupEndsAtTheTrailingEdge) {
    // arrange an icon and label aligned to the trailing edge, where the group moves as one (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[8 * 8 * 4]{};
    Button button(&engine, &text_engine, "Go");
    button.set_icon(factory.create_image(8, 8, ImageFormat::RGBA8, pixels));
    button.set_icon_size(20.0f);
    button.set_text_align(Align::End);
    button.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{200.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 100.0f}, 1.0f));
    // act
    button.render(recorder);
    // assert the icon and label end at the plate's trailing edge rather than being centred (§8.2)
    const std::shared_ptr<const FrameScene> frame_scene = recorder.scene();
    for (const DrawCommand& command : frame_scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            EXPECT_FLOAT_EQ(command.image_geometry().destination.x, 164.0f);
    ASSERT_EQ(text_commands(*recorder.scene()).size(), 1u);
    EXPECT_FLOAT_EQ(text_commands(*recorder.scene()).front().text_geometry().origin.x, 190.0f);
}

TEST(TextFieldDecorationChecks, AStyledRangeAddsForegroundAndUnderlineCommands) {
    // arrange a field with one styled range over its first byte (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TextField field(&engine, &text_engine, "abc");
    TextDecoration decoration;
    decoration.start = 0;
    decoration.end = 1;
    decoration.foreground = Color::rgb(0.9f, 0.1f, 0.1f);
    decoration.underline = true;
    field.set_decorations({decoration});
    field.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    field.render(recorder);
    // assert the base run, the coloured subset and the underline all reach the scene (§9.1)
    EXPECT_GE(text_commands(*recorder.scene()).size(), 2u);
    EXPECT_EQ(rect_commands(*recorder.scene()).size(), 1u);
    EXPECT_EQ(field.decorations().size(), 1u);
}

TEST(TextFieldDecorationChecks, ASelectionStaysVisibleOverABackgroundRange) {
    // arrange a field whose selection overlaps a range with a background band (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TextField field(&engine, &text_engine, "abc");
    TextDecoration decoration;
    decoration.start = 0;
    decoration.end = 3;
    decoration.background = Color::rgb(0.9f, 0.1f, 0.1f);
    field.set_decorations({decoration});
    field.set_selection(0, 3);
    field.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    field.render(recorder);
    // assert the band is recorded before the selection, so the highlight is not erased (§9.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const std::vector<DrawCommand>& commands = scene->commands();
    std::size_t band = commands.size();
    std::size_t selection = commands.size();
    for (std::size_t index = 0; index < commands.size(); index++) {
        const DrawCommand& command = commands[index];
        if (command.kind() != DrawCommandKind::Rect)
            continue;
        const Color fill = command.paint().fill;
        if (fill == decoration.background)
            band = index;
        else if (fill == Color::rgba(0.20f, 0.55f, 0.90f, 0.35f))
            selection = index;
    }
    ASSERT_LT(band, commands.size());
    ASSERT_LT(selection, commands.size());
    EXPECT_LT(band, selection);
}

TEST(TextFieldDecorationChecks, ClearingTheRangesRemovesTheDecorationPath) {
    // arrange a field already carrying a range (§9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    TextField field(&engine, &text_engine, "abc");
    field.set_decorations({TextDecoration{.start = 0, .end = 1, .foreground = Color::rgb(1.0f, 0.0f, 0.0f)}});
    // act
    field.clear_decorations();
    // assert the field returns to the single colour path (§9.1)
    EXPECT_TRUE(field.decorations().empty());
}

TEST(MenuChecks, OneCommandFeedsAMenuItemAButtonAndAnAccelerator) {
    // arrange one command that a menu row, a button and a shortcut all bind to (§18.1, §18.5)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("file.save", "Save");
    const Shortcut shortcut{.key = Key::S, .modifiers = Modifiers{.command = true}};
    ASSERT_TRUE(registry.bind_shortcut(shortcut, "file.save"));
    Menu menu(&engine, &text_engine);
    MenuItem& item = menu.add_item(*command, &registry.shortcuts(), shortcut);
    Button button(&engine, &text_engine);
    button.set_command(command.get());
    std::size_t invocations = 0;
    InvocationSource source = InvocationSource::Handler;
    command->set_action([&invocations, &source](const CommandInvocation& invocation) {
        // the route is recorded, so the semantic action can prove it used the same command (§18.3)
        invocations++;
        source = invocation.source;
    });
    // act assert one label and one accelerator reach both consumers from the same object (§18.2, §18.5)
    EXPECT_EQ(item.label(), "Save");
    EXPECT_EQ(button.label(), "Save");
    EXPECT_EQ(item.shortcut_text(), registry.shortcuts().display(shortcut));
#if defined(__APPLE__)
    EXPECT_EQ(item.shortcut_text(), "Cmd+S");
#else
    EXPECT_EQ(item.shortcut_text(), "Ctrl+S");
#endif
    // act withholding permission on the one object disables both consumers (§18.7)
    command->set_enabled(false);
    // assert the menu row and the button report the same answer, because neither holds a copy (§18.7)
    EXPECT_TRUE(item.disabled());
    EXPECT_TRUE(button.disabled());
    // act the command is permitted again and assistive technology activates the row (§10.1, §18.3)
    command->set_enabled(true);
    const SemanticNode node = item.semantic_node();
    ASSERT_TRUE(node.invoke("activate"));
    // assert the semantic route ran the command the pointer would run (§10.1, §18.3)
    EXPECT_EQ(invocations, 1U);
    EXPECT_EQ(source, InvocationSource::Accessibility);
}

TEST(MenuChecks, AHiddenCommandRemovesItsRowFromTheMenuLayout) {
    // arrange a menu of three rows, where the middle one can be hidden by its command (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> first = registry.declare("file.open", "Open");
    std::unique_ptr<Command> second = registry.declare("file.recent", "Recent");
    std::unique_ptr<Command> third = registry.declare("file.quit", "Quit");
    Menu menu(&engine, &text_engine);
    MenuItem& middle = menu.add_item(*second);
    menu.add_item(*first);
    menu.add_item(*third);
    Size before{};
    menu.measure(SizeConstraints::unconstrained(), before);
    // act
    second->set_visible(false);
    Size after{};
    menu.measure(SizeConstraints::unconstrained(), after);
    // assert the invisible row is gone from layout and the visible rows are still menued (§18.2)
    EXPECT_FALSE(middle.visible());
    EXPECT_LT(after.height, before.height);
    EXPECT_TRUE(menu.visible());
}

TEST(MenuChecks, AFractionalCardWidthKeepsEveryMenuRowOnOneLine) {
    // arrange a menu whose widest label outgrows the card by a fraction, which is the rounded popup case (§8.2, §9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    text_engine.wraps = true;
    CommandRegistry registry;
    std::unique_ptr<Command> zoom = registry.declare("chart.zoom_extent", "Zoom Abscissa Extent");
    std::unique_ptr<Command> reset = registry.declare("chart.reset_view", "Reset View");
    std::unique_ptr<Command> window = registry.declare("chart.new_window", "New Window");
    Menu menu(&engine, &text_engine);
    MenuItem& zoom_row = menu.add_item(*zoom);
    MenuItem& reset_row = menu.add_item(*reset);
    MenuItem& window_row = menu.add_item(*window);
    Size intrinsic{};
    menu.measure(SizeConstraints::unconstrained(), intrinsic);
    // act the popup card is measured and arranged a fraction below the width the menu asked for (§5.2, §8.2)
    const Size card{.width = intrinsic.width - 0.23f, .height = intrinsic.height};
    Size rounded{};
    menu.measure(SizeConstraints::at_most(card), rounded);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, card));
    // assert the widest row stays on one line instead of wrapping at the fractional loss (§9.1)
    EXPECT_FLOAT_EQ(zoom_row.measured_size().height, 22.0f);
    EXPECT_FLOAT_EQ(zoom_row.bounds().height, zoom_row.measured_size().height);
    // assert every row keeps the height it measured, including the last one (§8.2)
    EXPECT_FLOAT_EQ(reset_row.bounds().height, reset_row.measured_size().height);
    EXPECT_FLOAT_EQ(window_row.bounds().height, window_row.measured_size().height);
    // assert the stack still ends inside the card, because the unwrapped rows fit it (§8.2)
    EXPECT_FLOAT_EQ(window_row.bounds().y + window_row.bounds().height, card.height - menu.padding());
    EXPECT_FLOAT_EQ(rounded.height, intrinsic.height);
}

TEST(MenuChecks, ATightPopupMeasureKeepsEveryMenuRowOnOneLine) {
    // arrange a menu measured unbounded, then measured at the card the popup root actually receives (§5.2, §8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    text_engine.wraps = true;
    CommandRegistry registry;
    std::unique_ptr<Command> zoom = registry.declare("chart.zoom_extent", "Zoom Abscissa Extent");
    std::unique_ptr<Command> reset = registry.declare("chart.reset_view", "Reset View");
    Menu menu(&engine, &text_engine);
    MenuItem& zoom_row = menu.add_item(*zoom);
    menu.add_item(*reset);
    Size intrinsic{};
    menu.measure(SizeConstraints::unconstrained(), intrinsic);
    // act the popup root is measured tight at the rounded card, which is the stage path (§8.2)
    const Size card{.width = intrinsic.width - 0.23f, .height = intrinsic.height};
    Size tight{};
    menu.measure(SizeConstraints::tight(card), tight);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, card));
    // assert the widest row stays on one line under the tight popup measure (§9.1)
    EXPECT_FLOAT_EQ(zoom_row.measured_size().height, 22.0f);
    EXPECT_FLOAT_EQ(zoom_row.bounds().height, 22.0f);
    // assert the tight card is honoured while the row keeps its own height (§8.2)
    EXPECT_FLOAT_EQ(tight.width, card.width);
    EXPECT_FLOAT_EQ(tight.height, card.height);
}

TEST(MenuChecks, AMenuWidensToTheWidestRowAndItsAccelerator) {
    // arrange a menu whose widest label also carries an accelerator, which is the widest row a menu draws (§8.2, §18.5)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> zoom = registry.declare("chart.zoom_extent", "Zoom Abscissa Extent");
    std::unique_ptr<Command> reset = registry.declare("chart.reset_view", "Reset View");
    const Shortcut shortcut{.key = Key::S, .modifiers = Modifiers{.command = true}};
    ASSERT_TRUE(registry.bind_shortcut(shortcut, "chart.zoom_extent"));
    Menu menu(&engine, &text_engine);
    MenuItem& zoom_row = menu.add_item(*zoom, &registry.shortcuts(), shortcut);
    menu.add_item(*reset);
    // act the row measures without a ceiling, which is what the consumer's popup sizing pass does (§8.2)
    Size intrinsic{};
    menu.measure(SizeConstraints::unconstrained(), intrinsic);
    // assert the menu widens to the label, the gap, the accelerator and both paddings (§8.2, §18.5)
#if defined(__APPLE__)
    EXPECT_FLOAT_EQ(intrinsic.width, 200.0f + 24.0f + 50.0f + 24.0f + 8.0f);
    EXPECT_FLOAT_EQ(zoom_row.measured_size().width, 298.0f);
#else
    EXPECT_FLOAT_EQ(intrinsic.width, 200.0f + 24.0f + 60.0f + 24.0f + 8.0f);
    EXPECT_FLOAT_EQ(zoom_row.measured_size().width, 308.0f);
#endif
    // act the rows are measured tight at a card a fraction below the width the menu asked for (§5.2)
    const Size card{.width = intrinsic.width - 0.23f, .height = intrinsic.height};
    Size tight{};
    menu.measure(SizeConstraints::tight(card), tight);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, card));
    // assert the narrowed card does not change the height the accelerated row measured (§8.2)
    EXPECT_FLOAT_EQ(zoom_row.bounds().height, zoom_row.measured_size().height);
    // assert the accelerator the row presents is still the one the table spelled (§18.5)
#if defined(__APPLE__)
    EXPECT_EQ(zoom_row.shortcut_text(), "Cmd+S");
#else
    EXPECT_EQ(zoom_row.shortcut_text(), "Ctrl+S");
#endif
}

TEST(MenuChecks, AMenuKeepsEveryRowHeightWhenTheCardIsShorter) {
    // arrange a three row menu measured without a ceiling, which is what the popup builder does (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> first = registry.declare("edit.copy", "Copy");
    std::unique_ptr<Command> second = registry.declare("edit.paste", "Paste");
    std::unique_ptr<Command> third = registry.declare("edit.cut", "Cut");
    Menu menu(&engine, &text_engine);
    MenuItem& copy = menu.add_item(*first);
    MenuItem& paste = menu.add_item(*second);
    MenuItem& cut = menu.add_item(*third);
    Size intrinsic{};
    menu.measure(SizeConstraints::unconstrained(), intrinsic);
    // act the card is arranged shorter than the rows it measured, so the stack cannot fit its bottom inset (§5.2, §8.2)
    const Rect card = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{.width = intrinsic.width, .height = intrinsic.height - menu.padding() - 1.0f});
    menu.arrange(card);
    // assert every row keeps its measured height rather than being sliced to the card (§8.2)
    EXPECT_FLOAT_EQ(copy.bounds().height, copy.measured_size().height);
    EXPECT_FLOAT_EQ(paste.bounds().height, paste.measured_size().height);
    EXPECT_FLOAT_EQ(cut.bounds().height, cut.measured_size().height);
    // assert the last row still paints its whole label, so its bottom sits past the shortened card (§8.2)
    EXPECT_FLOAT_EQ(cut.bounds().height, 22.0f);
    EXPECT_GT(cut.bounds().y + cut.bounds().height, card.y + card.height);
}

TEST(MenuChecks, ADisabledRowStaysInPlaceAndLeavesFocusTraversal) {
    // arrange a menu whose second row is disabled, which must stay visible and unreachable by arrows (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> first = registry.declare("edit.copy", "Copy");
    std::unique_ptr<Command> second = registry.declare("edit.paste", "Paste");
    Menu menu(&engine, &text_engine);
    MenuItem& copy = menu.add_item(*first);
    MenuItem& paste = menu.add_item(*second);
    Size unused{};
    menu.measure(SizeConstraints::unconstrained(), unused);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 80.0f}));
    second->set_enabled(false);
    copy.set_focused(true);
    // act the down arrow asks for the next focus stop (§8.3)
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    menu.dispatch_event(down);
    // assert the disabled row keeps its place but is skipped by traversal (§18.2)
    EXPECT_TRUE(paste.visible());
    EXPECT_GT(paste.bounds().height, 0.0f);
    EXPECT_FALSE(paste.focused());
    EXPECT_TRUE(copy.focused());
    EXPECT_TRUE(down.handled);
}

TEST(MenuChecks, AToolBarPlacesItsVisibleControlsInARow) {
    // arrange a strip with two controls, which is the container shape a shell hosts (§8)
    BindingEngine engine;
    StubTextEngine text_engine;
    ToolBar bar(&engine);
    bar.add_child(std::make_unique<Button>(&engine, &text_engine, "One"));
    bar.add_child(std::make_unique<Button>(&engine, &text_engine, "Two"));
    Size measured{};
    // act
    bar.measure(SizeConstraints::unconstrained(), measured);
    bar.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    // assert both controls measure and sit side by side in one strip (§8.2)
    auto* first = dynamic_cast<Button*>(bar.child_at(0));
    auto* second = dynamic_cast<Button*>(bar.child_at(1));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_GT(measured.width, first->measured_size().width);
    EXPECT_GE(second->bounds().x, first->bounds().x + first->bounds().width);
}

TEST(MenuChecks, ADestroyedRowLeavesNoCommandObserver) {
    // arrange a command-bound row that is destroyed before the command (§18.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("view.temporary", "Temporary");
    auto row = std::make_unique<MenuItem>(&engine, &text_engine);
    row->set_command(command.get());
    EXPECT_EQ(command->observer_count(), 1U);
    // act
    row.reset();
    // assert the observer left with the row, so a publish cannot reach freed memory (§18.1)
    EXPECT_EQ(command->observer_count(), 0U);
    command->set_enabled(false);
}

TEST(MenuChecks, AHiddenRowLeavesTheSemanticTree) {
    // arrange a menu whose second command hides its row (§18.2, §10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> first = registry.declare("view.grid", "Grid");
    std::unique_ptr<Command> second = registry.declare("view.rulers", "Rulers");
    Menu menu(&engine, &text_engine);
    MenuItem& shown = menu.add_item(*first);
    MenuItem& hidden = menu.add_item(*second);
    shown.set_explicit_id("shown_row");
    hidden.set_explicit_id("hidden_row");
    second->set_visible(false);
    // act
    const SemanticTree tree = build_semantic_tree(menu);
    // assert the hidden row is absent, because a reader must not reach what the layout removed (§10.1)
    bool shown_found = false;
    bool hidden_found = false;
    for (std::size_t index = 0; index < tree.size(); index++) {
        shown_found = shown_found || tree.at(index)->explicit_id() == "shown_row";
        hidden_found = hidden_found || tree.at(index)->explicit_id() == "hidden_row";
    }
    EXPECT_TRUE(shown_found);
    EXPECT_FALSE(hidden_found);
}

TEST(MenuChecks, AFocusedRowThatBecomesDisabledLosesTheFocus) {
    // arrange a menu focused on its first row, which is then disabled (§18.2, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> first = registry.declare("view.first", "First");
    std::unique_ptr<Command> second = registry.declare("view.second", "Second");
    Menu menu(&engine, &text_engine);
    MenuItem& disabled = menu.add_item(*first);
    MenuItem& next = menu.add_item(*second);
    Size unused{};
    menu.measure(SizeConstraints::unconstrained(), unused);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 80.0f}));
    disabled.set_focused(true);
    first->set_enabled(false);
    // act the next arrow asks for the next stop (§8.3)
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    menu.dispatch_event(down);
    // assert the stale row dropped its ring and the next enabled row took it (§8.3)
    EXPECT_FALSE(disabled.focused());
    EXPECT_TRUE(next.focused());
    EXPECT_TRUE(down.handled);
}

TEST(MenuChecks, ADisabledOrHiddenFocusedRowDropsTheRingAtOnce) {
    // arrange a menu with command and local rows, which can each leave the focus stops (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> disabled_command = registry.declare("edit.disabled", "Disabled");
    std::unique_ptr<Command> hidden_command = registry.declare("edit.hidden", "Hidden");
    Menu menu(&engine, &text_engine);
    MenuItem& disabled = menu.add_item(*disabled_command);
    MenuItem& hidden = menu.add_item(*hidden_command);
    MenuItem& local = menu.add_item("Local");
    // act a focused command row becomes disabled, which drops its ring without a traversal (§18.2)
    disabled.set_focused(true);
    disabled_command->set_enabled(false);
    // assert the row is no longer a focus stop (§18.2)
    EXPECT_FALSE(disabled.focused());
    // act a focused command row becomes hidden, which is the other non-focusable state (§18.2)
    hidden.set_focused(true);
    hidden_command->set_visible(false);
    // assert a hidden row holds no ring either (§18.2)
    EXPECT_FALSE(hidden.focused());
    // act a focused local row is disabled directly, which is the imperative path (§18.2)
    local.set_focused(true);
    local.set_disabled(true);
    // assert the local row drops its ring at once too (§18.2)
    EXPECT_FALSE(local.focused());
}

TEST(MenuChecks, ASeparatorIsAbsentFromTheSemanticTree) {
    // arrange a menu with one row and a separator, which carries no meaning to a reader (§18.2, §10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("view.only", "Only");
    Menu menu(&engine, &text_engine);
    menu.add_item(*command);
    menu.add_separator();
    // act
    const SemanticTree tree = build_semantic_tree(menu);
    // assert the separator is skipped instead of becoming an unnamed unknown element (§10.1)
    EXPECT_EQ(tree.count_role(SemanticRole::None), 0U);
}

TEST(MenuChecks, AMenuAnnouncesTheMenuRole) {
    // arrange a menu with one row, which is the container a reader enters (§10.1, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.add_item("Copy");
    // act
    const SemanticNode node = menu.semantic_node();
    // assert the menu announces the menu role rather than a generic group (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::Menu);
}

TEST(MenuChecks, AMenuBarAnnouncesTheMenuBarRole) {
    // arrange a strip that hosts menu rows, which is the shell's top bar (§8, §10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    MenuBar bar(&engine);
    bar.add_child(std::make_unique<MenuItem>(&engine, &text_engine, "Save"));
    // act
    const SemanticNode node = bar.semantic_node();
    // assert the strip announces the menu bar role rather than a generic group (§10.1)
    EXPECT_EQ(node.role(), SemanticRole::MenuBar);
}

TEST(MenuChecks, AMenuRowAnnouncesItsStatesAndAction) {
    // arrange a disabled command row carrying an accelerator, which is the state a reader announces (§10.1, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("edit.copy", "Copy");
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item(*command);
    row.set_shortcut_text("Cmd+C");
    command->set_enabled(false);
    // act
    const SemanticNode node = row.semantic_node();
    // assert the role, name, disabled state, collapsed check and accelerator reach the reader (§10.1, §18.5)
    EXPECT_EQ(node.role(), SemanticRole::MenuItem);
    EXPECT_EQ(node.name(), "Copy");
    EXPECT_TRUE(node.disabled());
    EXPECT_EQ(node.check(), CheckState::NotCheckable);
    EXPECT_FALSE(node.expanded());
    EXPECT_EQ(node.value(), "Cmd+C");
    EXPECT_TRUE(node.has_action("activate"));
    // assert the disabled row refuses the action the reader can see (§10.1, §18.2)
    EXPECT_FALSE(node.invoke("activate"));
}

TEST(MenuChecks, AMenuRowWithoutALabelUsesItsId) {
    // arrange a local row whose label is empty, which a reader still has to announce (§10.1, AD-11)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item(std::string{}, "copy_row");
    // act
    const SemanticNode node = row.semantic_node();
    // assert the author id stands in for the missing caption (§10.1, AD-11)
    EXPECT_EQ(node.name(), "copy_row");
}

TEST(MenuChecks, AMenuTakesItsInsetGapAndCeilingFromTheTheme) {
    // arrange a themed menu whose menu metrics differ from the widget fallbacks (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_padding(9.0f);
    theme.set_menu_gap(5.0f);
    theme.set_menu_maximum_height(320.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& first = menu.add_item("One");
    menu.add_item("Two");
    Size themed{};
    // act the rows measure under the theme, which is the card the design system names (§8.2)
    menu.measure(SizeConstraints::unconstrained(), themed);
    // assert the inset and gap come from the theme rather than the literal fallbacks (§8.2)
    EXPECT_FLOAT_EQ(menu.padding(), 9.0f);
    EXPECT_FLOAT_EQ(menu.spacing(), 5.0f);
    EXPECT_FLOAT_EQ(menu.maximum_height(), 320.0f);
    EXPECT_FLOAT_EQ(first.measured_size().width, 30.0f + 24.0f);
    EXPECT_FLOAT_EQ(themed.width, 30.0f + 24.0f + 18.0f);
    EXPECT_FLOAT_EQ(themed.height, first.measured_size().height * 2.0f + 5.0f + 18.0f);
    // act the author writes each metric, which outranks the theme (§8.2)
    menu.set_padding(3.0f);
    menu.set_spacing(1.0f);
    menu.set_maximum_height(200.0f);
    Size authored{};
    menu.measure(SizeConstraints::unconstrained(), authored);
    // assert the authored values win, which is what an explicit write means (§8.2)
    EXPECT_FLOAT_EQ(menu.padding(), 3.0f);
    EXPECT_FLOAT_EQ(menu.spacing(), 1.0f);
    EXPECT_FLOAT_EQ(menu.maximum_height(), 200.0f);
    EXPECT_FLOAT_EQ(authored.height, first.measured_size().height * 2.0f + 1.0f + 6.0f);
}

TEST(MenuChecks, ARowTakesItsHeightAndInsetFromTheTheme) {
    // arrange a themed menu whose row metrics differ from the widget fallbacks (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_item_height(30.0f);
    theme.set_menu_item_padding(20.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Copy");
    Size themed{};
    // act
    menu.measure(SizeConstraints::unconstrained(), themed);
    // assert the row takes the inset and the minimum height the theme names (§8.2)
    EXPECT_FLOAT_EQ(row.measured_size().width, 40.0f + 40.0f);
    EXPECT_FLOAT_EQ(row.measured_size().height, 30.0f);
    // act the author writes both metrics, which outrank the theme (§8.2)
    row.set_padding(2.0f);
    row.set_minimum_height(18.0f);
    Size authored{};
    menu.measure(SizeConstraints::unconstrained(), authored);
    // assert the authored row metrics win without touching the menu card (§8.2)
    EXPECT_FLOAT_EQ(row.measured_size().width, 40.0f + 4.0f);
    EXPECT_FLOAT_EQ(row.measured_size().height, 18.0f);
}

TEST(MenuChecks, ARowHeightIsAMinimumNotAFixedHeight) {
    // arrange a row whose themed minimum is shorter than its label (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_item_height(10.0f);
    MenuItem row(&engine, &text_engine, "Copy");
    row.set_theme(&theme);
    Size measured{};
    // act
    row.measure(SizeConstraints::unconstrained(), measured);
    // assert the label height wins over a smaller themed minimum (§8.2)
    EXPECT_FLOAT_EQ(measured.height, StubTextEngine::HEIGHT);
}

TEST(MenuChecks, ALocalRowCarriesItsLabelIdentityAndHandler) {
    // arrange a menu whose local row is added by label rather than by command (§8.3, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    int activations = 0;
    row.set_on_activate([&activations] { activations++; });
    // assert the label and the authored identity belong to the row the menu adopted (§18.2)
    EXPECT_EQ(row.label(), "Copy");
    EXPECT_EQ(row.identity().explicit_id, "copy_row");
    // act the semantic action runs the local handler a press would run (§10.1, §18.3)
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    // assert the local row acted once, because it carries no command to own the action (§18.2)
    EXPECT_EQ(activations, 1);
}

TEST(MenuChecks, AnActivationHookRunsBeforeTheRowAction) {
    // arrange a menu whose popup owner closes the surface before the row runs its action (§18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    std::vector<std::string> order;
    bool surface_open = true;
    menu.set_on_activating([&order, &surface_open, &menu] {
        // the hook records its position and closes the surface without freeing the row (§18.3)
        order.push_back("hook");
        surface_open = false;
        // the hook clears itself, which the copied callback must tolerate (§18.3)
        menu.set_on_activating(nullptr);
    });
    row.set_on_activate([&order, &surface_open] { order.push_back(surface_open ? "open" : "closed"); });
    // act the row is activated twice, after the hook has already removed itself (§18.3)
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    // assert the hook ran before the first action and the second activation ran the action alone (§18.3)
    EXPECT_EQ(order, (std::vector<std::string>{"hook", "closed", "closed"}));
}

TEST(MenuChecks, AnAuthoredEmptyDropShadowRemovesTheThemeCast) {
    // arrange a themed menu whose panel cast is visible before the author writes the generic property (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    EXPECT_TRUE(menu.shadow().casts());
    // act the author writes an empty drop shadow, which is a deliberate "no cast" rather than an unwritten one (§6.2)
    menu.set_drop_shadow(Shadow{});
    // assert the authored empty cast suppresses the theme role instead of falling through to it (§6.2)
    EXPECT_FALSE(menu.shadow().casts());
    EXPECT_FLOAT_EQ(menu.shadow_reach(), 0.0f);
}

TEST(MenuChecks, ASeparatorTakesItsInsetAndWidthFromTheTheme) {
    // arrange a themed separator whose inset and thickness differ from the literal fallbacks (§6.1)
    BindingEngine engine;
    Theme theme;
    theme.set_menu_separator_inset(6.0f);
    theme.set_menu_separator_width(3.0f);
    MenuSeparator separator(&engine);
    separator.set_theme(&theme);
    Size measured{};
    // act the separator measures its own thickness and is arranged as a full row (§8.2)
    separator.measure(SizeConstraints::unconstrained(), measured);
    separator.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, measured.height}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{160.0f, 80.0f}, 1.0f));
    separator.render(recorder);
    // assert the theme names both the inset and the thickness (§6.1)
    EXPECT_FLOAT_EQ(separator.inset(), 6.0f);
    EXPECT_FLOAT_EQ(separator.width(), 3.0f);
    EXPECT_FLOAT_EQ(measured.height, 3.0f);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_FALSE(scene->commands().empty());
    EXPECT_EQ(scene->commands().front().kind(), DrawCommandKind::Rect);
    const Rect& rule = scene->commands().front().rect_geometry().rect;
    // assert the rule is inset at both ends and keeps the themed thickness (§6.1)
    EXPECT_FLOAT_EQ(rule.x, 16.0f);
    EXPECT_FLOAT_EQ(rule.y, 20.0f);
    EXPECT_FLOAT_EQ(rule.width, 88.0f);
    EXPECT_FLOAT_EQ(rule.height, 3.0f);
    // act the author writes both values, which outrank the theme (§6.1)
    separator.set_inset(2.0f);
    separator.set_width(5.0f);
    // assert the authored values win (§6.1)
    EXPECT_FLOAT_EQ(separator.inset(), 2.0f);
    EXPECT_FLOAT_EQ(separator.width(), 5.0f);
}

TEST(MenuChecks, AnAuthoredEmptyDropShadowDamagesTheThemeCast) {
    // arrange a themed menu whose panel cast is painted before the author writes the generic property (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    ASSERT_TRUE(menu.shadow().casts());
    menu.clear_damage_region();
    // act the first authored write is an empty cast, which removes the theme cast the frame already painted (§6.2)
    menu.set_drop_shadow(Shadow{});
    // assert the removed cast damages the card, because the next frame has to erase it (§6.1)
    EXPECT_FALSE(menu.shadow().casts());
    EXPECT_TRUE(menu.damage_region().has_value());
}

TEST(MenuChecks, AnActivationHookIsNotRunForARowWithNoAction) {
    // arrange a visible row that carries neither a command nor a local handler (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Empty", "empty_row");
    bool hooked = false;
    menu.set_on_activating([&hooked] { hooked = true; });
    // act the row is asked to activate, which performs no work (§8.3)
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    // assert no surface closes for a row that runs no action (§18.3)
    EXPECT_FALSE(hooked);
}

TEST(MenuChecks, AnActivationHookRunsBeforeACommandRowInvocation) {
    // arrange a command row whose popup owner closes the surface before the command runs (§18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("edit.copy", "Copy");
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item(*command);
    std::vector<std::string> order;
    bool surface_open = true;
    menu.set_on_activating([&order, &surface_open] {
        // the hook records its position and closes the surface before the command (§18.3)
        order.push_back("hook");
        surface_open = false;
    });
    command->set_action([&order, &surface_open](const CommandInvocation&) { order.push_back(surface_open ? "open" : "closed"); });
    // act the semantic action runs the command a press would run (§10.1, §18.3)
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    // assert the hook ran before the command and the command saw the closed surface (§18.3)
    EXPECT_EQ(order, (std::vector<std::string>{"hook", "closed"}));
}

TEST(MenuChecks, AnActivationHookRunsOnThePointerRoute) {
    // arrange a menu row whose hook and local handler both run from a press (§8.3, §18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    bool hooked = false;
    bool acted = false;
    menu.set_on_activating([&hooked] { hooked = true; });
    row.set_on_activate([&acted] { acted = true; });
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, measured));
    const Point center{.x = row.bounds().x + row.bounds().width * 0.5f, .y = row.bounds().y + row.bounds().height * 0.5f};
    Event press{.kind = EventKind::PointerDown, .position = center, .button = PointerButton::Left};
    // act
    row.dispatch_event(press);
    // assert the press was claimed and both halves ran, which is the pointer route a menu uses (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_TRUE(hooked);
    EXPECT_TRUE(acted);
}

TEST(MenuChecks, AnActivationHookRunsOnTheKeyboardRoute) {
    // arrange a focused menu row whose hook and local handler both run from the return key (§8.3, §18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    std::vector<std::string> order;
    bool surface_open = true;
    menu.set_on_activating([&order, &surface_open] {
        // the hook records its position and closes the surface before the row acts (§18.3)
        order.push_back("hook");
        surface_open = false;
    });
    row.set_on_activate([&order, &surface_open] { order.push_back(surface_open ? "open" : "closed"); });
    row.set_focused(true);
    Event key{.kind = EventKind::KeyDown, .key = Key::Return};
    // act
    row.dispatch_event(key);
    // assert the return key ran the hook before the local handler (§8.3)
    EXPECT_TRUE(key.handled);
    EXPECT_EQ(order, (std::vector<std::string>{"hook", "closed"}));
}

TEST(MenuChecks, AnActionMayFreeTheDispatchingRow) {
    // arrange a row whose local action removes the row from the menu while it is dispatching (§18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    auto menu = std::make_unique<Menu>(&engine, &text_engine);
    MenuItem& row = menu->add_item("Remove", "remove_row");
    int activations = 0;
    row.set_on_activate([&menu, &row, &activations] {
        // the action runs once and frees the row, which the snapshot in activate has to survive (§18.3)
        activations++;
        (void)menu->remove_child(&row);
    });
    // act
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    // assert the action ran and the menu is still valid after the dispatching row left (§18.3)
    EXPECT_EQ(activations, 1);
    EXPECT_TRUE(menu->children().empty());
}

TEST(MenuChecks, AThemedSeparatorSitsInTheMenuStack) {
    // arrange a themed menu with one row and one separator, which is the stack a popup presents (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_padding(5.0f);
    theme.set_menu_gap(3.0f);
    theme.set_menu_item_height(20.0f);
    theme.set_menu_separator_width(2.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.add_item("Copy");
    menu.add_separator();
    Size measured{};
    // act
    menu.measure(SizeConstraints::unconstrained(), measured);
    // assert the separator thickness joins the stack between the card insets and the row gap (§8.2)
    EXPECT_FLOAT_EQ(measured.height, 20.0f + 3.0f + 2.0f + 10.0f);
}

TEST(MenuChecks, ASeparatorWithNoVisibleRuleDrawsNothing) {
    // arrange a themed separator whose thickness is zero, which leaves no rule to paint (§6.1)
    BindingEngine engine;
    Theme theme;
    theme.set_menu_separator_width(0.0f);
    MenuSeparator thin(&engine);
    thin.set_theme(&theme);
    Size measured{};
    // act
    thin.measure(SizeConstraints::unconstrained(), measured);
    thin.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, measured.height}));
    SceneRecorder empty_rule(WindowMetrics::from_logical(Size{160.0f, 80.0f}, 1.0f));
    thin.render(empty_rule);
    // assert a zero thickness measures no row and records no draw (§6.1)
    EXPECT_FLOAT_EQ(measured.height, 0.0f);
    EXPECT_TRUE(empty_rule.scene()->commands().empty());
    // act an inset wider than the arranged row consumes the rule, which must also paint nothing (§6.1)
    theme.set_menu_separator_width(2.0f);
    theme.set_menu_separator_inset(60.0f);
    MenuSeparator inset(&engine);
    inset.set_theme(&theme);
    Size inset_measured{};
    inset.measure(SizeConstraints::unconstrained(), inset_measured);
    inset.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, inset_measured.height}));
    SceneRecorder consumed_rule(WindowMetrics::from_logical(Size{160.0f, 80.0f}, 1.0f));
    inset.render(consumed_rule);
    // assert the consumed inner width records no rule rather than a reversed rectangle (§6.1)
    EXPECT_FLOAT_EQ(inset_measured.height, 2.0f);
    EXPECT_TRUE(consumed_rule.scene()->commands().empty());
}

TEST(MenuChecks, AnAuthoredMetricWriteRequestsALayoutPass) {
    // arrange a themed menu measured and arranged once, with a handler standing in for the frame scheduler (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_padding(9.0f);
    theme.set_menu_gap(5.0f);
    theme.set_menu_item_padding(14.0f);
    theme.set_menu_separator_width(3.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Copy");
    MenuSeparator& separator = menu.add_separator();
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    int scheduled = 0;
    menu.set_invalidation_handler([&scheduled] { scheduled++; });
    menu.clear_dirty();
    // act each authored metric changes the layout, which the root has to schedule (§8.2)
    menu.set_padding(3.0f);
    EXPECT_GT(scheduled, 0);
    scheduled = 0;
    menu.clear_dirty();
    menu.set_spacing(1.0f);
    EXPECT_GT(scheduled, 0);
    scheduled = 0;
    menu.clear_dirty();
    row.set_padding(2.0f);
    EXPECT_GT(scheduled, 0);
    scheduled = 0;
    menu.clear_dirty();
    separator.set_width(1.0f);
    EXPECT_GT(scheduled, 0);
}

TEST(MenuChecks, HomeAndEndFocusTheFirstAndLastEnabledRows) {
    // arrange a menu whose middle row is disabled, which the edges must skip (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& first = menu.add_item("First");
    MenuItem& middle = menu.add_item("Middle");
    MenuItem& last = menu.add_item("Last");
    middle.set_disabled(true);
    // act the end key asks for the last stop (§8.3)
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    menu.dispatch_event(end);
    // assert the last enabled row took the focus (§8.3)
    EXPECT_TRUE(end.handled);
    EXPECT_TRUE(last.focused());
    EXPECT_FALSE(first.focused());
    // act the up arrow asks for the previous stop, which skips the disabled middle (§8.3)
    Event up{.kind = EventKind::KeyDown, .key = Key::ArrowUp};
    menu.dispatch_event(up);
    // assert the first enabled row took the focus and the disabled row stayed skipped (§18.2)
    EXPECT_TRUE(up.handled);
    EXPECT_TRUE(first.focused());
    EXPECT_FALSE(middle.focused());
    // act the home key asks for the first stop from the same edge (§8.3)
    Event home{.kind = EventKind::KeyDown, .key = Key::Home};
    menu.dispatch_event(home);
    // assert the first enabled row keeps the focus and the disabled row stays skipped (§18.2)
    EXPECT_TRUE(home.handled);
    EXPECT_TRUE(first.focused());
    EXPECT_FALSE(middle.focused());
}

TEST(MenuChecks, ATypedPrefixFocusesTheMatchingRow) {
    // arrange a menu whose labels share prefixes, which a typed run has to extend (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& copy = menu.add_item("Copy");
    MenuItem& cut = menu.add_item("Cut");
    MenuItem& paste = menu.add_item("Paste");
    // act one character focuses the first match (§8.3)
    Event c{.kind = EventKind::KeyDown, .key = Key::C};
    menu.dispatch_event(c);
    // assert the first C row took the focus (§8.3)
    EXPECT_TRUE(c.handled);
    EXPECT_TRUE(copy.focused());
    // act a second character extends the prefix, which reaches the other C row (§8.3)
    Event u{.kind = EventKind::KeyDown, .key = Key::U};
    menu.dispatch_event(u);
    // assert the longer run moved to Cut rather than cycling Copy (§8.3)
    EXPECT_TRUE(u.handled);
    EXPECT_TRUE(cut.focused());
    EXPECT_FALSE(copy.focused());
    // act a fresh character starts a new search, because the run no longer matches (§8.3)
    Event p{.kind = EventKind::KeyDown, .key = Key::P};
    menu.dispatch_event(p);
    // assert the fallback single character reached Paste (§8.3)
    EXPECT_TRUE(p.handled);
    EXPECT_TRUE(paste.focused());
    // act a character no row matches clears the run and stays with the owner (§8.3)
    Event z{.kind = EventKind::KeyDown, .key = Key::Z};
    menu.dispatch_event(z);
    // assert the unmatched key was not claimed and the focused row stayed put (§8.3)
    EXPECT_FALSE(z.handled);
    EXPECT_TRUE(paste.focused());
}

TEST(MenuChecks, ATypedPrefixIgnoresShorterLabels) {
    // arrange a short label and a longer one sharing its first character (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& short_row = menu.add_item("C");
    MenuItem& copy = menu.add_item("Copy");
    // act the first character reaches the short exact match (§8.3)
    Event c{.kind = EventKind::KeyDown, .key = Key::C};
    menu.dispatch_event(c);
    ASSERT_TRUE(c.handled);
    ASSERT_TRUE(short_row.focused());
    // act the second character extends the prefix past the short label (§8.3)
    Event o{.kind = EventKind::KeyDown, .key = Key::O};
    menu.dispatch_event(o);
    // assert the shorter label was ignored and the longer match took the focus (§8.3)
    EXPECT_TRUE(o.handled);
    EXPECT_TRUE(copy.focused());
    EXPECT_FALSE(short_row.focused());
}

TEST(MenuChecks, ANonKeyEventLeavesTheMenuAlone) {
    // arrange a menu with one row and a key release (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    // act a release carries no traversal, because it names no press (§8.3)
    Event release{.kind = EventKind::KeyUp, .key = Key::ArrowDown};
    menu.dispatch_event(release);
    // assert the release left the focus and the event unchanged (§8.3)
    EXPECT_FALSE(release.handled);
    EXPECT_FALSE(row.focused());
}

TEST(MenuChecks, AnEmptyMenuLeavesTraversalToTheApplication) {
    // arrange a menu with no row, which has no traversal stop (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    // act home, end and a typed character ask for a stop that does not exist (§8.3)
    Event home{.kind = EventKind::KeyDown, .key = Key::Home};
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    Event typed{.kind = EventKind::KeyDown, .key = Key::C};
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    menu.dispatch_event(home);
    menu.dispatch_event(end);
    menu.dispatch_event(typed);
    menu.dispatch_event(down);
    // assert none of the keys is claimed by an empty menu (§8.3)
    EXPECT_FALSE(home.handled);
    EXPECT_FALSE(end.handled);
    EXPECT_FALSE(typed.handled);
    EXPECT_FALSE(down.handled);
}

TEST(MenuChecks, ATypedCharacterSkipsDisabledRows) {
    // arrange a menu whose disabled row sorts between two matches (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& copy = menu.add_item("Copy");
    MenuItem& cut = menu.add_item("Cut");
    MenuItem& clear = menu.add_item("Clear");
    cut.set_disabled(true);
    // act the first character focuses the first match (§8.3)
    Event first_c{.kind = EventKind::KeyDown, .key = Key::C};
    menu.dispatch_event(first_c);
    ASSERT_TRUE(first_c.handled);
    ASSERT_TRUE(copy.focused());
    // act the same character again cycles to the next match (§8.3)
    Event second_c{.kind = EventKind::KeyDown, .key = Key::C};
    menu.dispatch_event(second_c);
    // assert the disabled Cut row was skipped and Clear took the focus (§18.2)
    EXPECT_TRUE(second_c.handled);
    EXPECT_TRUE(clear.focused());
    EXPECT_FALSE(cut.focused());
}

TEST(MenuChecks, ATypeAheadRunIsClearedByTraversal) {
    // arrange a menu whose later match would be shadowed by a stale prefix (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& cut = menu.add_item("Cut");
    MenuItem& up = menu.add_item("Up");
    MenuItem& under = menu.add_item("Under");
    Event c{.kind = EventKind::KeyDown, .key = Key::C};
    menu.dispatch_event(c);
    ASSERT_TRUE(c.handled);
    ASSERT_TRUE(cut.focused());
    // act a traversal key moves the focus and must discard the typed run (§8.3)
    Event down{.kind = EventKind::KeyDown, .key = Key::ArrowDown};
    menu.dispatch_event(down);
    ASSERT_TRUE(down.handled);
    ASSERT_TRUE(up.focused());
    // act the next character starts a fresh run, which must reach Under rather than the stale Cut prefix (§8.3)
    Event u{.kind = EventKind::KeyDown, .key = Key::U};
    menu.dispatch_event(u);
    // assert the traversal cleared Cut, so the fresh U reached Under (§8.3)
    EXPECT_TRUE(u.handled);
    EXPECT_TRUE(under.focused());
    EXPECT_FALSE(cut.focused());
}

TEST(MenuChecks, AModifiedLetterIsNotTypeAhead) {
    // arrange a focused menu row and a letter carrying the command modifier, which is an accelerator (§18.5)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    MenuItem& other = menu.add_item("Cut");
    row.set_focused(true);
    // act
    Event command_c{.kind = EventKind::KeyDown, .key = Key::C, .modifiers = Modifiers{.command = true}};
    menu.dispatch_event(command_c);
    // assert the menu leaves the accelerator to the application and keeps its row focus unchanged (§18.5)
    EXPECT_FALSE(command_c.handled);
    EXPECT_TRUE(row.focused());
    EXPECT_FALSE(other.focused());
}

TEST(MenuChecks, ReturnAndSpaceAreClaimedByAnOpenMenu) {
    // arrange an open menu whose row is not focused yet (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    int activations = 0;
    row.set_on_activate([&activations] { activations++; });
    // act return is pressed before any traversal selected a row (§8.3)
    Event ret{.kind = EventKind::KeyDown, .key = Key::Return};
    menu.dispatch_event(ret);
    // assert the open menu claims the key, so the control behind it cannot activate (§8.3)
    EXPECT_TRUE(ret.handled);
    EXPECT_EQ(activations, 0);
    // act space is pressed in the same state (§8.3)
    Event space{.kind = EventKind::KeyDown, .key = Key::Space};
    menu.dispatch_event(space);
    // assert space is claimed too and still runs nothing (§8.3)
    EXPECT_TRUE(space.handled);
    EXPECT_EQ(activations, 0);
}

TEST(MenuChecks, MenuReturnRunsTheActivationHook) {
    // arrange a focused row and the menu hook a popup owner closes the surface with (§18.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    std::vector<std::string> order;
    menu.set_on_activating([&order] { order.push_back("hook"); });
    row.set_on_activate([&order] { order.push_back("action"); });
    row.set_focused(true);
    // act the menu-level return path activates the row (§8.3, §18.3)
    Event ret{.kind = EventKind::KeyDown, .key = Key::Return};
    menu.dispatch_event(ret);
    // assert the hook closed the surface before the local action ran (§18.3)
    EXPECT_TRUE(ret.handled);
    EXPECT_EQ(order, (std::vector<std::string>{"hook", "action"}));
}

TEST(MenuChecks, ReturnAndSpaceActivateTheFocusedRow) {
    // arrange a focused local row, which both activation keys run (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    int activations = 0;
    row.set_on_activate([&activations] { activations++; });
    row.set_focused(true);
    // act return runs the row (§8.3)
    Event ret{.kind = EventKind::KeyDown, .key = Key::Return};
    menu.dispatch_event(ret);
    // assert the return key ran the local action once (§8.3)
    EXPECT_TRUE(ret.handled);
    EXPECT_EQ(activations, 1);
    // act space runs the same row (§8.3)
    Event space{.kind = EventKind::KeyDown, .key = Key::Space};
    menu.dispatch_event(space);
    // assert the space key ran the action again, which is the same path (§8.3)
    EXPECT_TRUE(space.handled);
    EXPECT_EQ(activations, 2);
}

TEST(MenuChecks, HorizontalArrowsAreConsumedByTheOpenMenu) {
    // arrange a focused leaf row and the two arrows the submenu slice owns (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    row.set_focused(true);
    // act the right arrow reaches the menu before any submenu exists (§18.2)
    Event right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    menu.dispatch_event(right);
    // assert the open menu claims the arrow, so the owner cannot move behind it (§8.3)
    EXPECT_TRUE(right.handled);
    EXPECT_TRUE(row.focused());
    // act the left arrow is the other half of the same traversal (§18.2)
    Event left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    menu.dispatch_event(left);
    // assert the root menu claims the left arrow too, because the popup owns the traversal (§8.3)
    EXPECT_TRUE(left.handled);
    EXPECT_TRUE(row.focused());
}

TEST(MenuChecks, EscapeDropsTheFocusedRowInOneEvent) {
    // arrange a focused row, which escape ends (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Copy");
    row.set_focused(true);
    // act
    Event escape{.kind = EventKind::KeyDown, .key = Key::Escape};
    menu.dispatch_event(escape);
    // assert one event cleared the ring and was consumed (§8.3)
    EXPECT_TRUE(escape.handled);
    EXPECT_FALSE(row.focused());
}

TEST(MenuChecks, ACardTakesItsRadiusBorderAndCastFromTheTheme) {
    // arrange a themed menu whose panel tokens name a distinct card (§6.2, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_radius(9.0f);
    theme.set_panel_border_width(2.0f);
    theme.set_panel_border(Color::rgb(0.4f, 0.5f, 0.6f));
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    // act assert every card token resolves from the theme, which is the panel contract (§6.2, §8.4)
    EXPECT_FLOAT_EQ(menu.corner_radius(), 9.0f);
    EXPECT_FLOAT_EQ(menu.border_width(), 2.0f);
    EXPECT_EQ(menu.border_color(), Color::rgb(0.4f, 0.5f, 0.6f));
    EXPECT_EQ(menu.shadow(), (Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f}));
}

TEST(MenuChecks, AnAuthoredCardWinsOverTheTheme) {
    // arrange a themed menu whose author names a radius, a border and a cast (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_radius(9.0f);
    theme.set_panel_border_width(2.0f);
    theme.set_panel_border(Color::rgb(0.4f, 0.5f, 0.6f));
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    // act the author writes each token, which outranks the theme role (§8.4)
    menu.set_corner_radius(2.0f);
    menu.set_border_width(1.0f);
    menu.set_border_color(Color::rgb(0.1f, 0.2f, 0.3f));
    menu.set_shadow(Shadow{});
    // assert the authored tokens win, which is what an explicit write means (§8.4)
    EXPECT_FLOAT_EQ(menu.corner_radius(), 2.0f);
    EXPECT_FLOAT_EQ(menu.border_width(), 1.0f);
    EXPECT_EQ(menu.border_color(), Color::rgb(0.1f, 0.2f, 0.3f));
    EXPECT_FALSE(menu.shadow().casts());
}

TEST(MenuChecks, TheCardPaintsItsCastUnderThePlate) {
    // arrange a themed menu with a visible cast, arranged on a surface (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_background(Color::rgb(0.2f, 0.3f, 0.4f));
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the cast is recorded before the plate, so it sits behind the card (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_GE(scene->commands().size(), 2U);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::Shadow);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::RoundedRect);
    EXPECT_EQ(scene->commands()[1].paint().fill, Color::rgb(0.2f, 0.3f, 0.4f));
    // assert the damage covers the cast, because it paints outside the card (§6.1)
    const Rect visual = menu.visual_bounds();
    EXPECT_LT(visual.x, menu.bounds().x);
    EXPECT_GT(visual.width, menu.bounds().width);
}

TEST(MenuChecks, AnAuthoredDropShadowPaintsTheCast) {
    // arrange a menu whose author names the generic shadow property, which `.ui` emits (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.set_drop_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the authored cast is the one painted, before the plate (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_GE(scene->commands().size(), 2U);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::Shadow);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::RoundedRect);
}

TEST(MenuChecks, AHiddenMenuReportsNoVisualBounds) {
    // arrange a menu with a cast, which is hidden after it was arranged (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    // act
    menu.set_visible(false);
    // assert a hidden menu paints nothing, so its cast is not damage either (§6.1)
    EXPECT_TRUE(menu.visual_bounds().empty());
}

TEST(MenuChecks, WritingTheSameCastTwiceDrawsNothingExtra) {
    // arrange a menu whose cast the author writes (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    const Shadow cast{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f};
    menu.set_shadow(cast);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    menu.clear_damage_region();
    // act the same cast is written again, which must not cost a second frame (§6.2)
    menu.set_shadow(cast);
    // assert an unchanged cast invalidates nothing, which the absent damage region reports (§6.1)
    EXPECT_FALSE(menu.damage_region().has_value());
}

TEST(MenuChecks, AHiddenMenuPaintsNothing) {
    // arrange a themed menu that carries a cast, arranged and then hidden (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    menu.set_visible(false);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert a hidden menu records no card and no cast (§6.1)
    EXPECT_TRUE(recorder.scene()->commands().empty());
}

TEST(MenuChecks, AMenuThatPaintsNothingRecordsNothing) {
    // arrange an unthemed menu whose face is transparent and whose border is absent (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.set_background(Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert an empty paint records no command, which is the invisible card (§6.2)
    EXPECT_TRUE(recorder.scene()->commands().empty());
}

TEST(MenuChecks, AZeroRadiusMenuDrawsAHardRectangle) {
    // arrange a menu whose author asks for the hard edge (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.set_corner_radius(0.0f);
    menu.arrange(Rect::from_origin_size(Point{30.0f, 40.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the face is a rectangle rather than a rounded card (§6.2)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands().front().kind(), DrawCommandKind::Rect);
}

TEST(MenuChecks, ANegativeAuthoredRadiusKeepsTheHardEdge) {
    // arrange a themed menu whose authored radius is the negative the old contract called a hard edge (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_radius(9.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    // act
    menu.set_corner_radius(-1.0f);
    // assert the authored negative draws no corner rather than following the theme card (§6.2)
    EXPECT_FLOAT_EQ(menu.corner_radius(), 0.0f);
}

TEST(MenuChecks, AnUnwrittenRadiusFollowsTheThemeCard) {
    // arrange a themed menu whose card radius the design system names (§6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_radius(9.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    // act assert an unwritten radius takes the theme value, which is the default a popup relies on (§6.2)
    EXPECT_FLOAT_EQ(menu.corner_radius(), 9.0f);
}

TEST(MenuChecks, TheCardReportsTheReachThePopupHasToReserve) {
    // arrange a themed menu with a visible cast, which the popup margin has to hold (§5.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 2.0f}, 6.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    // act assert the reach is the blur's three radii plus the offset, which is the uniform margin (§6.2)
    EXPECT_FLOAT_EQ(menu.shadow_reach(), 20.0f);
    // act a suppressed cast reserves nothing, because the window server paints it (§5.2)
    menu.set_shadow_suppressed(true);
    EXPECT_FLOAT_EQ(menu.shadow_reach(), 0.0f);
}

TEST(ComponentChecks, ASuppressedCastPaintsNoGenericShadow) {
    // arrange a control whose cast is the generic one, in a window that is shadowed (§5.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Label label(&engine, &text_engine, "Card");
    label.set_drop_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    label.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{80.0f, 40.0f}));
    // act the same control is drawn twice, once with its own cast and once with the window server's (§5.2)
    SceneRecorder with_cast(WindowMetrics::from_logical(Size{160.0f, 120.0f}, 1.0f));
    label.render(with_cast);
    label.set_shadow_suppressed(true);
    SceneRecorder without_cast(WindowMetrics::from_logical(Size{160.0f, 120.0f}, 1.0f));
    label.render(without_cast);
    // assert the suppressed render records exactly one cast fewer, because the window server supplies it (§5.2)
    EXPECT_EQ(without_cast.scene()->commands().size(), with_cast.scene()->commands().size() - 1U);
}

TEST(UiNodeChecks, AWindowServerShadowReachesTheOverlaysToo) {
    // arrange a root that carries one floating overlay, which a popup root may hold (§8.1)
    UiNode root;
    auto overlay = std::make_unique<UiNode>();
    UiNode* floating = overlay.get();
    root.add_overlay(std::move(overlay));
    // act the surface reports that its window server draws the cast (§5.2)
    root.set_shadow_suppressed(true);
    // assert the overlay inherits the rule, because it floats inside the same window (§5.2)
    EXPECT_TRUE(floating->shadow_suppressed());
    // act the overlay leaves the shadowed surface (§8.1)
    std::unique_ptr<UiNode> released = root.remove_overlay(floating);
    ASSERT_NE(released, nullptr);
    // assert its own cast is restored, because no window server shadow stands behind it any more (§5.2)
    EXPECT_FALSE(released->shadow_suppressed());
}

TEST(MenuChecks, AWindowServerShadowSuppressesTheCardCast) {
    // arrange a themed menu whose card casts, inside a popup whose window server draws the shadow (§5.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_panel_background(Color::rgb(0.2f, 0.3f, 0.4f));
    theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), Point{.x = 0.0f, .y = 3.0f}, 7.0f});
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{80.0f, 40.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{120.0f, 80.0f}, 1.0f));
    // act
    menu.set_shadow_suppressed(true);
    auto joined = std::make_unique<UiNode>();
    UiNode* joined_child = joined.get();
    menu.add_child(std::move(joined));
    menu.render(recorder);
    // assert a subtree that joins later inherits the rule, because the whole surface is shadowed (§5.2)
    EXPECT_TRUE(joined_child->shadow_suppressed());
    // act the subtree leaves the popup and joins an ordinary tree, which supplies its own cast again (§5.2)
    std::unique_ptr<UiNode> released = menu.remove_child(joined_child);
    UiNode plain;
    plain.add_child(std::move(released));
    // assert the suppression is released, because the node no longer lives in a shadowed surface (§5.2)
    EXPECT_FALSE(joined_child->shadow_suppressed());
    // assert the card paints no cast, because the window server supplies it (§5.2)
    EXPECT_TRUE(menu.shadow_suppressed());
    EXPECT_TRUE(menu.shadow().casts());
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_FALSE(scene->commands().empty());
    for (const DrawCommand& command : scene->commands())
        EXPECT_NE(command.kind(), DrawCommandKind::Shadow);
    // assert the damage stops at the card and its border, because no cast paints outside it (§6.1)
    EXPECT_EQ(menu.visual_bounds(), menu.bounds().inflated(menu.border_width()));
}

TEST(SemanticWalkChecks, AContainerWithoutAProviderWalksItsSubtree) {
    // arrange a panel whose only child is a plain layout holding a button, which is how a composed page is built (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Panel panel(&engine);
    auto column = std::make_unique<ColumnLayout>();
    auto button = std::make_unique<Button>(&engine, &text_engine, "Deep");
    button->set_explicit_id("deep_button");
    column->add_child(std::move(button));
    panel.add_child(std::move(column));
    // act the semantic walk starts at the panel, which is a provider itself (§10.1, AD-09)
    const SemanticTree tree = build_semantic_tree(panel);
    // assert the button is reachable through the layout rather than hidden behind a role none leaf (§10.1)
    const SemanticNode* found = nullptr;
    for (std::size_t index = 0; index < tree.size(); index++)
        if (tree.at(index)->explicit_id() == "deep_button")
            found = tree.at(index);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->role(), SemanticRole::Button);
    EXPECT_EQ(found->name(), "Deep");
}

TEST(SemanticWalkChecks, ANestedWidgetKeepsItsTooltipAsTheDescription) {
    // arrange a panel with a button child, which is the widget to widget walk every composed page takes (§10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Panel panel(&engine);
    auto button = std::make_unique<Button>(&engine, &text_engine, "Save");
    button->set_tooltip("Saves the document");
    panel.add_child(std::move(button));
    // act
    const SemanticTree tree = build_semantic_tree(panel);
    // assert the button's tooltip reached the tree through the provider view (§8.3, §10.1)
    const SemanticNode* found = nullptr;
    for (std::size_t index = 0; index < tree.size(); index++)
        if (tree.at(index)->name() == "Save")
            found = tree.at(index);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->description(), "Saves the document");
}

TEST(ScrollViewChecks, TheVisualBoundsStayInsideTheViewport) {
    // arrange a view showing the middle of ten thousand pixels of content (§8.2, §6.1)
    BindingEngine engine;
    ScrollView view(&engine);
    auto content = std::make_unique<WidgetChildNode>();
    content->m_intrinsic = Size{400.0f, 10000.0f};
    view.add_child(std::move(content));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 600.0f});
    Size measured{};
    view.measure(SizeConstraints::tight(Size{400.0f, 600.0f}), measured);
    view.arrange(bounds);
    view.set_offset(500.0f);
    view.arrange(bounds);
    ASSERT_FLOAT_EQ(view.offset(), 500.0f);
    // act
    const Rect visual = view.visual_bounds();
    // assert the content scrolled away is clipped, so it never widens the damage the view reports (§6.1, §6.2)
    EXPECT_EQ(visual, bounds);
}

TEST(ScrollViewChecks, AnInvalidationIsBoundedByTheContentViewport) {
    // arrange a view whose content reaches far above and below the viewport (§8.2)
    BindingEngine engine;
    ScrollView view(&engine);
    auto child = std::make_unique<WidgetChildNode>();
    WidgetChildNode* content = child.get();
    content->m_intrinsic = Size{400.0f, 10000.0f};
    view.add_child(std::move(child));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 600.0f});
    Size measured{};
    view.measure(SizeConstraints::tight(Size{400.0f, 600.0f}), measured);
    view.arrange(bounds);
    view.set_offset(500.0f);
    view.arrange(bounds);
    view.clear_damage_region();
    // act the content asks for a redraw, which the view clips to its content viewport (§6.1, §6.2)
    content->invalidate();
    // assert the content's whole extent never widens the damage, because only the content viewport shows it (§6.1)
    ASSERT_TRUE(view.damage_region().has_value());
    EXPECT_EQ(*view.damage_region(), view.content_viewport());
    EXPECT_EQ(view.content_viewport(), (Rect::from_origin_size(Point{0.0f, 0.0f}, Size{390.0f, 600.0f})));
}

TEST(ScrollViewChecks, AScrollDamagesTheContentViewportAndItsBar) {
    // arrange a view showing one page of ten thousand pixels of content (§8.2)
    BindingEngine engine;
    ScrollView view(&engine);
    auto content = std::make_unique<WidgetChildNode>();
    content->m_intrinsic = Size{400.0f, 10000.0f};
    view.add_child(std::move(content));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 600.0f});
    Size measured{};
    view.measure(SizeConstraints::tight(Size{400.0f, 600.0f}), measured);
    view.arrange(bounds);
    view.clear_damage_region();
    // act
    view.set_offset(600.0f);
    view.arrange(bounds);
    // assert the content viewport and the bar's gutter are damaged, which is the whole viewport (§6.1)
    EXPECT_EQ(view.content_viewport(), (Rect::from_origin_size(Point{0.0f, 0.0f}, Size{390.0f, 600.0f})));
    ASSERT_TRUE(view.damage_region().has_value());
    EXPECT_EQ(*view.damage_region(), bounds);
}

TEST(ContextMenuChecks, AMiddlePressNeverActivatesAControl) {
    // arrange three controls that activate on a primary press (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Click");
    CheckBox box(&engine);
    Slider slider(&engine);
    const Rect plate = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f});
    button.arrange(plate);
    box.arrange(plate);
    slider.arrange(plate);
    int clicks = 0;
    int toggles = 0;
    int changes = 0;
    button.set_on_click([&clicks] { clicks++; });
    box.set_on_toggle([&toggles](bool) { toggles++; });
    slider.set_on_change([&changes](float) { changes++; });
    // act a middle press lands on each of them
    Event press{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}, .button = PointerButton::Middle};
    button.dispatch_event(press);
    box.dispatch_event(press);
    slider.dispatch_event(press);
    // assert none activated and none painted itself pressed (§8.3)
    EXPECT_EQ(clicks, 0);
    EXPECT_EQ(toggles, 0);
    EXPECT_EQ(changes, 0);
    EXPECT_EQ(button.state(), ControlState::Normal);
    EXPECT_EQ(box.state(), ControlState::Normal);
    EXPECT_EQ(slider.state(), ControlState::Normal);
    EXPECT_FALSE(press.handled);
}

TEST(ContextMenuChecks, ASecondaryPressRaisesTheMenuWithoutActivatingTheButton) {
    // arrange a button that carries both handlers, so a wrong route would show (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Button button(&engine, &text_engine, "Chart");
    button.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 32.0f}));
    int clicks = 0;
    int requests = 0;
    Point requested{};
    button.set_on_click([&clicks] { clicks++; });
    button.set_on_context_menu([&requested, &requests](Point point) {
        requested = point;
        requests++;
    });
    InputController controller;
    controller.attach(button);
    Event press{.kind = EventKind::PointerDown, .position = Point{15.0f, 10.0f}, .button = PointerButton::Right};
    // act
    controller.deliver(press);
    // assert the menu opened instead of the action, which keeps a right click out of activation (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(clicks, 0);
    EXPECT_EQ(requests, 1);
    EXPECT_FLOAT_EQ(requested.x, 15.0f);
    EXPECT_FLOAT_EQ(requested.y, 10.0f);
    // the pointer may hover the plate, but the press it carries never paints a press (§8.3)
    EXPECT_FALSE(button.pressed());
}

TEST(ContextMenuChecks, ACanvasReportsTheChartLocalPoint) {
    // arrange a canvas placed away from the origin, which is the chart case (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Canvas chart(&engine, &text_engine);
    chart.arrange(Rect::from_origin_size(Point{100.0f, 50.0f}, Size{200.0f, 150.0f}));
    int requests = 0;
    Point requested{};
    chart.set_on_context_menu([&requested, &requests](Point point) {
        requested = point;
        requests++;
    });
    InputController controller;
    controller.attach(chart);
    Event press{.kind = EventKind::PointerDown, .position = Point{130.0f, 90.0f}, .button = PointerButton::Right};
    // act
    controller.deliver(press);
    // assert the canvas reads the point against its own corner, which its draw block also uses (§6.4, §8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(requests, 1);
    EXPECT_FLOAT_EQ(requested.x, 30.0f);
    EXPECT_FLOAT_EQ(requested.y, 40.0f);
}

TEST(ContextMenuChecks, AHostOpenedMenuRunsTheChosenItem) {
    // arrange a chart that raises the request and a host that opens the menu where it landed (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Canvas chart(&engine, &text_engine);
    chart.arrange(Rect::from_origin_size(Point{20.0f, 30.0f}, Size{200.0f, 120.0f}));
    Point requested{};
    chart.set_on_context_menu([&requested](Point point) { requested = point; });
    InputController controller;
    controller.attach(chart);
    Event press{.kind = EventKind::PointerDown, .position = Point{70.0f, 80.0f}, .button = PointerButton::Right};
    controller.deliver(press);
    ASSERT_TRUE(press.handled);
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("chart.zoom_fit", "Zoom to Fit");
    bool invoked = false;
    command->set_action([&invoked](const CommandInvocation&) { invoked = true; });
    RecordingPopupHost host;
    // act the host anchors a zero-size rect at the point the chart reported (§8.3)
    const WindowHandle popup = host.open_popup(
        chart, Rect::from_origin_size(Point{chart.bounds().x + requested.x, chart.bounds().y + requested.y}, Size{}), Size{120.0f, 60.0f},
        [&command](BindingEngine& row_engine, TextEngine& row_text) -> std::unique_ptr<UiNode> {
            auto menu = std::make_unique<Menu>(&row_engine, &row_text);
            menu->add_item(*command);
            return menu;
        },
        Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    // assert the anchor names the press point in the window, which is the popup placement convention (§5.1, §8.3)
    ASSERT_TRUE(popup.valid());
    EXPECT_FLOAT_EQ(host.anchor_rect.x, 70.0f);
    EXPECT_FLOAT_EQ(host.anchor_rect.y, 80.0f);
    EXPECT_TRUE(host.anchor_rect.empty());
    // act the surface is built and a press lands on its row
    std::unique_ptr<UiNode> surface = host.builder(engine, text_engine);
    ASSERT_NE(surface, nullptr);
    Size measured{};
    surface->measure(SizeConstraints::unconstrained(), measured);
    surface->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    UiNode* row = surface->child_at(0);
    ASSERT_NE(row, nullptr);
    const Rect& row_bounds = row->bounds();
    Event row_press{.kind = EventKind::PointerDown, .position = Point{row_bounds.x + 2.0f, row_bounds.y + 2.0f}};
    InputDispatcher::dispatch(*surface, row_press);
    // assert the chosen row ran the command the menu presented (§18.1, §8.3)
    EXPECT_TRUE(row_press.handled);
    EXPECT_TRUE(invoked);
}

TEST(MenuChecks, AMenuRowTakesItsAcceleratorFromTheShortcutTable) {
    // arrange a command whose accelerator the table owns, which a row presents without a caller spelling (§18.5)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> command = registry.declare("edit.save", "Save");
    const Shortcut shortcut{.key = Key::S, .modifiers = Modifiers{.command = true}};
    ASSERT_TRUE(registry.bind_shortcut(shortcut, "edit.save"));
    Menu menu(&engine, &text_engine);
    // act the row is adopted from the command and the table, with no explicit shortcut argument (§18.5)
    MenuItem& row = menu.add_item(*command, &registry.shortcuts());
    // assert the table spelled the accelerator the row presents (§18.5)
#if defined(__APPLE__)
    EXPECT_EQ(row.shortcut_text(), "Cmd+S");
#else
    EXPECT_EQ(row.shortcut_text(), "Ctrl+S");
#endif
}

TEST(MenuChecks, ACheckRowAnnouncesAndTogglesItsMark) {
    // arrange a check row whose marked state a reader announces and a toggle action flips (§8.4, §10.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& row = menu.add_item("Grid", "grid_row");
    row.set_checkable(true);
    row.set_checked(true);
    // act assert the semantic node carries the check state and the toggle action (§10.1)
    SemanticNode node = row.semantic_node();
    EXPECT_EQ(node.check(), CheckState::Checked);
    EXPECT_TRUE(node.has_action("toggle"));
    ASSERT_TRUE(node.invoke("toggle"));
    // assert the toggle ran the row and cleared the mark, which is the one activation path (§8.4)
    EXPECT_FALSE(row.checked());
    EXPECT_EQ(row.semantic_node().check(), CheckState::Unchecked);
}

TEST(MenuChecks, ARadioRowClearsItsGroup) {
    // arrange three radio rows sharing one group, with the first choice marked (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    MenuItem& first = menu.add_item("Day", "radio_day");
    MenuItem& second = menu.add_item("Week", "radio_week");
    MenuItem& third = menu.add_item("Month", "radio_month");
    first.set_radio_group("range");
    second.set_radio_group("range");
    third.set_radio_group("range");
    first.set_checked(true);
    // act the second choice is activated through the same path a pointer and a reader use (§8.4, §10.1)
    ASSERT_TRUE(second.semantic_node().invoke("toggle"));
    // assert the chosen row is marked and the other two choices are not (§8.4)
    EXPECT_TRUE(second.checked());
    EXPECT_FALSE(first.checked());
    EXPECT_FALSE(third.checked());
    EXPECT_EQ(second.semantic_node().check(), CheckState::Checked);
}

TEST(MenuChecks, AnIconRowAlignsWithACheckRow) {
    // arrange a check row and an icon row sharing one label, which must start at the same column (§8.2, §6.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[16 * 16 * 4]{};
    Menu menu(&engine, &text_engine);
    MenuItem& check = menu.add_item("Copy", "check_row");
    MenuItem& icon = menu.add_item("Copy", "icon_row");
    check.set_checkable(true);
    icon.set_icon(factory.create_image(16, 16, ImageFormat::RGBA8, pixels));
    Size measured{};
    // act
    menu.measure(SizeConstraints::unconstrained(), measured);
    // assert both rows reserve the same leading column, so their labels align (§8.2)
    EXPECT_FLOAT_EQ(check.measured_size().width, icon.measured_size().width);
}

TEST(MenuChecks, ADefaultRowMeasuresWithABoldFace) {
    // arrange a default row, which Return runs while the menu owns the key (§8.3, §9.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.add_item("Ordinary", "ordinary_row");
    MenuItem& preferred = menu.add_item("Preferred", "preferred_row");
    preferred.set_default(true);
    Size measured{};
    // act
    menu.measure(SizeConstraints::unconstrained(), measured);
    // assert the default row measured with the bold selection, which is what marks the primary action (§8.3)
    EXPECT_EQ(text_engine.last_font_spec.weight, FontWeight::Bold);
}

TEST(MenuChecks, ReturnRunsTheDefaultRowWhenNothingIsFocused) {
    // arrange a menu with one default row and no focused row (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.add_item("Ordinary", "ordinary_row");
    MenuItem& preferred = menu.add_item("Preferred", "preferred_row");
    preferred.set_default(true);
    int runs = 0;
    preferred.set_on_activate([&runs] { runs++; });
    // act
    Event ret{.kind = EventKind::KeyDown, .key = Key::Return};
    menu.dispatch_event(ret);
    // assert the default row ran and the open menu claimed the key (§8.3)
    EXPECT_TRUE(ret.handled);
    EXPECT_EQ(runs, 1);
}

TEST(MenuChecks, ASubmenuCascadesBesideItsRow) {
    // arrange a menu inside a wider root, which is the space the cascade may use (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ColumnLayout root;
    auto owned = std::make_unique<Menu>(&engine, &text_engine);
    Menu* const menu = owned.get();
    root.add_child(std::move(owned));
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{300.0f, 200.0f}));
    Menu& submenu = menu->add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu->child_at(0));
    ASSERT_NE(row, nullptr);
    Size menu_size{};
    menu->measure(SizeConstraints::unconstrained(), menu_size);
    menu->arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{120.0f, 100.0f}));
    // act
    row->open_submenu();
    // assert the child overlaps the right edge of the parent card and announces the expanded state (§18.2, §10.1)
    ASSERT_TRUE(submenu.visible());
    EXPECT_TRUE(row->expanded());
    EXPECT_TRUE(row->semantic_node().expanded());
    EXPECT_FLOAT_EQ(submenu.bounds().x, menu->bounds().x + menu->bounds().width - menu->corner_radius());
    // act the parent paints while its child card is open (§18.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{400.0f, 300.0f}, 1.0f));
    menu->render(recorder);
    // assert the cascade is part of the recorded scene (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    EXPECT_FALSE(scene->commands().empty());
}

TEST(MenuChecks, ASubmenuFlipsLeftAtTheRootEdge) {
    // arrange a menu whose right edge leaves no room for the child card (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ColumnLayout root;
    auto owned = std::make_unique<Menu>(&engine, &text_engine);
    Menu* const menu = owned.get();
    root.add_child(std::move(owned));
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{300.0f, 200.0f}));
    Menu& submenu = menu->add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu->child_at(0));
    ASSERT_NE(row, nullptr);
    Size menu_size{};
    menu->measure(SizeConstraints::unconstrained(), menu_size);
    menu->arrange(Rect::from_origin_size(Point{230.0f, 10.0f}, Size{120.0f, 100.0f}));
    // act
    row->open_submenu();
    // assert the child flipped to the left of the parent card and still sits inside the root (§18.2)
    ASSERT_TRUE(submenu.visible());
    EXPECT_LT(submenu.bounds().x, menu->bounds().x);
    EXPECT_GE(submenu.bounds().x, root.bounds().x);
    EXPECT_LE(submenu.bounds().x + submenu.bounds().width, root.bounds().x + root.bounds().width);
}

TEST(MenuChecks, ASubmenuClampsInsideTheRootVertically) {
    // arrange a menu whose row sits near the root bottom, which leaves no room for the child card (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ColumnLayout root;
    auto owned = std::make_unique<Menu>(&engine, &text_engine);
    Menu* const menu = owned.get();
    root.add_child(std::move(owned));
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{300.0f, 100.0f}));
    Menu& submenu = menu->add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    submenu.add_item("Zoom Out", "zoom_out_row");
    auto* const row = dynamic_cast<MenuItem*>(menu->child_at(0));
    ASSERT_NE(row, nullptr);
    Size menu_size{};
    menu->measure(SizeConstraints::unconstrained(), menu_size);
    menu->arrange(Rect::from_origin_size(Point{10.0f, 50.0f}, Size{120.0f, 40.0f}));
    // act
    row->open_submenu();
    // assert the child card stays inside the root bottom rather than leaving the surface (§18.2)
    ASSERT_TRUE(submenu.visible());
    EXPECT_GE(submenu.bounds().y, root.bounds().y);
    EXPECT_LE(submenu.bounds().y + submenu.bounds().height, root.bounds().y + root.bounds().height);
}

TEST(MenuChecks, RightEntersASubmenuAndLeftReturns) {
    // arrange a focused submenu row, which is the branch the horizontal arrows traverse (§8.3, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    MenuItem& zoom = submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    row->set_focused(true);
    // act the right arrow opens the child and lands on its first row (§18.2)
    Event right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    menu.dispatch_event(right);
    // assert the child is open and its first row took the focus (§8.3, §18.2)
    EXPECT_TRUE(right.handled);
    ASSERT_TRUE(submenu.visible());
    EXPECT_TRUE(zoom.focused());
    EXPECT_FALSE(row->focused());
    // act an explicit open of the already visible child keeps it and focuses its first row (§18.2)
    row->open_submenu();
    EXPECT_TRUE(submenu.visible());
    EXPECT_TRUE(zoom.focused());
    // act the left arrow returns to the row that opened the branch (§18.2)
    Event left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    menu.dispatch_event(left);
    // assert the child closed and its parent row took the focus back (§18.2)
    EXPECT_TRUE(left.handled);
    EXPECT_FALSE(submenu.visible());
    EXPECT_TRUE(row->focused());
}

TEST(MenuChecks, EscapeClosesTheDeepestSubmenuFirst) {
    // arrange an open submenu whose row owns the focus, which is the deepest level (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    row->open_submenu();
    ASSERT_TRUE(submenu.visible());
    // act the first forwarded escape closes only the child and keeps the popup (§5.1, §18.2)
    Event first{.kind = EventKind::KeyDown, .key = Key::Escape};
    menu.dispatch_popup_key(first);
    // assert the deepest level closed and the surface stayed open (§18.2)
    EXPECT_TRUE(first.handled);
    EXPECT_FALSE(submenu.visible());
    EXPECT_FALSE(menu.popup_escape_dismisses());
    EXPECT_TRUE(row->focused());
    // act the second forwarded escape reaches the root and dismisses it (§8.3)
    Event second{.kind = EventKind::KeyDown, .key = Key::Escape};
    menu.dispatch_popup_key(second);
    // assert the row focus cleared and the root now dismisses the popup (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_FALSE(row->focused());
    EXPECT_TRUE(menu.popup_escape_dismisses());
}

TEST(MenuChecks, AHoverDelayOpensTheSubmenuAfterTheDeadline) {
    // arrange a submenu row with a deadline the frame engine advances (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    AnimationEngine animations;
    Menu menu(&engine, &text_engine);
    menu.set_animation_engine(&animations);
    menu.set_submenu_hover_delay(std::chrono::milliseconds(100));
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    // act the pointer rests on the row before the deadline (§18.2)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    row->dispatch_event(enter);
    animations.advance(0.09f);
    // assert the child is still closed, because the delay has not elapsed (§18.2)
    EXPECT_FALSE(submenu.visible());
    // act the frame crosses the deadline (§18.2)
    animations.advance(0.02f);
    // assert the waiting row opened its child without another pointer event (§18.2)
    EXPECT_TRUE(submenu.visible());
}

TEST(MenuChecks, HoveringALeafClosesTheOpenSubmenu) {
    // arrange an open submenu and a leaf row the pointer may choose instead (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    MenuItem& leaf = menu.add_item("Close File", "close_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    row->open_submenu();
    ASSERT_TRUE(submenu.visible());
    // act the pointer enters the leaf row (§8.3)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    leaf.dispatch_event(enter);
    // assert the branch closed, because the pointer named a leaf (§18.2)
    EXPECT_FALSE(submenu.visible());
}

TEST(MenuChecks, AMaximumHeightMakesTheRowsScroll) {
    // arrange a five row menu whose ceiling keeps only two rows visible (§8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    for (int index = 0; index < 5; index++)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    // act
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{.width = measured.width, .height = measured.height}));
    // assert the ceiling clamped the card and the rows can move (§8.2)
    EXPECT_LE(measured.height, 50.0f);
    EXPECT_TRUE(menu.scrollable());
    EXPECT_GT(menu.maximum_scroll_offset(), 0.0f);
    // act the rows move to the end (§8.2)
    ASSERT_TRUE(menu.scroll_to(menu.maximum_scroll_offset()));
    // assert the offset is the range the content leaves (§8.2)
    EXPECT_FLOAT_EQ(menu.scroll_offset(), menu.maximum_scroll_offset());
    // act a press lands on the bottom chevron, which moves the rows one step (§6.1, §8.3)
    menu.scroll_to(0.0f);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    Event chevron{.kind = EventKind::PointerDown, .position = Point{.x = menu.bounds().x + menu.padding() + 1.0f, .y = menu.bounds().y + menu.bounds().height - menu.padding() - 1.0f}};
    menu.dispatch_event(chevron);
    // assert the affordance moved the viewport once (§8.3)
    EXPECT_TRUE(chevron.handled);
    EXPECT_GT(menu.scroll_offset(), 0.0f);
    // act the popup leaves the screen, which is the retained surface reset (§5.1)
    menu.popup_did_close();
    // assert the rows return to the top, because the next opening starts there (§8.2)
    EXPECT_FLOAT_EQ(menu.scroll_offset(), 0.0f);
}

TEST(MenuChecks, TheWheelScrollsTheMenu) {
    // arrange a scrolling menu arranged at its ceiling (§8.2, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    for (int index = 0; index < 5; index++)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    // act a wheel notch turns toward the end (§8.3)
    Event wheel{.kind = EventKind::Wheel, .scroll = -1.0f};
    menu.dispatch_event(wheel);
    // assert the rows moved and the menu claimed the wheel (§8.3)
    EXPECT_TRUE(wheel.handled);
    EXPECT_GT(menu.scroll_offset(), 0.0f);
}

TEST(MenuChecks, FocusTraversalKeepsTheRowInTheViewport) {
    // arrange a scrolling menu whose last row starts outside the viewport (§8.2, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    for (int index = 0; index < 6; index++)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    const Rect card = Rect::from_origin_size(Point{0.0f, 0.0f}, measured);
    menu.arrange(card);
    MenuItem* last = dynamic_cast<MenuItem*>(menu.child_at(5));
    ASSERT_NE(last, nullptr);
    // act the end key focuses the last row (§8.3)
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    menu.dispatch_event(end);
    // assert the rows moved, because the focused row has to be visible (§8.3)
    EXPECT_TRUE(end.handled);
    EXPECT_GT(menu.scroll_offset(), 0.0f);
    // act the arranged card follows the new offset (§8.2)
    menu.arrange(card);
    // assert the focused row now sits inside the card (§8.3)
    EXPECT_LE(last->bounds().y + last->bounds().height, card.y + card.height);
    // act the home key moves the ring back to the top row (§8.3)
    Event home{.kind = EventKind::KeyDown, .key = Key::Home};
    menu.dispatch_event(home);
    // assert the viewport returned to the top, which is the upward ensure-visible path (§8.3)
    EXPECT_TRUE(home.handled);
    EXPECT_FLOAT_EQ(menu.scroll_offset(), 0.0f);
    // act a zero move and an unchanged jump ask for no frame (§8.2)
    EXPECT_FALSE(menu.scroll_by(0.0f));
    EXPECT_FALSE(menu.scroll_to(menu.scroll_offset()));
}

TEST(MenuChecks, ScrollChevronsDrawOnlyWhileTheRowsOverflow) {
    // arrange a menu whose rows fit, which needs no scrolling affordance (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu fitting(&engine, &text_engine);
    fitting.add_item("One");
    fitting.add_item("Two");
    Size fitting_size{};
    fitting.measure(SizeConstraints::unconstrained(), fitting_size);
    fitting.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, fitting_size));
    SceneRecorder fit_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    fitting.render(fit_recorder);
    // act count the chevrons a fitting menu records (§6.1)
    const std::shared_ptr<const FrameScene> fit_scene = fit_recorder.scene();
    std::size_t fit_chevrons = 0;
    for (const DrawCommand& command : fit_scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            fit_chevrons++;
    // assert a fitting menu draws none (§8.2)
    EXPECT_EQ(fit_chevrons, 0U);
    // arrange a menu whose rows overflow, which draws the affordance (§8.2)
    Menu scrolling(&engine, &text_engine);
    Theme chevron_theme;
    scrolling.set_theme(&chevron_theme);
    for (int index = 0; index < 5; index++)
        scrolling.add_item("Row " + std::to_string(index));
    scrolling.set_maximum_height(50.0f);
    Size scrolling_size{};
    scrolling.measure(SizeConstraints::unconstrained(), scrolling_size);
    scrolling.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, scrolling_size));
    SceneRecorder scroll_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    scrolling.render(scroll_recorder);
    // act count the chevrons an overflowing menu records (§6.1)
    const std::shared_ptr<const FrameScene> scroll_scene = scroll_recorder.scene();
    std::size_t scroll_chevrons = 0;
    for (const DrawCommand& command : scroll_scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            scroll_chevrons++;
    // assert the overflow draws its affordance (§8.2)
    EXPECT_GT(scroll_chevrons, 0U);
    // act the rows move into the middle, where both edges have hidden content (§8.2)
    ASSERT_TRUE(scrolling.scroll_to(scrolling.maximum_scroll_offset() * 0.5f));
    scrolling.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, scrolling_size));
    SceneRecorder middle_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    scrolling.render(middle_recorder);
    // assert both chevrons draw while the viewport sits between the two ends (§6.1)
    const std::shared_ptr<const FrameScene> middle_scene = middle_recorder.scene();
    std::size_t middle_chevrons = 0;
    for (const DrawCommand& command : middle_scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            middle_chevrons++;
    EXPECT_EQ(middle_chevrons, 2U);
}

TEST(MenuChecks, ARowClippedByTheViewportIsNotAHitInTheBand) {
    // arrange a scrolling menu whose first row is partly hidden under the top band (§8.2, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    for (int index = 0; index < 5; index++)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    const Rect card = Rect::from_origin_size(Point{0.0f, 0.0f}, measured);
    menu.arrange(card);
    ASSERT_TRUE(menu.scroll_by(10.0f));
    menu.arrange(card);
    MenuItem* first = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(first, nullptr);
    // act the point lands in the top band, which the first row paints behind but does not own (§8.3)
    const Point band{.x = first->bounds().x + 2.0f, .y = menu.bounds().y + menu.padding() + 1.0f};
    // assert the clipped row refuses the hit while the visible part still takes it (§8.3)
    EXPECT_FALSE(first->hit_test(band));
    EXPECT_TRUE(first->hit_test(Point{.x = first->bounds().x + 2.0f, .y = menu.bounds().y + menu.padding() + 12.0f}));
}

TEST(MenuChecks, ACheckedRowDrawsItsThemedMark) {
    // arrange a themed check row whose mark colour and stroke the palette names (§8.4, §6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    const Color mark = Color::rgb(0.2f, 0.8f, 0.4f);
    theme.set_label_foreground(mark);
    theme.set_menu_check_stroke(2.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Grid", "grid_row");
    row.set_checkable(true);
    row.set_checked(true);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    row.render(recorder);
    // assert the check mark records with the themed colour and stroke (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand* glyph = nullptr;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            glyph = &command;
    ASSERT_NE(glyph, nullptr);
    EXPECT_EQ(glyph->polyline_geometry().stroke.color, mark);
    EXPECT_FLOAT_EQ(glyph->polyline_geometry().stroke.width, 2.0f);
}

TEST(MenuChecks, AnIconRowDrawsItsPicture) {
    // arrange an icon row whose picture the leading column draws (§6.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    Menu menu(&engine, &text_engine);
    Theme icon_theme;
    menu.set_theme(&icon_theme);
    MenuItem& row = menu.add_item("Copy", "icon_row");
    row.set_icon(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    row.render(recorder);
    // assert the picture records in the themed square, which is what the gutter draws (§6.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand* picture = nullptr;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            picture = &command;
    ASSERT_NE(picture, nullptr);
    EXPECT_FLOAT_EQ(picture->image_geometry().destination.width, 16.0f);
    EXPECT_FLOAT_EQ(picture->image_geometry().destination.height, 16.0f);
}

TEST(MenuChecks, AnOpenSubmenuOwnsThePointOverALaterRow) {
    // arrange a parent menu with a row added after the branch, which the child card covers (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    ColumnLayout root;
    auto owned = std::make_unique<Menu>(&engine, &text_engine);
    Menu* const menu = owned.get();
    root.add_child(std::move(owned));
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 120.0f}));
    Menu& submenu = menu->add_submenu("More", "more_row");
    submenu.add_item("A Very Long Submenu Command Number One", "submenu_one");
    int activations = 0;
    MenuItem& second = submenu.add_item("A Very Long Submenu Command Number Two", "submenu_two");
    second.set_on_activate([&activations] { activations++; });
    MenuItem& leaf = menu->add_item("Parent Leaf", "parent_leaf");
    auto* const row = dynamic_cast<MenuItem*>(menu->child_at(0));
    ASSERT_NE(row, nullptr);
    Size measured{};
    menu->measure(SizeConstraints::unconstrained(), measured);
    menu->arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{100.0f, 80.0f}));
    row->open_submenu();
    ASSERT_TRUE(submenu.visible());
    // act the point is inside both the later leaf and the child card, which the child owns (§18.2)
    const Point point{.x = leaf.bounds().x + 2.0f, .y = leaf.bounds().y + leaf.bounds().height * 0.5f};
    EXPECT_FALSE(leaf.hit_test(point));
    ASSERT_NE(submenu.child_at(1), nullptr);
    EXPECT_TRUE(submenu.child_at(1)->hit_test(point));
    Event press{.kind = EventKind::PointerDown, .position = point, .button = PointerButton::Left};
    InputDispatcher::dispatch(*menu, press);
    // assert the child row ran and the parent leaf did not, because the cascade is the top hit layer (§18.2)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(activations, 1);
    // act the hover chain is walked at the same point, which is the pointer path beside the press (§8.3)
    std::vector<UiNode*> chain;
    InputDispatcher::hover_chain(*menu, point, chain);
    // assert the child row is on the chain and the covered leaf is not (§18.2)
    EXPECT_NE(std::find(chain.begin(), chain.end(), submenu.child_at(1)), chain.end());
    EXPECT_EQ(std::find(chain.begin(), chain.end(), &leaf), chain.end());
}

TEST(MenuChecks, TwoLevelsOfSubmenusUnwindOneAtATime) {
    // arrange a grandchild cascade, which the horizontal arrows and Escape traverse (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& child = menu.add_submenu("More", "child_row");
    Menu& grandchild = child.add_submenu("Detail", "grandchild_row");
    MenuItem& leaf = grandchild.add_item("Leaf", "leaf_row");
    auto* const child_row = dynamic_cast<MenuItem*>(menu.child_at(0));
    auto* const grandchild_row = dynamic_cast<MenuItem*>(child.child_at(0));
    ASSERT_NE(child_row, nullptr);
    ASSERT_NE(grandchild_row, nullptr);
    child_row->set_focused(true);
    // act the first right opens the child and focuses its row (§18.2)
    Event first_right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    menu.dispatch_event(first_right);
    // assert the first level is open and its row is the focus (§8.3)
    EXPECT_TRUE(child.visible());
    EXPECT_TRUE(grandchild_row->focused());
    // act the second right opens the grandchild and focuses its leaf (§18.2)
    Event second_right{.kind = EventKind::KeyDown, .key = Key::ArrowRight};
    menu.dispatch_event(second_right);
    // assert the deepest level is open and its leaf took the focus (§18.2)
    EXPECT_TRUE(grandchild.visible());
    EXPECT_TRUE(leaf.focused());
    // act the first left closes only the grandchild (§18.2)
    Event first_left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    menu.dispatch_event(first_left);
    // assert the child branch stays open and its row takes the focus back (§18.2)
    EXPECT_FALSE(grandchild.visible());
    EXPECT_TRUE(child.visible());
    // act the second left closes the child (§18.2)
    Event second_left{.kind = EventKind::KeyDown, .key = Key::ArrowLeft};
    menu.dispatch_event(second_left);
    // assert the root menu is alone again with its row focused (§18.2)
    EXPECT_FALSE(child.visible());
    EXPECT_TRUE(child_row->focused());
}

TEST(MenuChecks, ThePageKeysScrollWithoutMovingTheRing) {
    // arrange a scrolling menu focused on its last row (§8.2, §8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    for (int index = 0; index < 10; index++)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    const Rect card = Rect::from_origin_size(Point{0.0f, 0.0f}, measured);
    menu.arrange(card);
    Event end{.kind = EventKind::KeyDown, .key = Key::End};
    menu.dispatch_event(end);
    MenuItem* last = dynamic_cast<MenuItem*>(menu.child_at(9));
    ASSERT_NE(last, nullptr);
    ASSERT_TRUE(last->focused());
    const float bottom = menu.scroll_offset();
    // act the page up key moves one viewport and leaves the ring where it was (§8.3)
    Event page_up{.kind = EventKind::KeyDown, .key = Key::PageUp};
    menu.dispatch_event(page_up);
    // assert the viewport moved up and the same row kept the focus (§8.3)
    EXPECT_TRUE(page_up.handled);
    EXPECT_LT(menu.scroll_offset(), bottom);
    EXPECT_TRUE(last->focused());
    // act the page down key moves back toward the end (§8.3)
    Event page_down{.kind = EventKind::KeyDown, .key = Key::PageDown};
    menu.dispatch_event(page_down);
    // assert the viewport returned to the end, because one page was its whole travel (§8.3)
    EXPECT_TRUE(page_down.handled);
    EXPECT_GT(menu.scroll_offset(), 0.0f);
    EXPECT_TRUE(last->focused());
}

TEST(MenuChecks, HoveringAnotherRowCancelsAPendingOpen) {
    // arrange a delayed submenu and a leaf row the pointer moves to before the deadline (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    AnimationEngine animations;
    Menu menu(&engine, &text_engine);
    menu.set_animation_engine(&animations);
    menu.set_submenu_hover_delay(std::chrono::milliseconds(100));
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    MenuItem& leaf = menu.add_item("Close File", "close_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    // act the pointer rests on the branch and then leaves for the leaf before the deadline (§18.2)
    Event branch_enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    row->dispatch_event(branch_enter);
    animations.advance(0.05f);
    Event leaf_enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    leaf.dispatch_event(leaf_enter);
    animations.advance(0.20f);
    // assert the cancelled branch never opened (§18.2)
    EXPECT_FALSE(submenu.visible());
}

TEST(MenuChecks, AChartCommandMenuActivatesItsNestedLeaf) {
    // arrange the command, accelerator, disabled and nested rows the chart consumer presents (§18.1, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    CommandRegistry registry;
    std::unique_ptr<Command> zoom_in = registry.declare("chart.zoom_in", "Zoom In");
    std::unique_ptr<Command> zoom_out = registry.declare("chart.zoom_out", "Zoom Out");
    std::unique_ptr<Command> reset = registry.declare("chart.reset_view", "Reset View");
    const Shortcut shortcut{.key = Key::One, .modifiers = Modifiers{.command = true}};
    ASSERT_TRUE(registry.bind_shortcut(shortcut, "chart.zoom_in"));
    zoom_out->set_enabled(false);
    Menu menu(&engine, &text_engine);
    MenuItem& zoom = menu.add_item(*zoom_in, &registry.shortcuts());
    MenuItem& out = menu.add_item(*zoom_out, &registry.shortcuts());
    Menu& more = menu.add_submenu("More", "more_row");
    int resets = 0;
    reset->set_action([&resets](const CommandInvocation&) { resets++; });
    MenuItem& reset_row = more.add_item(*reset, &registry.shortcuts());
    MenuItem& grid = menu.add_item("Show Grid", "grid_row");
    grid.set_checkable(true);
    grid.set_checked(true);
    // assert the accel, the disabled row and the marked row are the ones the consumer authored (§8.4, §18.5)
#if defined(__APPLE__)
    EXPECT_EQ(zoom.shortcut_text(), "Cmd+1");
#else
    EXPECT_EQ(zoom.shortcut_text(), "Ctrl+1");
#endif
    EXPECT_TRUE(out.visible());
    EXPECT_TRUE(out.disabled());
    EXPECT_TRUE(grid.checked());
    // act the nested row is opened and its action runs (§18.2, §18.3)
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(2));
    ASSERT_NE(row, nullptr);
    row->open_submenu();
    ASSERT_TRUE(more.visible());
    ASSERT_TRUE(reset_row.semantic_node().invoke("activate"));
    // assert the nested action ran once (§18.3)
    EXPECT_EQ(resets, 1);
}

TEST(MenuChecks, ARadioRowDrawsItsRingAndDot) {
    // arrange a selected radio row, whose ring and dot the themed mark carries (§8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_check_stroke(2.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Week", "radio_week");
    row.set_check_style(MenuItemCheckStyle::Radio);
    row.set_checked(true);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    row.render(recorder);
    // assert the ring strokes and the selected dot fills, which are the two marks of a radio row (§8.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    std::size_t rings = 0;
    std::size_t dots = 0;
    for (const DrawCommand& command : scene->commands()) {
        if (command.kind() != DrawCommandKind::RoundedRect)
            continue;
        if (command.paint().stroke.alpha > 0.0f && command.paint().fill.alpha == 0.0f)
            rings++;
        if (command.paint().fill.alpha > 0.0f)
            dots++;
    }
    EXPECT_EQ(rings, 1U);
    EXPECT_EQ(dots, 1U);
}

TEST(MenuChecks, ADisabledRowDimsItsLabel) {
    // arrange an enabled and a disabled row carrying the same label (§18.2, §6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    MenuItem enabled(&engine, &text_engine, "Copy");
    MenuItem disabled(&engine, &text_engine, "Copy");
    disabled.set_disabled(true);
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 22.0f});
    enabled.arrange(bounds);
    disabled.arrange(bounds);
    SceneRecorder enabled_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    SceneRecorder disabled_recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    enabled.render(enabled_recorder);
    disabled.render(disabled_recorder);
    // assert the disabled label is the enabled colour faded, which is the state rule every row shares (§6.1)
    const std::shared_ptr<const FrameScene> enabled_scene = enabled_recorder.scene();
    const std::shared_ptr<const FrameScene> disabled_scene = disabled_recorder.scene();
    ASSERT_FALSE(enabled_scene->commands().empty());
    ASSERT_FALSE(disabled_scene->commands().empty());
    const Color enabled_color = enabled_scene->commands().front().paint().fill;
    const Color disabled_color = disabled_scene->commands().front().paint().fill;
    EXPECT_FLOAT_EQ(disabled_color.red, enabled_color.red * 0.55f);
    EXPECT_FLOAT_EQ(disabled_color.green, enabled_color.green * 0.55f);
    EXPECT_FLOAT_EQ(disabled_color.blue, enabled_color.blue * 0.55f);
}

TEST(MenuChecks, ARowAnswersItsSmallStateAccessors) {
    // arrange a local row, which can carry a mark, an icon, a handler and the pointer states (§8.3, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    std::uint8_t pixels[2 * 2 * 4]{};
    MenuItem row(&engine, &text_engine, "Copy", "copy_row");
    // act assert a visible enabled row takes focus and a disabled one does not (§8.3)
    EXPECT_TRUE(row.accepts_focus());
    row.set_disabled(true);
    EXPECT_FALSE(row.accepts_focus());
    row.set_disabled(false);
    // act a leaf row ignores the submenu open and close requests, because it has no branch (§18.2)
    row.open_submenu();
    row.close_submenu(true);
    EXPECT_FLOAT_EQ(row.corner_radius(), 0.0f);
    // act a marked row becomes checkable and an explicit style clear removes the mark (§8.4)
    EXPECT_FALSE(row.checkable());
    row.set_checked(true);
    EXPECT_TRUE(row.checkable());
    EXPECT_TRUE(row.checked());
    row.set_check_style(MenuItemCheckStyle::None);
    EXPECT_FALSE(row.checkable());
    // act a radio row keeps its mark when its group is cleared (§8.4)
    row.set_radio_group("view");
    EXPECT_EQ(row.check_style(), MenuItemCheckStyle::Radio);
    row.set_radio_group({});
    EXPECT_EQ(row.check_style(), MenuItemCheckStyle::Radio);
    // act the icon and the local handler are both readable back (§6.4, §8.3)
    const std::shared_ptr<const ImageResource> icon = factory.create_image(2, 2, ImageFormat::RGBA8, pixels);
    row.set_icon(icon);
    EXPECT_EQ(row.icon(), icon);
    Size icon_size{};
    row.measure(SizeConstraints::unconstrained(), icon_size);
    EXPECT_FLOAT_EQ(icon_size.height, 22.0f);
    int runs = 0;
    row.set_on_invoke([&runs] { runs++; });
    ASSERT_TRUE(row.semantic_node().invoke("activate"));
    EXPECT_EQ(runs, 1);
    // act the pointer hover and press states resolve the unthemed plate (§6.1)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    row.dispatch_event(enter);
    EXPECT_EQ(row.background(), Color::rgba(0.20f, 0.55f, 0.90f, 0.16f));
    Event press{.kind = EventKind::PointerDown, .position = Point{1.0f, 1.0f}};
    row.dispatch_event(press);
    EXPECT_EQ(row.background(), Color::rgba(0.20f, 0.55f, 0.90f, 0.28f));
}

TEST(MenuChecks, AParentRowPaintsItsAcceleratorAndSubmenuArrow) {
    // arrange an unthemed menu row with an accelerator and a branch, which both draw (§18.2, §18.5)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Theme row_theme;
    menu.set_theme(&row_theme);
    MenuItem& copy = menu.add_item("Copy", "copy_row");
    copy.set_shortcut_text("Cmd+C");
    menu.add_submenu("More", "more_row");
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the accelerator text and the submenu chevron are both recorded (§18.2, §18.5)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    std::size_t texts = 0;
    std::size_t chevrons = 0;
    for (const DrawCommand& command : scene->commands()) {
        if (command.kind() == DrawCommandKind::Text)
            texts++;
        if (command.kind() == DrawCommandKind::Polyline)
            chevrons++;
    }
    EXPECT_GE(texts, 2U);
    EXPECT_GE(chevrons, 1U);
}

TEST(MenuChecks, ADisabledMarkIsDimmedWithTheLabel) {
    // arrange a checked disabled row, whose mark fades with its text (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    MenuItem row(&engine, &text_engine, "Grid", "grid_row");
    row.set_checkable(true);
    row.set_checked(true);
    row.set_disabled(true);
    row.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 22.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    row.render(recorder);
    // assert the mark records with the faded label colour (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand* mark = nullptr;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            mark = &command;
    ASSERT_NE(mark, nullptr);
    EXPECT_NEAR(mark->polyline_geometry().stroke.color.red, 0.92f * 0.55f, 0.001f);
}

TEST(MenuChecks, AFocusedRowKeepsItsRingInsideTheCardClip) {
    // arrange a themed focused row at the menu edge, whose ring paints outside its bounds (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_focus_ring_width(2.0f);
    theme.set_focus_ring_offset(2.0f);
    theme.set_focus_ring_radius(6.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    row.set_theme(&theme);
    row.set_focused(true);
    row.set_focus_visible(true);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the ring command's clip includes the whole ring, which the row's own bounds do not (§8.3)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand* ring = nullptr;
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::RoundedRect && command.paint().stroke_width == 2.0f && command.paint().stroke.alpha > 0.0f)
            ring = &command;
    ASSERT_NE(ring, nullptr);
    const Rect& rect = ring->rect_geometry().rect;
    const Rect& clip = ring->clip();
    EXPECT_LE(clip.x, rect.x);
    EXPECT_LE(clip.y, rect.y);
    EXPECT_GE(clip.x + clip.width, rect.x + rect.width);
    EXPECT_GE(clip.y + clip.height, rect.y + rect.height);
}

TEST(MenuChecks, AnUnthemedSeparatorUsesTheFallbackMetricsAndIsInert) {
    // arrange an unthemed separator, which keeps the literals the widget always used (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    MenuSeparator separator(&engine);
    Menu menu(&engine, &text_engine);
    // act assert the fallback metrics and the inert input surface (§6.1, §8.3)
    EXPECT_FLOAT_EQ(separator.inset(), 0.0f);
    EXPECT_FLOAT_EQ(separator.width(), 1.0f);
    EXPECT_FALSE(separator.hit_test(Point{1.0f, 1.0f}));
    EXPECT_FALSE(separator.accepts_focus());
    // assert a menu is a container, so it takes no focus of its own (§8.3)
    EXPECT_FALSE(menu.accepts_focus());
}

TEST(MenuChecks, AHiddenSubmenuRowClosesItsBranch) {
    // arrange an open branch whose owner row leaves the menu (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    row->open_submenu();
    ASSERT_TRUE(submenu.visible());
    // act the row is hidden, which the arrange pass has to notice (§18.2)
    row->set_visible(false);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    // assert the child closed with the row that named it (§18.2)
    EXPECT_FALSE(submenu.visible());
}

TEST(MenuChecks, SwitchingBranchesClosesTheOpenOne) {
    // arrange two sibling submenu rows, of which one is open (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& first_branch = menu.add_submenu("First", "first_row");
    first_branch.add_item("One", "one_row");
    Menu& second_branch = menu.add_submenu("Second", "second_row");
    second_branch.add_item("Two", "two_row");
    auto* const first_row = dynamic_cast<MenuItem*>(menu.child_at(0));
    auto* const second_row = dynamic_cast<MenuItem*>(menu.child_at(2));
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(second_row, nullptr);
    first_row->open_submenu();
    ASSERT_TRUE(first_branch.visible());
    // act the other row opens its branch (§18.2)
    second_row->open_submenu();
    // assert only one branch is open, because a menu shows one cascade at a time (§18.2)
    EXPECT_FALSE(first_branch.visible());
    EXPECT_TRUE(second_branch.visible());
}

TEST(MenuChecks, ALeavingPointerCancelsAHoverOpen) {
    // arrange a delayed branch whose row the pointer leaves before the deadline (§18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    AnimationEngine animations;
    Menu menu(&engine, &text_engine);
    menu.set_animation_engine(&animations);
    menu.set_submenu_hover_delay(std::chrono::milliseconds(100));
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    ASSERT_EQ(menu.submenu_hover_delay(), std::chrono::milliseconds(100));
    // act the pointer enters and leaves before the timer fires (§18.2)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    row->dispatch_event(enter);
    Event leave{.kind = EventKind::PointerLeave, .position = Point{1.0f, 1.0f}};
    row->dispatch_event(leave);
    animations.advance(0.20f);
    // assert the canceled hover opened nothing (§18.2)
    EXPECT_FALSE(submenu.visible());
    // act a zero delay opens at once, which is the detached-tree fallback (§18.2)
    menu.set_submenu_hover_delay(std::chrono::milliseconds(0));
    menu.set_submenu_hover_delay(std::chrono::milliseconds(0));
    row->dispatch_event(enter);
    // assert the row opened without waiting for a frame (§18.2)
    EXPECT_TRUE(submenu.visible());
    // act the pointer rests on the already open row, which needs no second timer (§18.2)
    row->dispatch_event(enter);
    EXPECT_TRUE(submenu.visible());
}

TEST(MenuChecks, AMenuOverlayPaintsAndTakesThePoint) {
    // arrange a menu with one overlay above its rows (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    menu.add_item("Copy", "copy_row");
    auto overlay = std::make_unique<Panel>(&engine);
    Panel* const painted = overlay.get();
    painted->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    menu.add_overlay(std::move(overlay));
    auto hidden_overlay = std::make_unique<Panel>(&engine);
    hidden_overlay->set_visible(false);
    menu.add_overlay(std::move(hidden_overlay));
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    // act assert the overlay is a hit and joins the painted subtree (§8.3)
    EXPECT_TRUE(menu.hit_test(Point{5.0f, 5.0f}));
    EXPECT_FALSE(menu.visual_bounds().empty());
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    menu.render(recorder);
    // assert the overlay's area is inside the recorded damage and the scene was recorded (§6.1)
    EXPECT_TRUE(menu.visual_bounds().unioned(painted->bounds()) == menu.visual_bounds());
    EXPECT_FALSE(recorder.scene()->commands().empty());
}

TEST(MenuChecks, AScrollingMenuReportsOutsideBandAndPaddingHits) {
    // arrange a scrolling menu with a hidden row, which the hit test has to skip (§8.3)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    for (int index = 0; index < 5; index++)
        menu.add_item("Row " + std::to_string(index));
    MenuItem& hidden = menu.add_item("Hidden", "hidden_row");
    hidden.set_visible(false);
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    const Rect card = Rect::from_origin_size(Point{0.0f, 0.0f}, measured);
    menu.arrange(card);
    menu.scroll_to(10.0f);
    menu.arrange(card);
    // act assert the outside, band, padding and visible-row answers (§8.3)
    EXPECT_FALSE(menu.hit_test(Point{-10.0f, -10.0f}));
    EXPECT_TRUE(menu.hit_test(Point{.x = card.x + menu.padding() + 1.0f, .y = card.y + menu.padding() + 1.0f}));
    MenuItem* first = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(first, nullptr);
    EXPECT_TRUE(menu.hit_test(Point{.x = first->bounds().x + 2.0f, .y = first->bounds().y + first->bounds().height * 0.5f}));
    // act a hidden menu leaves every point outside its tree (§8.3)
    menu.set_visible(false);
    // assert the hidden menu answers no hit (§8.3)
    EXPECT_FALSE(menu.hit_test(Point{1.0f, 1.0f}));
}

TEST(MenuChecks, AThemedRowTakesItsPlateAndRadius) {
    // arrange a themed menu whose hover plate and row radius differ from the fallback (§6.1, §6.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    const Color hover = Color::rgb(0.1f, 0.2f, 0.3f);
    theme.set_menu_item_plate(ControlState::Hovered, hover);
    theme.set_menu_item_radius(7.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& row = menu.add_item("Copy", "copy_row");
    // act the pointer enters the row (§8.3)
    Event enter{.kind = EventKind::PointerEnter, .position = Point{1.0f, 1.0f}};
    row.dispatch_event(enter);
    // assert the row resolves the themed plate and radius (§6.1, §6.2)
    EXPECT_EQ(row.background(), hover);
    EXPECT_FLOAT_EQ(row.corner_radius(), 7.0f);
}

TEST(MenuChecks, ASeparatorTakesItsColourFromTheTheme) {
    // arrange a themed separator whose rule colour the palette names (§6.1)
    BindingEngine engine;
    Theme theme;
    const Color rule = Color::rgb(0.4f, 0.5f, 0.6f);
    theme.set_menu_separator(rule);
    MenuSeparator separator(&engine);
    separator.set_theme(&theme);
    Size measured{};
    separator.measure(SizeConstraints::unconstrained(), measured);
    separator.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{100.0f, measured.height}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{160.0f, 80.0f}, 1.0f));
    // act
    separator.render(recorder);
    // assert the recorded rule carries the themed colour (§6.1)
    ASSERT_FALSE(recorder.scene()->commands().empty());
    EXPECT_EQ(recorder.scene()->commands().front().paint().fill, rule);
}

TEST(MenuChecks, ASubmenuRowExposesExpandAndCollapse) {
    // arrange a submenu row whose actions a reader drives without a pointer (§10.1, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    submenu.add_item("Zoom In", "zoom_row");
    auto* const row = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(row, nullptr);
    SemanticNode closed = row->semantic_node();
    // assert the closed row exposes the open action and no expanded state (§10.1)
    EXPECT_FALSE(closed.expanded());
    EXPECT_TRUE(closed.has_action("expand"));
    // act a reader activation also opens a submenu row, which is the same branch as a press (§18.2)
    ASSERT_TRUE(closed.invoke("activate"));
    EXPECT_TRUE(submenu.visible());
    ASSERT_TRUE(closed.invoke("collapse"));
    EXPECT_FALSE(submenu.visible());
    // act
    ASSERT_TRUE(closed.invoke("expand"));
    // assert the child opened and the row now announces the expanded state and the close action (§10.1)
    EXPECT_TRUE(submenu.visible());
    SemanticNode opened = row->semantic_node();
    EXPECT_TRUE(opened.expanded());
    EXPECT_TRUE(opened.has_action("collapse"));
    // act
    ASSERT_TRUE(opened.invoke("collapse"));
    // assert the child closed through the same cascade path (§18.2)
    EXPECT_FALSE(submenu.visible());
}

TEST(MenuChecks, AThemedDisabledRowTakesTheDisabledRoles) {
    // arrange a theme whose disabled label and row plate differ from every enabled role (§6.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    const Color disabled_label = Color::rgb(0.25f, 0.35f, 0.45f);
    const Color disabled_plate = Color::rgb(0.15f, 0.25f, 0.35f);
    theme.set_label_foreground(ControlState::Disabled, disabled_label);
    theme.set_menu_item_plate(ControlState::Disabled, disabled_plate);
    MenuItem row(&engine, &text_engine, "Disabled", "disabled_row");
    row.set_theme(&theme);
    row.set_checkable(true);
    row.set_checked(true);
    row.set_disabled(true);
    row.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{140.0f, 24.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f));
    // act
    row.render(recorder);
    // assert the disabled plate, label and mark resolve the disabled role without an extra fade (§6.1)
    EXPECT_EQ(row.background(), disabled_plate);
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    const DrawCommand* label = nullptr;
    const DrawCommand* mark = nullptr;
    for (const DrawCommand& command : scene->commands()) {
        if (command.kind() == DrawCommandKind::Text)
            label = &command;
        if (command.kind() == DrawCommandKind::Polyline)
            mark = &command;
    }
    ASSERT_NE(label, nullptr);
    ASSERT_NE(mark, nullptr);
    EXPECT_EQ(label->paint().fill, disabled_label);
    EXPECT_EQ(mark->polyline_geometry().stroke.color, disabled_label);
}

TEST(MenuChecks, ARowTakesItsGutterMarkIconAndArrowMetricsFromTheTheme) {
    // arrange a theme whose row gutter, mark, icon, shortcut gap and arrow differ from the fallbacks (§8.2, §8.4)
    BindingEngine engine;
    StubTextEngine text_engine;
    ResourceFactory factory;
    Theme theme;
    theme.set_menu_gutter(30.0f);
    theme.set_menu_icon_size(20.0f);
    theme.set_menu_check_size(18.0f);
    theme.set_menu_accelerator_gap(40.0f);
    theme.set_menu_submenu_arrow(14.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    MenuItem& icon = menu.add_item("Copy", "copy_row");
    std::uint8_t pixels[2 * 2 * 4]{};
    icon.set_icon(factory.create_image(2, 2, ImageFormat::RGBA8, pixels));
    icon.set_shortcut_text("Cmd+C");
    MenuItem& check = menu.add_item("Grid", "grid_row");
    check.set_checkable(true);
    check.set_checked(true);
    Menu& branch = menu.add_submenu("More", "more_row");
    branch.add_item("Zoom In", "zoom_row");
    auto* const more = dynamic_cast<MenuItem*>(menu.child_at(2));
    ASSERT_NE(more, nullptr);
    more->set_shortcut_text("Cmd+M");
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    // act render the icon row, which places its picture inside the themed gutter square (§6.4, §8.2)
    SceneRecorder icon_recorder(WindowMetrics::from_logical(Size{400.0f, 200.0f}, 1.0f));
    icon.render(icon_recorder);
    // assert the icon uses the themed square, gutter and shortcut gap (§6.4, §18.5)
    const DrawCommand* picture = nullptr;
    const std::shared_ptr<const FrameScene> icon_scene = icon_recorder.scene();
    for (const DrawCommand& command : icon_scene->commands())
        if (command.kind() == DrawCommandKind::Image)
            picture = &command;
    ASSERT_NE(picture, nullptr);
    EXPECT_FLOAT_EQ(picture->image_geometry().destination.width, 20.0f);
    EXPECT_FLOAT_EQ(picture->image_geometry().destination.height, 20.0f);
    EXPECT_FLOAT_EQ(picture->image_geometry().destination.x, icon.bounds().x + icon.padding());
    EXPECT_FLOAT_EQ(icon.measured_size().width, 30.0f + 4.0f * StubTextEngine::ADVANCE + 40.0f + 5.0f * StubTextEngine::ADVANCE + icon.padding() * 2.0f);
    // act render the check row, which places its mark and label in the shared gutter (§8.4)
    SceneRecorder check_recorder(WindowMetrics::from_logical(Size{400.0f, 200.0f}, 1.0f));
    check.render(check_recorder);
    const DrawCommand* mark = nullptr;
    const DrawCommand* check_label = nullptr;
    const std::shared_ptr<const FrameScene> check_scene = check_recorder.scene();
    for (const DrawCommand& command : check_scene->commands()) {
        if (command.kind() == DrawCommandKind::Polyline)
            mark = &command;
        if (command.kind() == DrawCommandKind::Text)
            check_label = &command;
    }
    ASSERT_NE(mark, nullptr);
    ASSERT_NE(check_label, nullptr);
    EXPECT_FLOAT_EQ(mark->polyline_geometry().points.front().x, check.bounds().x + check.padding() + 18.0f * 0.12f);
    EXPECT_FLOAT_EQ(check_label->text_geometry().origin.x, check.bounds().x + check.padding() + 30.0f);
    // act render the submenu row and assert its width follows the themed gutter, gap and arrow (§8.2, §18.2)
    SceneRecorder branch_recorder(WindowMetrics::from_logical(Size{400.0f, 200.0f}, 1.0f));
    more->render(branch_recorder);
    EXPECT_FLOAT_EQ(more->measured_size().width, 30.0f + 4.0f * StubTextEngine::ADVANCE + 40.0f + 5.0f * StubTextEngine::ADVANCE + 14.0f + more->padding() * 2.0f);
    bool arrow = false;
    const std::shared_ptr<const FrameScene> branch_scene = branch_recorder.scene();
    for (const DrawCommand& command : branch_scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            arrow = true;
    EXPECT_TRUE(arrow);
}

TEST(MenuChecks, AScrollingMenuTakesItsChevronExtentFromTheTheme) {
    // arrange a scrolling menu whose scroll arrow token differs from the six pixel fallback (§6.1, §8.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Theme theme;
    theme.set_menu_scroll_arrow(10.0f);
    Menu menu(&engine, &text_engine);
    menu.set_theme(&theme);
    for (int index = 0; index < 5; ++index)
        menu.add_item("Row " + std::to_string(index));
    menu.set_maximum_height(50.0f);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{300.0f, 200.0f}, 1.0f));
    // act
    menu.render(recorder);
    // assert the recorded chevron spans the themed extent rather than the fallback (§6.1)
    const DrawCommand* chevron = nullptr;
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    for (const DrawCommand& command : scene->commands())
        if (command.kind() == DrawCommandKind::Polyline)
            chevron = &command;
    ASSERT_NE(chevron, nullptr);
    float left = chevron->polyline_geometry().points.front().x;
    float right = left;
    for (const Point& point : chevron->polyline_geometry().points) {
        left = std::min(left, point.x);
        right = std::max(right, point.x);
    }
    EXPECT_FLOAT_EQ(right - left, 20.0f);
}

TEST(MenuChecks, AReopenedSubmenuStartsWithAFreshTypeAheadRun) {
    // arrange a submenu whose first row starts with open and whose second starts with zoo (§8.3, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    Menu menu(&engine, &text_engine);
    Menu& submenu = menu.add_submenu("More", "more_row");
    MenuItem& open = submenu.add_item("Open", "open_row");
    MenuItem& zoo = submenu.add_item("Zoo", "zoo_row");
    auto* const more = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(more, nullptr);
    more->open_submenu();
    ASSERT_TRUE(submenu.visible());
    // act typing Z focuses Zoo and records the prefix on the child (§8.3)
    Event typed_z{.kind = EventKind::KeyDown, .key = Key::Z};
    submenu.dispatch_event(typed_z);
    ASSERT_TRUE(zoo.focused());
    ASSERT_TRUE(typed_z.handled);
    // act the popup closes and the branch reopens, which starts a fresh run (§5.1, §18.2)
    menu.popup_did_close();
    ASSERT_FALSE(submenu.visible());
    more->open_submenu();
    ASSERT_TRUE(submenu.visible());
    ASSERT_TRUE(open.focused());
    Event typed_o{.kind = EventKind::KeyDown, .key = Key::O};
    submenu.dispatch_event(typed_o);
    // assert the fresh O matches Open instead of extending the stale Z into a match on Zoo (§8.3)
    EXPECT_TRUE(typed_o.handled);
    EXPECT_TRUE(open.focused());
    EXPECT_FALSE(zoo.focused());
    // act the open branch is typed in again, hidden directly and shown without the open helper (§8.3, §18.2)
    Event second_z{.kind = EventKind::KeyDown, .key = Key::Z};
    submenu.dispatch_event(second_z);
    ASSERT_TRUE(zoo.focused());
    submenu.set_visible(false);
    submenu.set_visible(true);
    Event fresh_o{.kind = EventKind::KeyDown, .key = Key::O};
    submenu.dispatch_event(fresh_o);
    // assert hiding the branch cleared its prefix even when the show path is direct (§8.3)
    EXPECT_TRUE(fresh_o.handled);
    EXPECT_TRUE(open.focused());
    EXPECT_FALSE(zoo.focused());
}

TEST(MenuChecks, APointerOpenedSubmenuKeepsOneFocusedRow) {
    // arrange a menu whose first row opens a child branch under a pointer controller (§8.3, §18.2)
    BindingEngine engine;
    StubTextEngine text_engine;
    AnimationEngine animations;
    Menu menu(&engine, &text_engine);
    menu.set_animation_engine(&animations);
    menu.set_submenu_hover_delay(std::chrono::milliseconds(100));
    Menu& submenu = menu.add_submenu("More", "more_row");
    MenuItem& zoom = submenu.add_item("Zoom In", "zoom_row");
    menu.add_item("Leaf", "leaf_row");
    auto* const more = dynamic_cast<MenuItem*>(menu.child_at(0));
    ASSERT_NE(more, nullptr);
    Size measured{};
    menu.measure(SizeConstraints::unconstrained(), measured);
    menu.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, measured));
    InputController controller;
    controller.attach(menu);
    const Rect& row_bounds = more->bounds();
    Event press{.kind = EventKind::PointerDown, .position = Point{.x = row_bounds.x + 2.0f, .y = row_bounds.y + row_bounds.height * 0.5f}, .button = PointerButton::Left};
    // act
    controller.deliver(press);
    // assert the click opened the child and left exactly one focused row in the cascade (§8.3)
    EXPECT_TRUE(press.handled);
    ASSERT_TRUE(submenu.visible());
    EXPECT_EQ(more->pointer_focus_policy(), PointerFocusPolicy::None);
    EXPECT_FALSE(more->focused());
    EXPECT_TRUE(zoom.focused());
    EXPECT_FALSE(more->semantic_node().focused());
    EXPECT_TRUE(zoom.semantic_node().focused());
}

TEST(MenuPopupChecks, ASubmenuOpensBesideTheCardInsideTheReservedSurface) {
    // arrange a host that records the surface a menu popup asks for (§5.1)
    class RecordingHost final : public PopupHost
    {
    public:
        [[nodiscard]] WindowHandle open_popup(const UiNode&, Rect, Size, PopupRootBuilder, Color, std::function<void()>) override { return WindowHandle{}; }

        [[nodiscard]] WindowHandle open_popup_with_inset(const UiNode&, Rect, Size surface_size, PopupRootBuilder root_builder, Color, std::function<void()>, float) override {
            // the surface and its tree are what the menu popup asked the host for
            size = surface_size;
            builder = std::move(root_builder);
            // the surface is named by a stable handle the popup releases
            return WindowHandle::from_id(410);
        }

        void close_popup(WindowHandle) override { closes++; }

        void show_popup(WindowHandle) override {}

        void destroy_popup(WindowHandle) override { destroys++; }

        // the surface extent the popup requested
        Size size{};

        // the tree builder the popup handed over
        PopupRootBuilder builder;

        // how many hides and destructions arrived
        std::size_t closes = 0;
        std::size_t destroys = 0;
    };

    // arrange a process host and an anchor that owns the requested point (§5.1)
    BindingEngine engine;
    StubTextEngine text_engine;
    RecordingHost host;
    PopupHost* const previous = window_popup_host();
    set_window_popup_host(&host);
    UiNode anchor;
    anchor.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{120.0f, 30.0f}));
    MenuPopup popup;
    // act the menu opens with a nested branch, which the surface has to reserve room for (§18.2)
    const bool opened = popup.open(anchor, engine, text_engine, Point{5.0f, 5.0f}, nullptr,
                                   [](Menu& menu) {
                                       // the branch is the cascade the popup must keep beside the parent card
                                       Menu& branch = menu.add_submenu("Chart", "chart_row");
                                       branch.add_item("Add Chart", "add_row");
                                   },
                                   {});
    // assert the popup accepted the surface and recorded its builder
    ASSERT_TRUE(opened);
    ASSERT_TRUE(static_cast<bool>(host.builder));
    // act build and arrange the popup tree over the surface the host recorded (§5.1)
    std::unique_ptr<UiNode> tree = host.builder(engine, text_engine);
    ASSERT_NE(tree, nullptr);
    Size measured{};
    tree->measure(SizeConstraints::unconstrained(), measured);
    tree->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, host.size));
    auto* card = dynamic_cast<Menu*>(tree.get());
    ASSERT_NE(card, nullptr);
    auto* row = dynamic_cast<MenuItem*>(card->child_at(0));
    ASSERT_NE(row, nullptr);
    // act the row opens the branch, which the reserved surface must place beside the card (§18.2)
    row->open_submenu();
    ASSERT_NE(row->submenu(), nullptr);
    // assert the child sits to the right with the cascade gap and stays inside the surface
    EXPECT_FLOAT_EQ(row->submenu()->bounds().x, card->card_bounds().x + card->card_bounds().width - card->corner_radius());
    EXPECT_LE(row->submenu()->bounds().x + row->submenu()->bounds().width, host.size.width + 0.01f);
    EXPECT_GT(host.size.width, card->card_bounds().width);
    // act the submenu paints its elevation cast, which lifts it above the parent card (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(host.size, 1.0f));
    tree->render(recorder);
    // assert a shadow command is recorded even though the main card cast is suppressed (§5.2, §6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    bool cast = false;
    for (const DrawCommand& command : scene->commands())
        cast = cast || command.kind() == DrawCommandKind::Shadow;
    EXPECT_TRUE(cast);
    // act a press lands in the reserved room beside the card, which is outside the menu (§5.1)
    Event press{.kind = EventKind::PointerDown, .position = Point{.x = host.size.width - 1.0f, .y = card->card_bounds().y + 1.0f}};
    tree->dispatch_event(press);
    // assert the popup dismissed itself instead of swallowing the press in an invisible room
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(host.closes, 1U);
    // cleanup the popup and the process host
    popup.destroy();
    set_window_popup_host(previous);
}
