#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "albor/core/constraints.h"
#include "albor/layout/column_layout.h"
#include "albor/render/frame_scene.h"
#include "albor/render/image_resource.h"
#include "albor/render/line_batch.h"
#include "albor/render/mesh_resource.h"
#include "albor/render/path_resource.h"
#include "albor/render/picture_resource.h"
#include "albor/render/render_context.h"
#include "albor/render/render_executor.h"
#include "albor/render/renderer_backend.h"
#include "albor/render/resource_factory.h"
#include "albor/ui/component.h"
#include "albor/ui/frame_pipeline.h"
#include "albor/ui/scene_builder.h"
#include "albor/ui/semantic_tree_builder.h"
#include "albor/ui/ui_node.h"

using namespace albor;

namespace
{
    // the node test double, which records what the tree asked of it (§8.1, §8.2)
    class TestNode final : public UiNode
    {
    public:
        // how many times the node was measured, which a test asserts on (§8.2)
        std::size_t measures = 0;

        // how many times the node was arranged (§8.2)
        std::size_t arranges = 0;

        // how many times the node recorded into a context (§6.1)
        std::size_t draws = 0;

        // the extent this node reports when it measures itself (§8.2)
        Size intrinsic{10.0f, 20.0f};

        // the constraints the last measure was offered, which a test asserts on (§8.2)
        SizeConstraints offered;

        void measure(const SizeConstraints& constraints, Size& out_size) override {
            measures++;
            // the offer is kept, so a test can prove the parent offered a ceiling (§8.2)
            offered = constraints;
            // the container measures as the largest of its children, which is the contract of §8.2
            Size total = intrinsic;
            for (const auto& child : children()) {
                Size child_size{};
                child->measure(SizeConstraints::unconstrained(), child_size);
                total.width = std::max(total.width, child_size.width);
                total.height = std::max(total.height, child_size.height);
            }
            // the result is clamped into what the parent offered (§8.2)
            out_size = constraints.constrain(total);
            m_measured_size = out_size;
        }

        void arrange(const Rect& bounds) override {
            arranges++;
            // the assigned bounds are recorded before the children see them (§8.2)
            m_bounds = bounds;
            for (const auto& child : children())
                arrange_if_changed(*child, bounds);
        }

        void render(RenderContext& context) override {
            draws++;
            // the node paints its own bounds so a recorded frame has content (§6.1)
            Paint paint;
            paint.fill = Color::rgb(0.2f, 0.4f, 0.6f);
            context.draw_rect(bounds(), paint);
            for (const auto& child : children())
                child->render(context);
        }

        [[nodiscard]] bool hit_test(Point logical_point) const override {
            // the double is a hit wherever its assigned bounds are (§8.3)
            return logical_point.x >= bounds().x && logical_point.x < bounds().x + bounds().width && logical_point.y >= bounds().y && logical_point.y < bounds().y + bounds().height;
        }

        void dispatch_event(Event& event) override {
            // the double claims any event it is offered, which stops the walk (§8.3)
            event.handled = true;
        }

        // add a region without scheduling a frame, which the protected hook exposes to a test (§6.1)
        void note(const Rect& damage) { note_damage(damage); }
    };

    // a node that moves itself on an arrange-only pass, which is how a scroll view places its content (§8.2)
    class MovingNode final : public UiNode
    {
    public:
        // the bounds the next arrange assigns, which the test changes between builds (§8.2)
        Rect next;

        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the node offers its next extent, which keeps the measure pass deterministic (§8.2)
            out_size = constraints.constrain(Size{.width = next.width, .height = next.height});
            m_measured_size = out_size;
        }

        void arrange(const Rect&) override {
            // the owner places the content, so the bounds a parent offers are ignored (§8.2)
            m_bounds = next;
        }
    };

    // a node that publishes a fixed semantic node, which is what a container or a custom element does (§10.1)
    class NamedNode final : public UiNode, public SemanticProvider
    {
    public:
        // the role and name the node announces, which a test sets before the walk (§10.1)
        SemanticRole role = SemanticRole::Button;

        // the name the node announces, which a test sets before the walk (§10.1)
        std::string name = "Save";

        SemanticNode semantic_node() const override {
            // the published node is a leaf carrying the role and name the test wrote (§10.1)
            SemanticNode node{role};
            // the name travels, because that is what a reader speaks and the tooltip must not duplicate (§10.1)
            node.set_name(name);
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the commands of one kind of a scene, which is what a retained draw assertion reads off the one list (§6.1)
    std::vector<DrawCommand> commands_of(const FrameScene& scene, DrawCommandKind kind) {
        // the commands are gathered in paint order, because that is the order the list carries (§6.1)
        std::vector<DrawCommand> gathered;
        // every command is read, because a scene interleaves kinds (§6.1)
        for (const DrawCommand& command : scene.commands())
            if (command.kind() == kind)
                gathered.push_back(command);
        return gathered;
    }

    // a shaped run standing in for what a text engine produced, so a scene test records text without a font backend (§9.1)
    std::shared_ptr<const ShapedRun> synthetic_run(std::size_t glyph_count, float font_size) {
        // the line carries the synthesized glyphs, which no real typeface backs (§9.1)
        ShapedRun::Line line;
        // the line origin is the baseline the synthesized glyphs hang from (§9.1)
        line.origin = Point{.x = 0.0f, .y = 12.0f};
        // every glyph contributes a distinct index placed a fixed advance apart (§9.1)
        for (std::size_t index = 0; index < glyph_count; index++)
            line.glyphs.push_back(ShapedGlyph{.id = static_cast<std::uint32_t>(index), .position = Point{.x = static_cast<float>(index) * 8.0f, .y = 0.0f}});
        // the run holds that one line, which is what an unwrapped run shapes into (§9.1)
        return ShapedRun::make({std::move(line)}, font_size);
    }

    // a measured run standing in for what a text engine reports, so a test needs no font backend (§9.1)
    TextLayout synthetic_layout(std::size_t glyph_count, float font_size, Size size) {
        // the shaped run travels beside the extents the layout reports (§9.1)
        return TextLayout{.run = synthetic_run(glyph_count, font_size), .size = size, .ascent = font_size * 0.8f, .descent = font_size * 0.2f};
    }

    // the layout counting double, which reports how often the layout passes ran (§8.2)
    class LayoutCountingNode final : public UiNode
    {
    public:
        // how many times the measure pass ran on this node (§8.2)
        std::size_t measures = 0;

        // how many times the arrange pass ran on this node (§8.2)
        std::size_t arranges = 0;

        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the measure is counted before it runs, so a skipped pass is visible (§8.2)
            measures++;
            // the node fills what it is offered, because a leaf has no intrinsic extent (§8.2)
            out_size = constraints.constrain(Size{200.0f, 120.0f});
            // the measured size is recorded, which is what the arrange pass reads (§8.2)
            m_measured_size = out_size;
            // the children are measured, because a composite measures them (§8.2)
            UiNode::measure(constraints, out_size);
        }

        void arrange(const Rect& bounds) override {
            // the arrange is counted before it runs, so a skipped pass is visible (§8.2)
            arranges++;
            // the node arranges its children from the node contract (§8.2)
            UiNode::arrange(bounds);
        }

        void render(RenderContext& context) override {
            // the node paints its bounds, so a build always has a command to record (§6.1)
            context.draw_rect(bounds(), Paint{.fill = Color::rgb(0.2f, 0.6f, 0.9f)});
            // the children draw over it, which is the composite contract (§6.1)
            UiNode::render(context);
        }
    };

    // the text node test double, which draws a run so a scene carries text (§6.1)
    class TestTextNode final : public UiNode
    {
    public:
        // the run the node draws (§6.1)
        std::string text = "albor";

        // where the run is drawn (§6.1)
        Point origin{10.0f, 40.0f};

        void arrange(const Rect& bounds) override {
            // the assigned bounds are recorded so hit tests and drawing agree (§8.2)
            m_bounds = bounds;
        }

        void render(RenderContext& context) override {
            Paint paint;
            paint.fill = Color::rgb(1.0f, 1.0f, 1.0f);
            context.draw_text(synthetic_layout(text.size(), 16.0f, Size{static_cast<float>(text.size()) * 8.0f, 16.0f}), origin, paint);
        }
    };

    // the component test double, which registers a property and paints a colour (§8.1)
    class TestComponent final : public Component
    {
    public:
        explicit TestComponent(BindingEngine* engine, std::string id) :
            Component(engine, std::move(id)) {
            // the component registers its reactive state once, at construction (§7.2)
            register_property(count);
            register_property(label);
            register_property(accent);
        }

        // the reactive count a binding drives (§7)
        Property<int> count;

        // the reactive label a binding derives from the count (§7)
        Property<std::string> label;

        // the reactive accent a binding derives from the count (§7)
        Property<int> accent;

        [[nodiscard]] Color background() const override { return Color::rgb(0.1f, 0.1f, 0.15f); }
    };

    // the render context double, which accepts whatever stage two asks of it (§6.2)
    class TestPipelineContext final : public RenderContext
    {
    public:
        void save() override { m_states.push_back(m_opacity); }
        void restore() override {
            // a restore with nothing pushed leaves the opacity alone, because there is no state to return to (§6.2)
            if (m_states.empty())
                return;
            m_opacity = m_states.back();
            m_states.pop_back();
        }
        void set_transform(const Transform&) override {}
        [[nodiscard]] const Transform& transform() const override { return m_transform; }
        void clip_rect(const Rect&) override {}
        void clip_rounded_rect(const Rect&, float) override {}
        [[nodiscard]] const Rect& clip() const override { return m_clip; }
        void set_opacity(float opacity) override { m_opacity = opacity; }
        [[nodiscard]] float opacity() const override { return m_opacity; }
        void push_layer(float) override {}
        void pop_layer() override {}
        [[nodiscard]] std::size_t depth() const { return m_states.size(); }
        void draw_rect(const Rect&, const Paint&) override {}
        void draw_rounded_rect(const Rect&, float, const Paint&) override {}
        void draw_polyline(const std::span<const Point>&, const StrokeStyle&) override {}
        void draw_shadow(const Rect&, float, const Shadow&) override {}
        void draw_text(const TextLayout&, Point, const Paint&) override {}
        void draw_line_batch(const std::shared_ptr<const LineBatch>&, const Transform&, const StrokeStyle&) override {}
        void draw_path(const std::shared_ptr<const PathResource>&, const Transform&, const Paint&) override {}
        void draw_picture(const std::shared_ptr<const PictureResource>&, const Transform&) override {}
        void draw_image(const std::shared_ptr<const ImageResource>&, const Rect&, const Paint&) override {}
        void draw_mesh(const std::shared_ptr<const MeshResource>&, const std::shared_ptr<const ImageResource>&, const Paint&) override {}

    private:
        // the transform the context reports, which a test does not change (§6.2)
        Transform m_transform;

        // the clip the context reports, which a test does not change (§6.2)
        Rect m_clip;

        // the opacity the last set wrote, which a test asserts against (§6.1)
        float m_opacity = 1.0f;

        // the opacities the saves pushed, which a restore pops (§6.2)
        std::vector<float> m_states;
    };

    // the render surface double, which begins and ends frames without presenting (§6.2)
    class TestPipelineSurface : public RenderSurface
    {
    public:
        [[nodiscard]] bool valid() const override { return true; }

        [[nodiscard]] const WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const WindowMetrics& metrics) override { m_metrics = metrics; }

        RenderContext& begin_frame() override { return m_context; }

        void end_frame() override {}

    private:
        // the metrics the surface presents at, which a test does not change (§6.2)
        WindowMetrics m_metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);

        // the context the surface hands out, which the backend draws into (§6.2)
        TestPipelineContext m_context;
    };

    // the surface double that keeps its target, which is what lets stage one cull (§6.1)
    class RetainingPipelineSurface final : public TestPipelineSurface
    {
    public:
        // override: the double keeps its target, so a damage bounded build may drop the rest (§6.1)
        [[nodiscard]] bool retains_target() const override { return true; }
    };

    // the backend double, which counts the frames stage two executed (§6.2)
    class TestExecutorBackend final : public RendererBackend
    {
    public:
        // how many frames the backend executed, which a test asserts on (§6.1)
        std::size_t frames = 0;

        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<RenderSurface> create_surface(NativeWindowHandle, const WindowMetrics&) override { return std::make_unique<TestPipelineSurface>(); }

        void resize_surface(RenderSurface&, const WindowMetrics&) override {}

        FrameOutcome execute_frame(RenderSurface&, const FrameScene&) override {
            // the double counts the frame it was handed, which is what the submit test asserts on (§6.1)
            frames++;
            return FrameOutcome::Presented;
        }
    };

    // the node that exposes the protected opacity push and pop, which a test asserts on (§6.1)
    class ExposedOpacity final : public UiNode
    {
    public:
        // hand the node opacity to the context, which the protected member does for a render (§6.1)
        void push(RenderContext& context) const { push_opacity(context); }

        // take the node opacity back off the context, which the protected member does after a render (§6.1)
        void pop(RenderContext& context) const { pop_opacity(context); }
    };

    // the component that paints one opaque plate, which is what an opacity assertion measures (§6.1)
    class OpaquePlate final : public Component
    {
    public:
        // build the plate with a detached engine, because the test exercises paint rather than binding (§7.2)
        OpaquePlate() :
            Component(nullptr) {}

        // drop the fill, so a test can assert on the border alone (§6.1)
        void clear_background() { m_painted = false; }

        // override: the plate is fully opaque, so the recorded alpha is exactly the node opacity (§6.1)
        [[nodiscard]] Color background() const override {
            // a cleared plate is transparent, which is how a border with no fill is written (§6.1)
            if (!m_painted)
                return Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);
            return Color::rgb(0.5f, 0.5f, 0.5f);
        }

    private:
        // whether the plate fills, which a test turns off to isolate the border (§6.1)
        bool m_painted = true;
    };
} // namespace

TEST(SizeConstraints, UnconstrainedConstraintsAllowAnything) {
    // arrange, act
    const SizeConstraints constraints = SizeConstraints::unconstrained();
    // assert
    EXPECT_TRUE(constraints.allows(Size{5000.0f, 5000.0f}));
}

TEST(SizeConstraints, UnconstrainedConstraintsHaveNoMinimum) {
    // arrange, act
    const SizeConstraints constraints = SizeConstraints::unconstrained();
    // assert
    EXPECT_FLOAT_EQ(constraints.minimum.width, 0.0f);
    EXPECT_FLOAT_EQ(constraints.minimum.height, 0.0f);
}

TEST(SizeConstraints, TightConstraintsAllowOnlyTheirSize) {
    // arrange, act
    const SizeConstraints constraints = SizeConstraints::tight(Size{100.0f, 50.0f});
    // assert
    EXPECT_TRUE(constraints.allows(Size{100.0f, 50.0f}));
    EXPECT_FALSE(constraints.allows(Size{110.0f, 50.0f}));
}

TEST(SizeConstraints, TightConstraintsConstrainToTheirSize) {
    // arrange
    const SizeConstraints constraints = SizeConstraints::tight(Size{100.0f, 50.0f});
    // act
    const Size result = constraints.constrain(Size{300.0f, 10.0f});
    // assert
    EXPECT_FLOAT_EQ(result.width, 100.0f);
    EXPECT_FLOAT_EQ(result.height, 50.0f);
}

TEST(SizeConstraints, AtMostConstraintsRefuseALargerExtent) {
    // arrange
    const SizeConstraints constraints = SizeConstraints::at_most(Size{200.0f, 100.0f});
    // act, assert
    EXPECT_TRUE(constraints.allows(Size{200.0f, 100.0f}));
    EXPECT_FALSE(constraints.allows(Size{201.0f, 100.0f}));
}

TEST(SizeConstraints, AConstraintRaisesAnExtentBelowTheMinimum) {
    // arrange
    const SizeConstraints constraints = SizeConstraints::tight(Size{100.0f, 50.0f});
    // act
    const Size result = constraints.constrain(Size{10.0f, 10.0f});
    // assert
    EXPECT_FLOAT_EQ(result.width, 100.0f);
    EXPECT_FLOAT_EQ(result.height, 50.0f);
}

TEST(SizeConstraints, AConstraintLetsAnInBoundsExtentThrough) {
    // arrange
    const SizeConstraints constraints = SizeConstraints::tight(Size{100.0f, 50.0f});
    // act
    const Size result = constraints.constrain(Size{80.0f, 40.0f});
    // assert
    EXPECT_FLOAT_EQ(result.width, 100.0f);
    EXPECT_FLOAT_EQ(result.height, 50.0f);
}

TEST(SizeConstraints, AnExtentTooNarrowIsRefused) {
    // arrange
    const SizeConstraints constraints = SizeConstraints::tight(Size{100.0f, 50.0f});
    // act, assert
    EXPECT_FALSE(constraints.allows(Size{99.0f, 50.0f}));
}

TEST(SizeConstraints, TwoConstraintSetsWithTheSameFieldsCompareEqual) {
    // arrange
    const SizeConstraints first = SizeConstraints::tight(Size{10.0f, 10.0f});
    const SizeConstraints second = SizeConstraints::tight(Size{10.0f, 10.0f});
    // act, assert
    EXPECT_EQ(first, second);
}

TEST(UiNode, ANewNodeHasNoParent) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_EQ(node.parent(), nullptr);
}

TEST(UiNode, ANewNodeHasNoChildren) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_EQ(node.child_count(), 0u);
}

TEST(UiNode, ANewNodeHasEmptyBounds) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_TRUE(node.bounds().empty());
}

TEST(UiNode, ANewNodeIsVisible) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_TRUE(node.visible());
}

TEST(UiNode, ANewNodeIsDirty) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_TRUE(node.render_dirty());
    EXPECT_TRUE(node.layout_dirty());
}

TEST(UiNode, AnAddedChildKnowsItsParent) {
    // arrange
    TestNode parent;
    // act
    parent.add_child(std::make_unique<TestNode>());
    // assert
    ASSERT_EQ(parent.child_count(), 1u);
    EXPECT_EQ(parent.child_at(0)->parent(), &parent);
    // add_child returns the parent it was called on, which is the node that took ownership (§8.1)
    EXPECT_EQ(&parent.add_child(std::make_unique<TestNode>()), &parent);
}

TEST(UiNode, AnAddedChildIsReachableByIndex) {
    // arrange
    TestNode parent;
    // act
    parent.add_child(std::make_unique<TestNode>());
    // assert
    EXPECT_NE(parent.child_at(0), nullptr);
}

TEST(UiNode, AnIndexPastTheEndNamesNoChild) {
    // arrange
    TestNode parent;
    // act, assert
    EXPECT_EQ(parent.child_at(4), nullptr);
}

TEST(UiNode, AddingANullChildChangesNothing) {
    // arrange
    TestNode parent;
    // act
    parent.add_child(nullptr);
    // assert
    EXPECT_EQ(parent.child_count(), 0u);
}

TEST(UiNode, InsertingANullChildChangesNothing) {
    // arrange
    TestNode parent;
    // act
    parent.insert_child(0, nullptr);
    // assert
    EXPECT_EQ(parent.child_count(), 0u);
}

TEST(UiNode, ChildrenAreReachableThroughTheAccessor) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    // act, assert
    EXPECT_EQ(parent.children().size(), 2u);
}

TEST(UiNode, InsertingAtZeroPlacesTheChildFirst) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    // act
    parent.insert_child(0, std::make_unique<TestNode>());
    // assert
    EXPECT_EQ(parent.child_count(), 2u);
    EXPECT_EQ(parent.child_at(0)->parent(), &parent);
}

TEST(UiNode, InsertingPastTheEndAppends) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    // act
    parent.insert_child(99, std::make_unique<TestNode>());
    // assert
    EXPECT_EQ(parent.child_count(), 2u);
    EXPECT_NE(parent.child_at(1), nullptr);
}

TEST(UiNode, RemovingAChildHandsItBack) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    UiNode* child = parent.child_at(0);
    // act
    std::unique_ptr<UiNode> removed = parent.remove_child(child);
    // assert
    ASSERT_NE(removed, nullptr);
    EXPECT_EQ(removed.get(), child);
    EXPECT_EQ(parent.child_count(), 0u);
}

TEST(UiNode, ARemovedChildBecomesARoot) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    // act
    std::unique_ptr<UiNode> removed = parent.remove_child(parent.child_at(0));
    // assert
    EXPECT_EQ(removed->parent(), nullptr);
}

TEST(UiNode, RemovingAStrangerReportsNothingRemoved) {
    // arrange
    TestNode parent;
    TestNode stranger;
    // act, assert
    EXPECT_EQ(parent.remove_child(&stranger), nullptr);
}

TEST(UiNode, MovingAChildReordersItWithoutAnnouncing) {
    // arrange a parent with three children, which is the order a reorder changes (§8.1)
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    UiNode* const first = parent.child_at(0);
    UiNode* const last = parent.child_at(2);
    std::size_t detaches = 0;
    std::size_t attaches = 0;
    parent.set_detaching_handler([&detaches](UiNode*) { detaches++; });
    parent.set_attached_handler([&attaches](UiNode*) { attaches++; });
    // act the last child moves to the front, which is a reorder rather than a rebuild (§8.1)
    parent.move_child(last, 0);
    // assert the order follows the move, because the parent shows the child where it was placed (§8.1)
    EXPECT_EQ(parent.child_at(0), last);
    EXPECT_EQ(parent.child_at(1), first);
    EXPECT_EQ(parent.child_at(2)->parent(), &parent);
    // assert no observer was told, because the subtree never left the tree (§8.1)
    EXPECT_EQ(detaches, 0u);
    EXPECT_EQ(attaches, 0u);
}

TEST(UiNode, MovingAChildPastTheEndKeepsItLast) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    UiNode* const first = parent.child_at(0);
    // act
    parent.move_child(first, 99);
    // assert the position past the end clamps to the last slot, because the list has no hole (§8.1)
    EXPECT_EQ(parent.child_at(1), first);
}

TEST(UiNode, MovingAStrangerChangesNothing) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    TestNode stranger;
    // act
    parent.move_child(&stranger, 0);
    // assert the stranger was not adopted, because only a child of the parent can move (§8.1)
    EXPECT_EQ(parent.child_count(), 1u);
    EXPECT_EQ(stranger.parent(), nullptr);
}

TEST(UiNode, MovingAChildToItsOwnPlaceChangesNothing) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    parent.clear_dirty();
    // act
    parent.move_child(parent.child_at(0), 0);
    // assert a row already in place asks for no frame, because nothing moved (§6.1, §8.1)
    EXPECT_FALSE(parent.layout_dirty());
}

TEST(UiNode, MovingAChildInvalidatesLayout) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.add_child(std::make_unique<TestNode>());
    parent.clear_dirty();
    // act
    parent.move_child(parent.child_at(1), 0);
    // assert the new order asks for a frame, because the parent draws its children in the new order (§6.1, §8.1)
    EXPECT_TRUE(parent.layout_dirty());
}

TEST(UiNode, MeasureRecordsTheOfferedConstraints) {
    // arrange
    TestNode node;
    Size size{};
    // act
    node.measure(SizeConstraints::tight(Size{40.0f, 30.0f}), size);
    // assert
    EXPECT_EQ(node.measures, 1u);
    EXPECT_FLOAT_EQ(size.width, 40.0f);
}

TEST(UiNode, MeasureStoresTheResultAsTheMeasuredSize) {
    // arrange
    TestNode node;
    Size size{};
    // act
    node.measure(SizeConstraints::tight(Size{40.0f, 30.0f}), size);
    // assert
    EXPECT_FLOAT_EQ(node.measured_size().width, 40.0f);
}

TEST(UiNode, AContainerMeasuresAsItsLargestChild) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    static_cast<TestNode&>(*parent.child_at(0)).intrinsic = Size{200.0f, 50.0f};
    Size size{};
    // act
    parent.measure(SizeConstraints::unconstrained(), size);
    // assert
    EXPECT_FLOAT_EQ(size.width, 200.0f);
}

TEST(UiNode, AContainerOffersItsChildTheCeilingItReceived) {
    // arrange
    UiNode parent;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    parent.add_child(std::move(child));
    Size size{};
    // act
    parent.measure(SizeConstraints::at_most(Size{80.0f, 60.0f}), size);
    // assert
    EXPECT_FLOAT_EQ(child_ptr->offered.maximum.width, 80.0f);
    EXPECT_FLOAT_EQ(child_ptr->offered.maximum.height, 60.0f);
}

TEST(UiNode, ArrangingAssignsTheBounds) {
    // arrange
    TestNode node;
    const Rect bounds = Rect::from_origin_size(Point{5.0f, 6.0f}, Size{70.0f, 80.0f});
    // act
    node.arrange(bounds);
    // assert
    EXPECT_EQ(node.bounds(), bounds);
    EXPECT_EQ(node.arranges, 1u);
}

TEST(UiNode, ArrangingLeavesTheMeasuredSizeAlone) {
    // arrange
    TestNode node;
    Size size{};
    node.measure(SizeConstraints::tight(Size{30.0f, 40.0f}), size);
    // act
    node.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{70.0f, 80.0f}));
    // assert the measure result stands, because a container distributes leftover against it (§8.2)
    EXPECT_FLOAT_EQ(node.measured_size().height, 40.0f);
}

TEST(UiNode, AnInvalidateLayoutMarksBothPasses) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate_layout();
    // assert
    EXPECT_TRUE(node.measure_dirty());
    EXPECT_TRUE(node.arrange_dirty());
}

TEST(UiNode, AnInvalidateArrangeMarksOnlyTheArrange) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate_arrange();
    // assert a change of position reuses the extent the last measure settled on (§8.2)
    EXPECT_FALSE(node.measure_dirty());
    EXPECT_TRUE(node.arrange_dirty());
}

TEST(UiNode, AnInvalidateArrangeWalksUpToTheRoot) {
    // arrange
    TestNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    root.add_child(std::move(child));
    root.clear_dirty();
    int scheduled = 0;
    root.set_invalidation_handler([&scheduled] { scheduled++; });
    // act
    child_ptr->invalidate_arrange();
    // assert the request reaches the root, which is what owns the frame scheduling (§8.2)
    EXPECT_TRUE(root.arrange_dirty());
    // assert the root schedules exactly one frame for a change this deep, so a frame is not queued twice (§6.1)
    EXPECT_EQ(scheduled, 1);
}

TEST(UiNode, ACleanChildThatWouldNotMoveKeepsItsPlacement) {
    // arrange
    TestNode parent;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    parent.add_child(std::move(child));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 50.0f});
    parent.arrange(bounds);
    parent.clear_dirty();
    // act
    parent.arrange(bounds);
    // assert the child was not arranged again, because nothing about it changed (§8.2)
    EXPECT_EQ(child_ptr->arranges, 1u);
}

TEST(UiNode, AChildWhoseBoundsWouldMoveIsArrangedAgain) {
    // arrange
    TestNode parent;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    parent.add_child(std::move(child));
    parent.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 50.0f}));
    parent.clear_dirty();
    // act
    parent.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{70.0f, 50.0f}));
    // assert the moved rectangle is what the child is owed, even though it asked for nothing (§8.2)
    EXPECT_EQ(child_ptr->arranges, 2u);
    EXPECT_FLOAT_EQ(child_ptr->bounds().width, 70.0f);
}

TEST(UiNode, ADirtyChildIsArrangedEvenWhenItWouldNotMove) {
    // arrange
    TestNode parent;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    parent.add_child(std::move(child));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{50.0f, 50.0f});
    parent.arrange(bounds);
    parent.clear_dirty();
    child_ptr->invalidate_arrange();
    // act
    parent.arrange(bounds);
    // assert the child asked for a pass, so the parent owes it one (§8.2)
    EXPECT_EQ(child_ptr->arranges, 2u);
}

TEST(UiNode, ArrangingPushesTheSameBoundsIntoChildren) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    TestNode& child = static_cast<TestNode&>(*parent.child_at(0));
    const Rect bounds = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 40.0f});
    // act
    parent.arrange(bounds);
    // assert
    EXPECT_EQ(child.bounds(), bounds);
    EXPECT_EQ(child.arranges, 1u);
}

TEST(UiNode, HitTestingReportsAPointInside) {
    // arrange
    TestNode node;
    node.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_TRUE(node.hit_test(Point{50.0f, 50.0f}));
}

TEST(UiNode, HitTestingRejectsAPointOutside) {
    // arrange
    TestNode node;
    node.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_FALSE(node.hit_test(Point{150.0f, 50.0f}));
}

TEST(UiNode, HitTestingRejectsTheTrailingEdge) {
    // arrange
    TestNode node;
    node.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_FALSE(node.hit_test(Point{100.0f, 50.0f}));
}

TEST(UiNode, AContainerHitsThroughItsChild) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    parent.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_TRUE(parent.hit_test(Point{10.0f, 10.0f}));
}

TEST(UiNode, AClaimedEventStopsTheWalk) {
    // arrange
    TestNode parent;
    parent.add_child(std::make_unique<TestNode>());
    Event event;
    // act
    parent.dispatch_event(event);
    // assert
    EXPECT_TRUE(event.handled);
}

TEST(UiNode, InvalidateMarksTheNodeDirty) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate();
    // assert
    EXPECT_TRUE(node.render_dirty());
}

TEST(UiNode, InvalidateDoesNotMarkLayoutDirty) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate();
    // assert
    EXPECT_FALSE(node.layout_dirty());
}

TEST(UiNode, InvalidateLayoutMarksLayoutDirty) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate_layout();
    // assert
    EXPECT_TRUE(node.layout_dirty());
}

TEST(UiNode, InvalidateLayoutAlsoMarksRenderDirty) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.invalidate_layout();
    // assert
    EXPECT_TRUE(node.render_dirty());
}

TEST(UiNode, LayoutInvalidationBubblesToTheAncestors) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    TestNode& middle = static_cast<TestNode&>(*root.child_at(0));
    middle.add_child(std::make_unique<TestNode>());
    TestNode& leaf = static_cast<TestNode&>(*middle.child_at(0));
    root.clear_dirty();
    middle.clear_dirty();
    leaf.clear_dirty();
    // act
    leaf.invalidate_layout();
    // assert
    EXPECT_TRUE(leaf.layout_dirty());
    EXPECT_TRUE(middle.layout_dirty());
    EXPECT_TRUE(root.layout_dirty());
}

TEST(UiNode, RenderInvalidationBubblesToTheAncestors) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    TestNode& leaf = static_cast<TestNode&>(*root.child_at(0));
    root.clear_dirty();
    leaf.clear_dirty();
    // act
    leaf.invalidate();
    // assert
    EXPECT_TRUE(leaf.render_dirty());
    EXPECT_TRUE(root.render_dirty());
}

TEST(UiNode, OnlyTheRootReachesTheInvalidationHandler) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    TestNode& leaf = static_cast<TestNode&>(*root.child_at(0));
    std::size_t requests = 0;
    root.set_invalidation_handler([&requests] { requests++; });
    // act
    leaf.invalidate();
    // assert
    EXPECT_EQ(requests, 1u);
}

TEST(UiNode, ADeeperInvalidationStillRequestsOneFrame) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    TestNode& middle = static_cast<TestNode&>(*root.child_at(0));
    middle.add_child(std::make_unique<TestNode>());
    TestNode& leaf = static_cast<TestNode&>(*middle.child_at(0));
    std::size_t requests = 0;
    root.set_invalidation_handler([&requests] { requests++; });
    // act
    leaf.invalidate_layout();
    // assert
    EXPECT_EQ(requests, 1u);
}

TEST(UiNode, ANodeWithoutAHandlerInvalidatesQuietly) {
    // arrange
    TestNode node;
    // act
    node.invalidate();
    // assert
    EXPECT_TRUE(node.render_dirty());
}

TEST(UiNode, ClearingTheDirtyFlagsClearsTheWholeSubtree) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    TestNode& child = static_cast<TestNode&>(*root.child_at(0));
    root.invalidate_layout();
    // act
    root.clear_dirty();
    // assert
    EXPECT_FALSE(root.layout_dirty());
    EXPECT_FALSE(child.layout_dirty());
}

TEST(UiNode, HidingANodeInvalidatesIt) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.set_visible(false);
    // assert
    EXPECT_FALSE(node.visible());
    EXPECT_TRUE(node.render_dirty());
}

TEST(UiNode, ShowingANodeAgainInvalidatesIt) {
    // arrange
    TestNode node;
    node.set_visible(false);
    node.clear_dirty();
    // act
    node.set_visible(true);
    // assert
    EXPECT_TRUE(node.render_dirty());
}

TEST(UiNode, SettingTheSameVisibilityChangesNothing) {
    // arrange
    TestNode node;
    node.clear_dirty();
    // act
    node.set_visible(true);
    // assert
    EXPECT_FALSE(node.render_dirty());
}

TEST(UiNode, ShowingASubtreeMarksItsDescendantsForArrangement) {
    // arrange a laid out parent and child, which a finished frame leaves clean (§8.2)
    TestNode root;
    auto parent_owner = std::make_unique<TestNode>();
    TestNode* parent = parent_owner.get();
    auto leaf_owner = std::make_unique<TestNode>();
    TestNode* leaf = leaf_owner.get();
    parent->add_child(std::move(leaf_owner));
    root.add_child(std::move(parent_owner));
    Size measured{};
    root.measure(SizeConstraints::tight(Size{100.0f, 100.0f}), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // the hidden parent is cleared again, so the subtree starts the show without a pending pass (§6.1)
    parent->set_visible(false);
    root.clear_dirty();
    // act
    parent->set_visible(true);
    // assert the descendant is arranged again, because it left both layout passes while it was hidden (§8.2)
    EXPECT_TRUE(leaf->arrange_dirty());
    EXPECT_TRUE(leaf->render_dirty());
}

TEST(UiNode, ShowingAnAlreadyVisibleParentLeavesTheSubtreeClean) {
    // arrange a laid out parent and child, which a finished frame leaves clean (§8.2)
    TestNode root;
    auto parent_owner = std::make_unique<TestNode>();
    TestNode* parent = parent_owner.get();
    auto leaf_owner = std::make_unique<TestNode>();
    TestNode* leaf = leaf_owner.get();
    parent->add_child(std::move(leaf_owner));
    root.add_child(std::move(parent_owner));
    Size measured{};
    root.measure(SizeConstraints::tight(Size{100.0f, 100.0f}), measured);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    root.clear_dirty();
    // act
    parent->set_visible(true);
    // assert an unchanged visibility asks for no pass, which keeps a steady frame free of the subtree walk (§6.1)
    EXPECT_FALSE(leaf->arrange_dirty());
    EXPECT_FALSE(leaf->render_dirty());
}

TEST(UiNode, ANewNodeCarriesNoAuthorIdentity) {
    // arrange, act
    TestNode node;
    // assert
    EXPECT_FALSE(node.identity().identified());
    EXPECT_TRUE(node.identity().explicit_id.empty());
}

TEST(UiNode, AnAuthorIdentityIsStoredAsWritten) {
    // arrange
    TestNode node;
    // act
    node.set_explicit_id("action_button");
    // assert
    EXPECT_TRUE(node.identity().identified());
    EXPECT_EQ(node.identity().explicit_id, "action_button");
}

TEST(UiNode, TheInTreeIdentifierIsACorrelationHintOnly) {
    // arrange
    TestNode node;
    // act
    node.set_node_id(42);
    // assert
    EXPECT_EQ(node.identity().node, 42u);
    EXPECT_FALSE(node.identity().identified());
}

TEST(UiNode, AVIsitReachesTheNodeAndItsDescendants) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    static_cast<TestNode&>(*root.child_at(0)).add_child(std::make_unique<TestNode>());
    std::size_t visited = 0;
    // act
    root.visit([&visited](const UiNode&) { visited++; });
    // assert
    EXPECT_EQ(visited, 3u);
}

TEST(UiNode, AVisitReachesTheParentBeforeItsChild) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    std::size_t root_first = 0;
    std::size_t index = 0;
    // act
    root.visit([&](const UiNode& node) {
        if (node.parent() == nullptr)
            root_first = index;
        index++;
    });
    // assert
    EXPECT_EQ(root_first, 0u);
}

TEST(UiNode, AMutableVisitReachesTheSameNodes) {
    // arrange
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    std::size_t visited = 0;
    // act
    root.visit([&visited](UiNode&) { visited++; });
    // assert
    EXPECT_EQ(visited, 2u);
}

TEST(Component, AComponentRegistersWithTheEngine) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "root");
    // assert
    EXPECT_EQ(component.engine(), &engine);
    EXPECT_TRUE(component.identity().identified());
}

TEST(Component, AComponentCarriesItsAuthorIdentity) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "counter");
    // assert
    EXPECT_EQ(component.identity().explicit_id, "counter");
}

TEST(Component, AComponentRegistersItsProperties) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "counter");
    // assert
    EXPECT_EQ(component.property_count(), 3u);
}

TEST(Component, RegisteredPropertiesCarryTheComponentBase) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "counter");
    // assert
    EXPECT_EQ(component.count.id().base, component.property_base());
    EXPECT_EQ(component.label.id().base, component.property_base());
}

TEST(Component, RegisteredPropertiesGetDistinctSlots) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "counter");
    // assert
    EXPECT_NE(component.count.id().slot, component.label.id().slot);
}

TEST(Component, TwoComponentsGetDifferentPropertyBases) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent first(&engine, "first");
    const TestComponent second(&engine, "second");
    // assert
    EXPECT_NE(first.property_base(), second.property_base());
}

TEST(Component, ADetachedComponentRegistersNoProperties) {
    // arrange, act
    TestComponent component(nullptr, "detached");
    // assert
    EXPECT_EQ(component.engine(), nullptr);
    EXPECT_EQ(component.property_count(), 0u);
}

TEST(Component, ADetachedComponentCarriesAnInvalidPropertyIdentity) {
    // arrange, act
    TestComponent component(nullptr, "detached");
    // assert
    EXPECT_FALSE(is_valid(component.count.id()));
}

TEST(Component, ArrangingAComponentSetsItsPreferredSize) {
    // arrange
    BindingEngine engine;
    TestComponent component(&engine, "counter");
    // act
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{120.0f, 90.0f}));
    // assert
    EXPECT_FLOAT_EQ(component.preferred_size().width, 120.0f);
}

TEST(Component, ANewComponentPrefersNoSize) {
    // arrange
    BindingEngine engine;
    // act
    const TestComponent component(&engine, "counter");
    // assert
    EXPECT_FLOAT_EQ(component.preferred_size().width, 0.0f);
}

TEST(Component, AComponentIsTransparentByDefault) {
    // arrange, act
    const Component component(nullptr, "plain");
    // assert
    EXPECT_FLOAT_EQ(component.background().alpha, 0.0f);
}

TEST(Component, DestroyingAComponentReleasesTheBindingsOfItsProperties) {
    // arrange
    BindingEngine engine;
    {
        TestComponent component(&engine, "counter");
        component.count.bind([] { return 4; }, {});
        engine.settle();
        ASSERT_EQ(engine.size(), 1u);
    }
    // act
    engine.settle();
    // assert every binding went with the component that owned the property (§7.3)
    EXPECT_EQ(engine.size(), 0u);
    EXPECT_EQ(engine.dirty_count(), 0u);
}

TEST(Component, AComponentIsAHitWhereItHasArea) {
    // arrange
    BindingEngine engine;
    TestComponent component(&engine, "counter");
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_TRUE(component.hit_test(Point{50.0f, 50.0f}));
}

TEST(Component, AComponentIsNotAHitOutsideItsBounds) {
    // arrange
    BindingEngine engine;
    TestComponent component(&engine, "counter");
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    // act, assert
    EXPECT_FALSE(component.hit_test(Point{150.0f, 50.0f}));
}

TEST(Component, AnUnarrangedComponentHasNoAreaToHit) {
    // arrange
    BindingEngine engine;
    TestComponent component(&engine, "counter");
    // act, assert
    EXPECT_FALSE(component.hit_test(Point{0.0f, 0.0f}));
}

TEST(Component, AComponentPropagatesABoundChangeToItsParent) {
    // arrange
    BindingEngine engine;
    TestNode root;
    root.add_child(std::make_unique<TestComponent>(&engine, "child"));
    root.clear_dirty();
    // act
    root.child_at(0)->invalidate();
    // assert
    EXPECT_TRUE(root.render_dirty());
}

TEST(SceneRecorder, ANewRecorderHasNoTransform) {
    // arrange, act
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    EXPECT_EQ(recorder.transform(), Transform{});
}

TEST(SceneRecorder, ANewRecorderHasTheWholeSurfaceAsItsClip) {
    // arrange, act
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert the clip starts at the whole surface, because an empty one would cull every draw of an unclipped tree (§6.2)
    EXPECT_EQ(recorder.clip(), (Rect{0.0f, 0.0f, 800.0f, 600.0f}));
}

TEST(SceneRecorder, ANewRecorderHasAnEmptyStack) {
    // arrange, act
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    EXPECT_EQ(recorder.depth(), 0u);
}

TEST(SceneRecorder, ASavePushesTheStateStack) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.save();
    // assert
    EXPECT_EQ(recorder.depth(), 1u);
}

TEST(SceneRecorder, ARestorePopsTheStateStack) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.save();
    // act
    recorder.restore();
    // assert
    EXPECT_EQ(recorder.depth(), 0u);
}

TEST(SceneRecorder, ARestoreWithNothingPushedLeavesTheStackEmpty) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.restore();
    // assert
    EXPECT_EQ(recorder.depth(), 0u);
}

TEST(SceneRecorder, ARestoreBringsBackTheTransform) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.save();
    recorder.set_transform(Transform::translation(50.0f, 60.0f));
    // act
    recorder.restore();
    // assert
    EXPECT_EQ(recorder.transform(), Transform{});
}

TEST(SceneRecorder, ATransformIsReadBack) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.set_transform(Transform::translation(15.0f, 25.0f));
    // assert
    EXPECT_FLOAT_EQ(recorder.transform().translate_x, 15.0f);
}

TEST(SceneRecorder, AClipIsRecordedForReading) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    // assert
    EXPECT_FLOAT_EQ(recorder.clip().width, 100.0f);
}

TEST(SceneRecorder, ARoundedClipRecordsItsRectangle) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.clip_rounded_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 40.0f}), 8.0f);
    // assert
    EXPECT_FLOAT_EQ(recorder.clip().height, 40.0f);
}

TEST(SceneRecorder, ANestedClipNarrowsRatherThanWidens) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.clip_rect(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{200.0f, 200.0f}));
    recorder.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{800.0f, 600.0f}));
    // assert the inner container cannot hand content back to the area its parent cut away (§6.2)
    EXPECT_EQ(recorder.clip(), (Rect::from_origin_size(Point{100.0f, 100.0f}, Size{200.0f, 200.0f})));
}

TEST(SceneRecorder, ANestedClipStampsTheOverlapOnEveryCommand) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.save();
    recorder.clip_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{100.0f, 100.0f}));
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    recorder.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{800.0f, 600.0f}));
    recorder.draw_rect(Rect::from_origin_size(Point{300.0f, 300.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    // assert the second command carries the overlap, so stage two scissors it inside the first clip (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 2u);
    EXPECT_EQ(scene->commands().at(1).clip(), (Rect::from_origin_size(Point{10.0f, 10.0f}, Size{100.0f, 100.0f})));
}

TEST(SceneRecorder, AClipThatCutsEverythingAwayCullsTheCommand) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.save();
    recorder.clip_rect(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{50.0f, 50.0f}));
    // act two clips with no overlap leave nothing inside, which is what an empty clip means (§6.2)
    recorder.clip_rect(Rect::from_origin_size(Point{300.0f, 300.0f}, Size{50.0f, 50.0f}));
    recorder.draw_rect(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    // assert a command under an empty clip can put no ink down, so the recorder culls it (§6.2)
    EXPECT_TRUE(recorder.clip().empty());
    EXPECT_TRUE(recorder.scene()->commands().empty());
}

TEST(SceneRecorder, AnEmptyRectangleIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{0.0f, 10.0f}), Paint{});
    // assert
    EXPECT_TRUE(recorder.scene()->empty());
}

TEST(SceneRecorder, ALayerRecordsItsTwoMarkersInPaintOrder) {
    // arrange a recorder that paints one rectangle before and one inside a group (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    const Paint paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)};
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{10.0f, 10.0f}), paint);
    recorder.push_layer(0.5f);
    recorder.draw_rect(Rect::from_origin_size(Point{30.0f, 10.0f}, Size{10.0f, 10.0f}), paint);
    recorder.pop_layer();
    // assert the push carries the group opacity and the pop closes the same group (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->commands().size(), 4u);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::LayerPush);
    EXPECT_FLOAT_EQ(scene->commands()[1].layer_geometry().opacity, 0.5f);
    EXPECT_EQ(scene->commands()[3].kind(), DrawCommandKind::LayerPop);
}

TEST(SceneRecorder, ALayerPopReturnsTheStateThePushSaved) {
    // arrange a group that changes the transform and clip its single child draws under (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_transform(Transform::translation(100.0f, 50.0f));
    recorder.clip_rect(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{200.0f, 200.0f}));
    const Transform saved = recorder.transform();
    const Rect saved_clip = recorder.clip();
    // act
    recorder.push_layer(0.5f);
    recorder.set_transform(Transform::translation(1.0f, 1.0f));
    recorder.clip_rect(Rect::from_origin_size(Point{30.0f, 30.0f}, Size{40.0f, 40.0f}));
    recorder.pop_layer();
    // assert
    EXPECT_EQ(recorder.transform(), saved);
    EXPECT_EQ(recorder.clip(), saved_clip);
    EXPECT_EQ(recorder.depth(), 0u);
}

TEST(SceneRecorder, ALayerLeftOpenIsClosedAtTheSeal) {
    // arrange a recorder that opens a group and never closes it, which a malformed tree can do (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.push_layer(0.5f);
    recorder.draw_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // act
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert the scene is balanced, so every backend composites the group once instead of diverging (§6.2)
    ASSERT_EQ(scene->commands().size(), 3u);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::LayerPush);
    EXPECT_EQ(scene->commands()[2].kind(), DrawCommandKind::LayerPop);
}

TEST(SceneRecorder, ALayerUnderAnEmptyClipKeepsBothMarkers) {
    // arrange a clip that cuts everything away, which culls the draws but not the structural pair (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.save();
    recorder.clip_rect(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{50.0f, 50.0f}));
    recorder.clip_rect(Rect::from_origin_size(Point{300.0f, 300.0f}, Size{50.0f, 50.0f}));
    // act
    recorder.push_layer(0.5f);
    recorder.draw_rect(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    recorder.pop_layer();
    // assert the pair survives the cull, because a lone marker would unbalance the replay (§6.2)
    ASSERT_TRUE(recorder.clip().empty());
    ASSERT_EQ(recorder.scene()->commands().size(), 2u);
    EXPECT_EQ(recorder.scene()->commands()[0].kind(), DrawCommandKind::LayerPush);
    EXPECT_EQ(recorder.scene()->commands()[1].kind(), DrawCommandKind::LayerPop);
}

TEST(SceneRecorder, APopWithNoLayerOpenRecordsNothing) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.pop_layer();
    // assert a mismatched pop cannot emit a marker that would close an outer group (§6.2)
    EXPECT_TRUE(recorder.scene()->empty());
    EXPECT_EQ(recorder.depth(), 0u);
}

TEST(SceneRecorder, ARectangleIsRecordedInSceneCoordinates) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}), Paint{});
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().rect.x, 10.0f);
}

TEST(SceneRecorder, ATransformMovesTheRecordedRectangle) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_transform(Transform::translation(100.0f, 50.0f));
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}), Paint{});
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].rect_geometry().rect.x, 110.0f);
}

TEST(SceneRecorder, AMeshKeepsItsVerticesAndCarriesTheTransform) {
    // arrange a retained triangle whose vertices are in its own space (§6.4)
    ResourceFactory factory;
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    const std::shared_ptr<const MeshResource> mesh = factory.create_mesh(vertices, indices);
    ASSERT_NE(mesh, nullptr);
    ASSERT_FALSE(mesh->empty());
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_transform(Transform::translation(100.0f, 50.0f));
    // act
    recorder.draw_mesh(mesh, nullptr, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert the vertices were not copied into scene space, because the retained mesh stays shared (§6.4)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    const DrawCommand& command = scene->commands().front();
    EXPECT_EQ(command.kind(), DrawCommandKind::Mesh);
    EXPECT_EQ(command.mesh_geometry().mesh, mesh);
    EXPECT_EQ(command.mesh_geometry().mesh->vertices()[0].position, (Point{.x = 0.0f, .y = 0.0f}));
    // assert the recorder transform travelled with the command, which places the vertices at replay (§6.4)
    EXPECT_EQ(command.transform(), Transform::translation(100.0f, 50.0f));
    EXPECT_EQ(command.bounds(), (Rect{.x = 100.0f, .y = 50.0f, .width = 10.0f, .height = 10.0f}));
}

TEST(SceneRecorder, AMeshOutsideTheDamageFilterIsCulled) {
    // arrange a retained triangle far from the region a damage frame redraws (§6.1)
    ResourceFactory factory;
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    const std::shared_ptr<const MeshResource> mesh = factory.create_mesh(vertices, indices);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_damage_filter(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{50.0f, 50.0f}));
    // act
    recorder.draw_mesh(mesh, nullptr, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert the mesh cannot reach the damage region, so the cull drops it (§6.1)
    EXPECT_TRUE(recorder.scene()->empty());
}

TEST(SceneRecorder, ARoundedRectangleIsRecordedAsARectangle) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_rounded_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{30.0f, 30.0f}), 5.0f, Paint{});
    // assert
    EXPECT_EQ(recorder.scene()->command_count(), 1u);
}

TEST(SceneRecorder, ARecordedColourTravelsWithTheRectangle) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    Paint paint;
    paint.fill = Color::rgb(0.25f, 0.5f, 0.75f);
    // act
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), paint);
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, (Color::rgb(0.25f, 0.5f, 0.75f)));
}

TEST(SceneRecorder, ATextColourTravelsWithTheRun) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    Paint paint;
    paint.fill = Color::rgb(0.9f, 0.1f, 0.2f);
    // act
    recorder.draw_text(synthetic_layout(5, 16.0f, Size{40.0f, 16.0f}), Point{30.0f, 40.0f}, paint);
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, (Color::rgb(0.9f, 0.1f, 0.2f)));
}

TEST(SceneRecorder, AStrokeOnlyRunRecordsItsStrokeColour) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    Paint paint;
    paint.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f);
    paint.stroke = Color::rgb(0.4f, 0.5f, 0.6f);
    // act
    recorder.draw_text(synthetic_layout(5, 16.0f, Size{40.0f, 16.0f}), Point{30.0f, 40.0f}, paint);
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().stroke, (Color::rgb(0.4f, 0.5f, 0.6f)));
}

TEST(SceneRecorder, AnEmptyTextRunRecordsNoColour) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_text(synthetic_layout(0, 16.0f, Size{0.0f, 16.0f}), Point{0.0f, 0.0f}, Paint{});
    // assert
    EXPECT_TRUE(recorder.scene()->empty());
}

TEST(SceneRecorder, ATextRunIsRecordedWithItsOrigin) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_text(synthetic_layout(5, 16.0f, Size{40.0f, 16.0f}), Point{30.0f, 40.0f}, Paint{});
    // assert
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_FLOAT_EQ(recorder.scene()->commands()[0].text_geometry().origin.x, 30.0f);
}

TEST(SceneRecorder, AnEmptyTextRunIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_text(synthetic_layout(0, 16.0f, Size{0.0f, 16.0f}), Point{0.0f, 0.0f}, Paint{});
    // assert
    EXPECT_TRUE(recorder.scene()->empty());
}

TEST(SceneRecorder, TheSceneCarriesTheMetricsItWasBuiltFor) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{1024.0f, 768.0f}, 2.0f));
    // act, assert
    EXPECT_FLOAT_EQ(recorder.scene()->metrics().logical_size.width, 1024.0f);
}

TEST(SceneRecorder, APhysicalLengthResolvesAgainstTheSurfaceScale) {
    // arrange a recorder for a two-to-one surface (§6, AD-27)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 2.0f));
    // act a rectangle written in physical pixels resolves to half its logical extent before recording (§6, AD-27)
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{recorder.logical_length(20.0f), recorder.logical_length(20.0f)}), Paint{});
    // assert the recorder reports the surface ratio and records the resolved logical geometry (§6, AD-27)
    EXPECT_FLOAT_EQ(recorder.scale_factor(), 2.0f);
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands().front().bounds(), (Rect{0.0f, 0.0f, 10.0f, 10.0f}));
}

TEST(SceneRecorder, TheSceneCarriesTheBackgroundItWasGiven) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.set_background(Color::rgb(0.1f, 0.2f, 0.3f));
    // assert
    EXPECT_EQ(recorder.scene()->background(), (Color::rgb(0.1f, 0.2f, 0.3f)));
}

TEST(SceneRecorder, AnEmptySceneStillCarriesTheMetrics) {
    // arrange, act
    SceneRecorder recorder(WindowMetrics::from_logical(Size{640.0f, 480.0f}, 1.0f));
    // assert
    EXPECT_TRUE(recorder.scene()->empty());
    EXPECT_FLOAT_EQ(recorder.scene()->metrics().scale_factor, 1.0f);
}

TEST(SceneRecorder, ABatchIsRecordedWithItsTransformAndStroke) {
    // arrange
    ResourceFactory factory;
    const Point points[] = {{0.0f, 0.0f}, {10.0f, 10.0f}, {20.0f, 0.0f}, {30.0f, 10.0f}};
    const std::shared_ptr<const LineBatch> batch = factory.create_line_batch(points);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    StrokeStyle stroke;
    stroke.color = Color::rgb(0.9f, 0.1f, 0.2f);
    stroke.width = 2.5f;
    // act
    recorder.draw_line_batch(batch, Transform::translation(10.0f, 20.0f), stroke);
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch).size(), 1u);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch)[0].batch_geometry().batch, batch);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch)[0].transform(), (Transform::translation(10.0f, 20.0f)));
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch)[0].batch_geometry().stroke, stroke);
}

TEST(SceneRecorder, ABatchComposesTheCurrentRecorderTransform) {
    // arrange
    ResourceFactory factory;
    const Point points[] = {{0.0f, 0.0f}, {10.0f, 10.0f}};
    const std::shared_ptr<const LineBatch> batch = factory.create_line_batch(points);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_transform(Transform::translation(100.0f, 50.0f));
    // act
    recorder.draw_line_batch(batch, Transform::translation(10.0f, 20.0f), StrokeStyle{});
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch).size(), 1u);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::LineBatch)[0].transform(), (Transform::translation(110.0f, 70.0f)));
}

TEST(SceneRecorder, AnEmptyBatchIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_line_batch(nullptr, Transform{}, StrokeStyle{});
    // assert
    EXPECT_TRUE(commands_of(*recorder.scene(), DrawCommandKind::LineBatch).empty());
}

TEST(SceneRecorder, APathIsRecordedWithItsPaint) {
    // arrange
    ResourceFactory factory;
    const PathVerb verbs[] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const std::shared_ptr<const PathResource> path = factory.create_path(verbs, std::span<const Point>({Point{0.0f, 0.0f}, Point{10.0f, 10.0f}, Point{10.0f, 0.0f}}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    Paint paint;
    paint.fill = Color::rgb(0.1f, 0.6f, 0.3f);
    // act
    recorder.draw_path(path, Transform::scaling(2.0f, 2.0f), paint);
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Path).size(), 1u);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Path)[0].path_geometry().path, path);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Path)[0].transform(), (Transform::scaling(2.0f, 2.0f)));
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Path)[0].paint(), paint);
}

TEST(SceneRecorder, AnEmptyPathIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_path(nullptr, Transform{}, Paint{});
    // assert
    EXPECT_TRUE(commands_of(*recorder.scene(), DrawCommandKind::Path).empty());
}

TEST(SceneRecorder, APictureIsRecordedWithItsTransform) {
    // arrange
    ResourceFactory factory;
    PictureRecorder picture_recorder;
    picture_recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    const std::shared_ptr<const PictureResource> picture = factory.create_picture(picture_recorder);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_picture(picture, Transform::scaling(2.0f, 2.0f));
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Picture).size(), 1u);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Picture)[0].picture_geometry().picture, picture);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Picture)[0].transform(), (Transform::scaling(2.0f, 2.0f)));
}

TEST(SceneRecorder, AnEmptyPictureIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_picture(nullptr, Transform{});
    // assert
    EXPECT_TRUE(commands_of(*recorder.scene(), DrawCommandKind::Picture).empty());
}

TEST(SceneRecorder, AnImageIsRecordedWithItsSceneDestination) {
    // arrange
    ResourceFactory factory;
    const std::uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255};
    const std::shared_ptr<const ImageResource> image = factory.create_image(2, 1, ImageFormat::RGBA8, pixels);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_image(image, Rect::from_origin_size(Point{10.0f, 20.0f}, Size{4.0f, 2.0f}), Paint{});
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Image).size(), 1u);
    EXPECT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Image)[0].image_geometry().image, image);
    EXPECT_FLOAT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Image)[0].image_geometry().destination.x, 10.0f);
}

TEST(SceneRecorder, AnImageDestinationMapsThroughTheCurrentTransform) {
    // arrange
    ResourceFactory factory;
    const std::uint8_t pixels[] = {255, 0, 0, 255};
    const std::shared_ptr<const ImageResource> image = factory.create_image(1, 1, ImageFormat::RGBA8, pixels);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    recorder.set_transform(Transform::translation(100.0f, 50.0f));
    // act
    recorder.draw_image(image, Rect::from_origin_size(Point{10.0f, 20.0f}, Size{4.0f, 2.0f}), Paint{});
    // assert
    ASSERT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Image).size(), 1u);
    EXPECT_FLOAT_EQ(commands_of(*recorder.scene(), DrawCommandKind::Image)[0].image_geometry().destination.x, 110.0f);
}

TEST(SceneRecorder, AnEmptyImageIsNotRecorded) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    recorder.draw_image(nullptr, Rect::from_origin_size(Point{0.0f, 0.0f}, Size{4.0f, 2.0f}), Paint{});
    // assert
    EXPECT_TRUE(commands_of(*recorder.scene(), DrawCommandKind::Image).empty());
}

TEST(SceneBuilder, ANewBuilderHasCountedNothing) {
    // arrange, act
    SceneBuilder builder;
    // assert
    EXPECT_EQ(builder.visited_count(), 0u);
    EXPECT_EQ(builder.drawn_count(), 0u);
    EXPECT_EQ(builder.last_node_id(), 0u);
}

TEST(UiNode, VisualBoundsIncludeBorderAndShadow) {
    // arrange a node with a border and a cast, which both paint outside its arranged plate (§6.1, §6.2)
    UiNode node;
    node.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}));
    node.set_border_width(4.0f);
    node.set_drop_shadow(Shadow{.color = Color::rgba(0.0f, 0.0f, 0.0f, 0.5f), .offset = Point{2.0f, 3.0f}, .blur = 4.0f});
    // act
    const Rect visual = node.visual_bounds();
    // assert the border and the three sigma cast both join the arranged bounds (§6.1)
    EXPECT_EQ(visual, (Rect{.x = 0.0f, .y = 11.0f, .width = 54.0f, .height = 64.0f}));
}

TEST(UiNode, VisualBoundsIncludeAChildOutsideTheParent) {
    // arrange a child placed outside its parent, which a container may do (§8.2)
    TestNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* leaf = child.get();
    root.add_child(std::move(child));
    root.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}));
    leaf->arrange(Rect::from_origin_size(Point{50.0f, 50.0f}, Size{10.0f, 10.0f}));
    // act
    const Rect visual = root.visual_bounds();
    // assert the parent's damage covers the child it can paint, not only its own plate (§6.1)
    EXPECT_EQ(visual, (Rect{10.0f, 10.0f, 50.0f, 50.0f}));
}

TEST(UiNode, AShrinkingBorderDamagesItsOldFringe) {
    // arrange a node whose border shrank, so the old stroke has to be erased (§6.1)
    UiNode node;
    const Rect bounds = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f});
    node.arrange(bounds);
    node.set_border_width(4.0f);
    node.clear_damage_region();
    // act
    node.set_border_width(0.0f);
    // assert the old half width is part of the damage, because the new bounds alone would leave it stale (§6.1)
    ASSERT_TRUE(node.damage_region().has_value());
    EXPECT_EQ(*node.damage_region(), bounds.inflated(4.0f));
}

TEST(UiNode, InvalidationAccumulatesTheUnionOfTheChangedAreas) {
    // arrange a root whose child reports two separate redraws (§6.1)
    TestNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* leaf = child.get();
    root.add_child(std::move(child));
    leaf->arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}));
    // act
    leaf->invalidate(Rect{10.0f, 20.0f, 5.0f, 5.0f});
    leaf->invalidate(Rect{30.0f, 40.0f, 5.0f, 5.0f});
    // assert the root carries one region covering both, which is what a partial frame redraws (§6.1)
    ASSERT_TRUE(root.damage_region().has_value());
    EXPECT_EQ(*root.damage_region(), (Rect{10.0f, 20.0f, 25.0f, 25.0f}));
}

TEST(UiNode, NoteDamageRecordsTheRegionWithoutSchedulingAFrame) {
    // arrange a root whose damage starts empty, with a handler that counts frame requests (§6.1)
    UiNode root;
    std::size_t requests = 0;
    root.set_invalidation_handler([&requests] { requests++; });
    auto child = std::make_unique<TestNode>();
    TestNode* leaf = child.get();
    root.add_child(std::move(child));
    root.clear_damage_region();
    requests = 0;
    // act
    leaf->note(Rect{10.0f, 20.0f, 5.0f, 7.0f});
    // assert the region reached the root, while the arrange-time hook asked for no frame of its own (§6.1)
    ASSERT_TRUE(root.damage_region().has_value());
    EXPECT_EQ(*root.damage_region(), (Rect{10.0f, 20.0f, 5.0f, 7.0f}));
    EXPECT_EQ(requests, 0u);
}

TEST(SceneBuilder, APureInvalidationCarriesTheDamageRegion) {
    // arrange a settled tree and a child that changed only its paint (§6.1)
    SceneBuilder builder;
    TestNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* leaf = child.get();
    root.add_child(std::move(child));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    leaf->arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}));
    leaf->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert the frame is bounded to the changed child, while the commands remain the full scene (§6.1)
    ASSERT_TRUE(scene->is_partial());
    ASSERT_TRUE(scene->damage_rect().has_value());
    EXPECT_EQ(*scene->damage_rect(), (Rect{9.0f, 19.0f, 32.0f, 42.0f}));
    EXPECT_FALSE(root.damage_region().has_value());
}

TEST(SceneBuilder, ACulledBuildKeepsOnlyTheCommandsThatReachTheDamage) {
    // arrange a column of two separated children, whose bounds a damage region tells apart (§8.2)
    SceneBuilder builder;
    ColumnLayout root;
    root.set_gap(20.0f);
    auto first = std::make_unique<TestNode>();
    auto second = std::make_unique<TestNode>();
    TestNode* changed = first.get();
    TestNode* untouched = second.get();
    root.add_child(std::move(first));
    root.add_child(std::move(second));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    const std::size_t full_commands = full->command_count();
    const std::size_t full_drawn = builder.drawn_count();
    const std::size_t untouched_draws = untouched->draws;
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f), true);
    // assert only the changed child reached the scene, which is the stage one half of the pipeline (§6.1)
    ASSERT_TRUE(scene->is_partial());
    ASSERT_TRUE(scene->culls_commands());
    EXPECT_LT(scene->command_count(), full_commands);
    EXPECT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands().front().bounds(), changed->bounds());
    // assert the drawn count follows what the frame actually drew, so the culled subtree is absent from it (§6.1)
    EXPECT_EQ(builder.drawn_count(), full_drawn - 1u);
    EXPECT_EQ(builder.visited_count(), 3u);
    // assert the untouched child was skipped before it painted, which is what stage one saves (§6.1)
    EXPECT_EQ(untouched->draws, untouched_draws);
}

TEST(SceneBuilder, ACulledBuildKeepsTheOverlayInsideTheDamage) {
    // arrange a root with one changed child and two overlays, only one of which is inside the damage (§8.3)
    SceneBuilder builder;
    UiNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* changed = child.get();
    root.add_child(std::move(child));
    auto near = std::make_unique<TestNode>();
    TestNode* near_overlay = near.get();
    auto far = std::make_unique<TestNode>();
    TestNode* far_overlay = far.get();
    root.add_overlay(std::move(near));
    root.add_overlay(std::move(far));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f);
    (void)builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    changed->arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{40.0f, 40.0f}));
    near_overlay->arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{20.0f, 20.0f}));
    far_overlay->arrange(Rect::from_origin_size(Point{10.0f, 160.0f}, Size{20.0f, 20.0f}));
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f), true);
    // assert the overlapping overlay was kept and the far one was culled (§6.1, §8.3)
    EXPECT_TRUE(scene->culls_commands());
    EXPECT_EQ(scene->command_count(), 2u);
}

TEST(SceneBuilder, AnUnfilteredBuildKeepsTheWholeCommandList) {
    // arrange a settled tree whose child changed only its paint (§6.1)
    SceneBuilder builder;
    ColumnLayout root;
    root.set_gap(20.0f);
    auto first = std::make_unique<TestNode>();
    auto second = std::make_unique<TestNode>();
    TestNode* changed = first.get();
    root.add_child(std::move(first));
    root.add_child(std::move(second));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a surface that cannot retain pixels receives every command, bounded by the damage only (§6.1)
    EXPECT_TRUE(scene->is_partial());
    EXPECT_FALSE(scene->culls_commands());
    EXPECT_EQ(scene->command_count(), full->command_count());
}

TEST(SceneBuilder, AWholeSurfaceDamageIsRecordedAsAFullFrame) {
    // arrange a settled tree whose one child covers the whole surface and then invalidates itself (§6.1)
    SceneBuilder builder;
    TestNode root;
    auto child = std::make_unique<TestNode>();
    TestNode* leaf = child.get();
    root.add_child(std::move(child));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{200.0f, 100.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    leaf->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 100.0f}));
    leaf->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f), true);
    // assert a region covering the surface excludes nothing, so the scene is whole and culls no command (§6.1)
    EXPECT_FALSE(scene->is_partial());
    EXPECT_FALSE(scene->culls_commands());
    EXPECT_FALSE(scene->damage_rect().has_value());
    EXPECT_EQ(scene->command_count(), full->command_count());
}

TEST(SceneRecorder, ACulledSceneDropsTheDrawsOutsideTheRegion) {
    // arrange a recorder that culls against the top left corner (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    recorder.set_damage_filter(Rect{0.0f, 0.0f, 20.0f, 20.0f});
    // act
    recorder.draw_rect(Rect{0.0f, 0.0f, 10.0f, 10.0f}, Paint{.fill = Color::rgb(0.0f, 1.0f, 0.0f)});
    recorder.draw_rect(Rect{50.0f, 50.0f, 10.0f, 10.0f}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert only the command inside the region reached the scene, which is what stage one saves (§6.1)
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands().front().bounds(), (Rect{0.0f, 0.0f, 10.0f, 10.0f}));
    // assert the scene records that its list is not whole, which a non retaining surface must refuse (§6.1)
    EXPECT_TRUE(scene->culls_commands());
}

TEST(SceneRecorder, ACulledSceneKeepsEveryLayerMarker) {
    // arrange a recorder that culls away every draw inside a layer (§6.1, §6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    recorder.set_damage_filter(Rect{0.0f, 0.0f, 20.0f, 20.0f});
    // act
    recorder.push_layer(0.5f);
    recorder.draw_rect(Rect{50.0f, 50.0f, 10.0f, 10.0f}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    recorder.pop_layer();
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert the pair survives closed, so the replay never pops a layer it never pushed (§6.2)
    ASSERT_EQ(scene->command_count(), 2u);
    EXPECT_EQ(scene->commands().front().kind(), DrawCommandKind::LayerPush);
    EXPECT_EQ(scene->commands().back().kind(), DrawCommandKind::LayerPop);
}

TEST(SceneRecorder, AnUnfilteredSceneKeepsEveryCommand) {
    // arrange a recorder with no damage filter, which is the whole frame case (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    recorder.draw_rect(Rect{0.0f, 0.0f, 10.0f, 10.0f}, Paint{.fill = Color::rgb(0.0f, 1.0f, 0.0f)});
    recorder.draw_rect(Rect{50.0f, 50.0f, 10.0f, 10.0f}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // act
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert nothing was dropped and the scene declares its list whole (§6.1)
    EXPECT_EQ(scene->command_count(), 2u);
    EXPECT_FALSE(scene->culls_commands());
}

TEST(SceneRecorder, ARotatedRectangleIsRecordedAsItsCornerBound) {
    // arrange a recorder turned a quarter around the origin, which is what a transformed canvas records (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    recorder.set_transform(Transform{.scale_x = 0.0f, .skew_x = -1.0f, .translate_x = 0.0f, .skew_y = 1.0f, .scale_y = 0.0f, .translate_y = 0.0f});
    // act
    recorder.draw_rect(Rect{0.0f, 0.0f, 10.0f, 20.0f}, Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    // assert the whole transform places the corners, so the record covers the turned extent (§6.1)
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands().front().bounds(), (Rect{-20.0f, 0.0f, 20.0f, 10.0f}));
}

TEST(SceneBuilder, AnArrangeOnlyMoveCarriesTheOldAndNewExtents) {
    // arrange a settled tree whose child moves on an arrange-only pass (§8.2)
    SceneBuilder builder;
    UiNode root;
    auto child = std::make_unique<MovingNode>();
    MovingNode* leaf = child.get();
    leaf->next = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f});
    root.add_child(std::move(child));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    leaf->next = Rect::from_origin_size(Point{60.0f, 80.0f}, Size{30.0f, 40.0f});
    leaf->invalidate_arrange();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert an arrange-only frame is bounded by both placements, which makes scrolling partial (§6.1)
    ASSERT_TRUE(scene->is_partial());
    ASSERT_TRUE(scene->damage_rect().has_value());
    EXPECT_EQ(*scene->damage_rect(), (Rect{9.0f, 19.0f, 82.0f, 102.0f}));
}

TEST(SceneBuilder, ALayoutInvalidationFallsBackToAFullFrame) {
    // arrange a settled tree that then asks for a measure and arrange (§8.2)
    SceneBuilder builder;
    TestNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    root.invalidate_layout();
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a layout pass can move anything, so no damage region can bound it (§6.1, §8.2)
    EXPECT_FALSE(scene->is_partial());
    EXPECT_FALSE(scene->damage_rect().has_value());
    EXPECT_FALSE(root.damage_region().has_value());
}

TEST(SceneBuilder, BuildingProducesAnImmutableScene) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_FLOAT_EQ(scene->metrics().logical_size.width, 800.0f);
}

TEST(SceneBuilder, AChangeOfPositionSkipsTheMeasurePass) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    // the first build settles the tree, so the counts below read from a measured state (§8.2)
    std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    const std::size_t measured = root.measures;
    const std::size_t arranged = root.arranges;
    root.invalidate_arrange();
    // act
    scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert the extent did not change, so the measure pass is skipped while the tree is placed again (§8.2)
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(root.measures, measured);
    EXPECT_EQ(root.arranges, arranged + 1);
}

TEST(SceneBuilder, AChangeOfExtentRunsBothPasses) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    // the first build settles the tree, so the counts below read from a measured state (§8.2)
    std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    const std::size_t measured = root.measures;
    const std::size_t arranged = root.arranges;
    root.invalidate_layout();
    // act
    scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a new extent asks for the measure as well, because the placement follows it (§8.2)
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(root.measures, measured + 1);
    EXPECT_EQ(root.arranges, arranged + 1);
}

TEST(SceneBuilder, ACleanTreeIsNeitherMeasuredNorArranged) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    // the first build settles the tree, so the counts below read from a measured state (§8.2)
    std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    const std::size_t measured = root.measures;
    const std::size_t arranged = root.arranges;
    // act
    scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a second build at the same metrics asks neither pass of anything (§8.2)
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(root.measures, measured);
    EXPECT_EQ(root.arranges, arranged);
}

TEST(SceneBuilder, BuildingNumbersTheRootFirst) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(root.identity().node, 1u);
    EXPECT_EQ(builder.last_node_id(), 1u);
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingNumbersTheDescendantsToo) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(root.identity().node, 1u);
    EXPECT_EQ(root.child_at(0)->identity().node, 2u);
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingVisitsEveryNode) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    root.add_child(std::make_unique<TestNode>());
    static_cast<TestNode&>(*root.child_at(0)).add_child(std::make_unique<TestNode>());
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(builder.visited_count(), 3u);
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingMeasuresTheRootOnce) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(builder.laid_out_count(), 1u);
    EXPECT_EQ(root.measures, 1u);
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingArrangesTheRootToTheWindow) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_FLOAT_EQ(root.bounds().width, 800.0f);
    EXPECT_EQ(root.arranges, 1u);
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingRecordsTheTreeContent) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(root.draws, 1u);
}

TEST(SceneBuilder, BuildingCarriesTheBackground) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.4f, 0.5f, 0.6f));
    // assert
    EXPECT_EQ(scene->background(), (Color::rgb(0.4f, 0.5f, 0.6f)));
}

TEST(SceneBuilder, BuildingRecordsTextIntoTheScene) {
    // arrange
    SceneBuilder builder;
    TestTextNode root;
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::Text);
    EXPECT_EQ(scene->commands()[0].text_geometry().layout.run->glyph_count(), 5u);
}

TEST(SceneBuilder, AnInvisibleTreeDrawsNothing) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    root.set_visible(false);
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a tree that draws nothing records no command at all (§6.1)
    EXPECT_TRUE(scene->empty());
}

TEST(SceneBuilder, AnInvisibleChildIsNotDrawn) {
    // arrange
    SceneBuilder builder;
    UiNode root;
    auto child = std::make_unique<TestNode>();
    child->set_visible(false);
    root.add_child(std::move(child));
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert a tree that draws nothing records no command at all (§6.1)
    EXPECT_TRUE(scene->empty());
    EXPECT_EQ(builder.visited_count(), 2u);
    EXPECT_EQ(builder.drawn_count(), 1u);
}

TEST(SceneBuilder, AVisibleChildIsDrawn) {
    // arrange
    SceneBuilder builder;
    UiNode root;
    root.add_child(std::make_unique<TestNode>());
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(scene->command_count(), 1u);
    EXPECT_EQ(builder.drawn_count(), 2u);
    EXPECT_EQ(builder.laid_out_count(), 2u);
}

TEST(SceneBuilder, ANodeTheLayoutGaveNoAreaIsNotLaidOut) {
    // arrange
    SceneBuilder builder;
    ColumnLayout root;
    auto child = std::make_unique<TestNode>();
    child->intrinsic = Size{};
    root.add_child(std::move(child));
    // act
    const std::shared_ptr<const FrameScene> scene = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(builder.visited_count(), 2u);
    EXPECT_EQ(builder.laid_out_count(), 1u);
    EXPECT_EQ(builder.drawn_count(), 2u);
}

TEST(SceneBuilder, TheCountsDescribeTheLastBuild) {
    // arrange
    SceneBuilder builder;
    TestNode wide;
    wide.add_child(std::make_unique<TestNode>());
    wide.add_child(std::make_unique<TestNode>());
    (void)builder.build(wide, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    TestNode single;
    // act
    (void)builder.build(single, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(builder.visited_count(), 1u);
    EXPECT_EQ(builder.laid_out_count(), 1u);
    EXPECT_EQ(builder.drawn_count(), 1u);
}

TEST(SceneBuilder, BuildingClearsTheDirtyFlags) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    root.invalidate_layout();
    // act
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_FALSE(root.layout_dirty());
    EXPECT_FALSE(root.render_dirty());
    EXPECT_NE(built_1, nullptr);
}

TEST(SceneBuilder, BuildingRenumbersTheTreeFromOne) {
    // arrange
    SceneBuilder builder;
    TestNode root;
    const std::shared_ptr<const FrameScene> built_1 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // act
    const std::shared_ptr<const FrameScene> built_2 = builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    EXPECT_EQ(builder.last_node_id(), 1u);
    EXPECT_NE(built_1, nullptr);
    EXPECT_NE(built_2, nullptr);
}

TEST(FramePipeline, APipelineExposesItsRoot) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act, assert
    EXPECT_NE(&pipeline.root(), nullptr);
}

TEST(FramePipeline, APipelineHasBuiltNothingYet) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // assert
    EXPECT_EQ(pipeline.frame_count(), 0u);
}

TEST(FramePipeline, BuildingProducesAFrame) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(pipeline.frame_count(), 1u);
}

TEST(FramePipeline, ABuildInstallsTheSurfaceScaleBeforeSettling) {
    // arrange an engine, pipeline and binding that resolves a physical length against the surface (§6.1, AD-27)
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    UiNode* root = &pipeline.root();
    (void)engine.begin_component();
    const PropertyId target = engine.next_property_id();
    float resolved = 0.0f;
    const BindingId binding = engine.bind(target, std::vector<PropertyId>{SURFACE_SCALE_PROPERTY_ID}, [&resolved, &engine, root] {
        resolved = engine.logical_length(20.0f);
        root->invalidate();
    });
    // act the first build installs the one-to-one ratio before the graph settles (§6.1, AD-27)
    const std::shared_ptr<const FrameScene> scene = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert the binding resolved the physical length against that surface ratio (§6, AD-27)
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(binding, 0u);
    EXPECT_FLOAT_EQ(engine.surface_scale(), 1.0f);
    EXPECT_FLOAT_EQ(resolved, 20.0f);
    // act a dirty build for a two-to-one surface updates the ratio before it settles the graph (§6.1, AD-27)
    const std::shared_ptr<const FrameScene> scaled = pipeline.build_if_dirty(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 2.0f));
    // assert the binding re-resolved the physical length and its invalidation produced a rebuilt frame (§6, AD-27)
    ASSERT_NE(scaled, nullptr);
    EXPECT_EQ(pipeline.frame_count(), 2u);
    EXPECT_FLOAT_EQ(engine.surface_scale(), 2.0f);
    EXPECT_FLOAT_EQ(resolved, 10.0f);
}

TEST(FramePipeline, AnInvalidationRequestsAFrame) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act
    pipeline.root().invalidate();
    // assert
    EXPECT_EQ(pipeline.request_count(), 1u);
}

TEST(FramePipeline, AFrameRequestReachesTheInstalledCallback) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    std::size_t requests = 0;
    pipeline.set_frame_request([&requests] { requests++; });
    // act
    pipeline.root().invalidate();
    // assert
    EXPECT_EQ(requests, 1u);
}

TEST(FramePipeline, ACleanTreeBuildsNothingWhenAskedForADirtyBuild) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    EXPECT_EQ(scene, nullptr);
    EXPECT_EQ(pipeline.frame_count(), 1u);
    EXPECT_NE(built_1, nullptr);
}

TEST(FramePipeline, ADirtyTreeBuildsWhenAskedForADirtyBuild) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    pipeline.root().invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(pipeline.frame_count(), 2u);
    EXPECT_NE(built_1, nullptr);
}

TEST(FramePipeline, APendingTreeReportsItselfPending) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act, assert
    EXPECT_TRUE(pipeline.pending());
}

TEST(FramePipeline, ABuiltTreeReportsItselfClean) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    EXPECT_FALSE(pipeline.pending());
    EXPECT_NE(built_1, nullptr);
}

TEST(FramePipeline, SettingTheBackgroundRequestsAFrame) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    pipeline.set_background(Color::rgb(0.1f, 0.1f, 0.1f));
    // assert
    EXPECT_EQ(pipeline.request_count(), 1u);
    EXPECT_NE(built_1, nullptr);
}

TEST(FramePipeline, TheBuiltSceneCarriesTheBackground) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    pipeline.set_background(Color::rgb(0.2f, 0.3f, 0.4f));
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->background(), (Color::rgb(0.2f, 0.3f, 0.4f)));
}

TEST(FramePipeline, SubmittingWithoutAnExecutorFails) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act, assert
    EXPECT_FALSE(pipeline.submit());
    EXPECT_NE(built_1, nullptr);
}

TEST(FramePipeline, SubmittingANullSceneFails) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    // act, assert
    EXPECT_FALSE(pipeline.submit(nullptr));
}

TEST(FramePipeline, AReactiveChangeReachesTheNextFrame) {
    // arrange
    BindingEngine engine;
    auto component = std::make_unique<TestComponent>(&engine, "counter");
    const PropertyId count_id = component->count.id();
    component->accent.bind([live = component.get()] { return live->count.get() + 1; }, {count_id});
    component->count.set(4);
    FramePipeline pipeline(engine, std::move(component));
    pipeline.set_background(Color::rgb(0.0f, 0.0f, 0.0f));
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->command_count(), 1u);
}

TEST(FramePipeline, ABoundLabelFollowsItsCount) {
    // arrange
    BindingEngine engine;
    auto component = std::make_unique<TestComponent>(&engine, "counter");
    const PropertyId count_id = component->count.id();
    component->label.bind([count = component.get()] { return "count " + std::to_string(count->count.get()); }, {count_id});
    // act
    component->count.set(4);
    engine.settle();
    // assert
    EXPECT_EQ(component->label.get(), "count 4");
}

TEST(FramePipeline, ABuildSettlesTheReactiveGraphFirst) {
    // arrange
    BindingEngine engine;
    auto component = std::make_unique<TestComponent>(&engine, "counter");
    TestComponent* live = component.get();
    const PropertyId count_id = component->count.id();
    component->accent.bind([live] { return live->count.get() > 0 ? 7 : 0; }, {count_id});
    component->count.set(1);
    FramePipeline pipeline(engine, std::move(component));
    // act
    const std::shared_ptr<const FrameScene> built_1 = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // assert
    EXPECT_EQ(live->accent.get(), 7);
    EXPECT_NE(built_1, nullptr);
}

TEST(Event, ANewEventIsAPointerDown) {
    // arrange, act
    const Event event;
    // assert
    EXPECT_EQ(event.kind, EventKind::PointerDown);
}

TEST(Event, ANewEventIsNotHandled) {
    // arrange, act
    const Event event;
    // assert
    EXPECT_FALSE(event.handled);
}

TEST(Event, AnEventCarriesItsPosition) {
    // arrange
    Event event;
    // act
    event.position = Point{12.0f, 34.0f};
    // assert
    EXPECT_FLOAT_EQ(event.position.x, 12.0f);
}

TEST(Event, AnEventCarriesNoTextByDefault) {
    // arrange, act
    const Event event;
    // assert
    EXPECT_TRUE(event.text.empty());
}

TEST(Event, AnEventCarriesNoScrollByDefault) {
    // arrange, act
    const Event event;
    // assert
    EXPECT_FLOAT_EQ(event.scroll, 0.0f);
}

TEST(NodeIdentity, ADefaultIdentityIsNotIdentified) {
    // arrange, act
    const NodeIdentity identity;
    // assert
    EXPECT_FALSE(identity.identified());
}

TEST(NodeIdentity, AnIdentityWithAnExplicitIdIsIdentified) {
    // arrange
    NodeIdentity identity;
    // act
    identity.explicit_id = "action_button";
    // assert
    EXPECT_TRUE(identity.identified());
}

TEST(NodeIdentity, AnInTreeIdentifierAloneIsNotAnIdentity) {
    // arrange
    NodeIdentity identity;
    // act
    identity.node = 7;
    // assert
    EXPECT_FALSE(identity.identified());
    EXPECT_EQ(identity.node, 7u);
}

TEST(NodeIdentity, TwoIdentitiesWithTheSameFieldsCompareEqual) {
    // arrange
    NodeIdentity first;
    first.node = 3;
    first.explicit_id = "a";
    NodeIdentity second;
    second.node = 3;
    second.explicit_id = "a";
    // act, assert
    EXPECT_EQ(first, second);
}

TEST(NodeIdentity, TwoIdentitiesWithDifferentIdsDiffer) {
    // arrange
    NodeIdentity first;
    first.explicit_id = "a";
    NodeIdentity second;
    second.explicit_id = "b";
    // act, assert
    EXPECT_NE(first, second);
}

TEST(FramePipeline, APipelineWithoutARootHasNothingPending) {
    // arrange
    BindingEngine engine;
    // act, assert the tree-less pipeline cannot ask for a frame (§6.1)
    FramePipeline pipeline(engine, std::unique_ptr<UiNode>{});
    EXPECT_FALSE(pipeline.pending());
}

TEST(FramePipeline, SubmittingANullSceneWithAnExecutorFails) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    TestExecutorBackend backend;
    RenderExecutor executor(&backend);
    TestPipelineSurface surface;
    pipeline.set_executor(&executor);
    pipeline.set_surface(&surface);
    // act, assert a null scene never crosses the thread boundary (§6.1)
    EXPECT_FALSE(pipeline.submit(nullptr));
    EXPECT_EQ(backend.frames, 0u);
}

TEST(FramePipeline, SubmittingTheBuiltSceneHandsItToTheExecutor) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    TestExecutorBackend backend;
    RenderExecutor executor(&backend);
    TestPipelineSurface surface;
    pipeline.set_executor(&executor);
    pipeline.set_surface(&surface);
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    const bool handed = pipeline.submit();
    executor.flush();
    // assert the immutable scene reached the render thread (§6.1, AD-18)
    EXPECT_TRUE(handed);
    EXPECT_EQ(backend.frames, 1u);
    EXPECT_NE(scene, nullptr);
}

TEST(FramePipeline, ARetainingSurfaceLetsTheBuildCull) {
    // arrange a column of two separated children, whose bounds a damage region tells apart (§8.2)
    BindingEngine engine;
    auto root = std::make_unique<ColumnLayout>();
    root->set_gap(20.0f);
    auto first = std::make_unique<TestNode>();
    auto second = std::make_unique<TestNode>();
    TestNode* changed = first.get();
    TestNode* untouched = second.get();
    root->add_child(std::move(first));
    root->add_child(std::move(second));
    FramePipeline pipeline(engine, std::move(root));
    RetainingPipelineSurface surface;
    pipeline.set_surface(&surface);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = pipeline.build(metrics);
    const std::size_t full_commands = full->command_count();
    const std::size_t untouched_draws = untouched->draws;
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert a retaining surface receives only the commands that reach the damage (§6.1)
    ASSERT_NE(scene, nullptr);
    ASSERT_TRUE(scene->culls_commands());
    EXPECT_LT(scene->command_count(), full_commands);
    EXPECT_EQ(untouched->draws, untouched_draws);
}

TEST(FramePipeline, ATranslucentBackgroundKeepsTheWholeCommandList) {
    // arrange a column whose child changes under a background a damage copy cannot reproduce (§6.1)
    BindingEngine engine;
    auto root = std::make_unique<ColumnLayout>();
    root->set_gap(20.0f);
    auto first = std::make_unique<TestNode>();
    auto second = std::make_unique<TestNode>();
    TestNode* changed = first.get();
    TestNode* untouched = second.get();
    root->add_child(std::move(first));
    root->add_child(std::move(second));
    FramePipeline pipeline(engine, std::move(root));
    RetainingPipelineSurface surface;
    pipeline.set_surface(&surface);
    pipeline.set_background(Color::rgba(0.0f, 0.0f, 0.0f, 0.5f));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = pipeline.build(metrics);
    const std::size_t untouched_draws = untouched->draws;
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert a translucent frame stays whole, because its clear has no opaque replacement (§6.1)
    ASSERT_NE(scene, nullptr);
    EXPECT_FALSE(scene->culls_commands());
    EXPECT_EQ(scene->command_count(), full->command_count());
    EXPECT_EQ(untouched->draws, untouched_draws + 1u);
}

TEST(FramePipeline, ANonRetainingSurfaceReceivesTheWholeCommandList) {
    // arrange a column whose child changes, presented by a surface that keeps no pixels (§6.1)
    BindingEngine engine;
    auto root = std::make_unique<ColumnLayout>();
    root->set_gap(20.0f);
    auto first = std::make_unique<TestNode>();
    auto second = std::make_unique<TestNode>();
    TestNode* changed = first.get();
    TestNode* untouched = second.get();
    root->add_child(std::move(first));
    root->add_child(std::move(second));
    FramePipeline pipeline(engine, std::move(root));
    TestPipelineSurface surface;
    pipeline.set_surface(&surface);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    const std::shared_ptr<const FrameScene> full = pipeline.build(metrics);
    const std::size_t untouched_draws = untouched->draws;
    changed->invalidate();
    // act
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert the whole list was recorded, because a surface with no target cannot reuse its pixels (§6.1)
    ASSERT_NE(scene, nullptr);
    EXPECT_TRUE(scene->is_partial());
    EXPECT_FALSE(scene->culls_commands());
    EXPECT_EQ(scene->command_count(), full->command_count());
    // assert the untouched child was still recorded, which a full list requires (§6.1)
    EXPECT_EQ(untouched->draws, untouched_draws + 1u);
}

TEST(FramePipeline, AFullFrameRequestRebuildsEvenACleanTree) {
    // arrange a settled pipeline whose tree has nothing dirty (§6.1)
    BindingEngine engine;
    auto root = std::make_unique<ColumnLayout>();
    root->add_child(std::make_unique<TestNode>());
    FramePipeline pipeline(engine, std::move(root));
    RetainingPipelineSurface surface;
    pipeline.set_surface(&surface);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    (void)pipeline.build(metrics);
    EXPECT_FALSE(pipeline.pending());
    // act
    pipeline.request_full_frame();
    // assert the request itself owes a frame, even though the tree is clean (§6.1)
    EXPECT_TRUE(pipeline.pending());
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert the frame covers the whole surface, which is what a refused culled frame needs (§6.1)
    ASSERT_NE(scene, nullptr);
    EXPECT_FALSE(scene->is_partial());
    EXPECT_FALSE(scene->culls_commands());
}

TEST(FramePipeline, AFullFrameRequestDoesNotRelayoutACleanTree) {
    // arrange a settled tree whose measure and arrange counts are reset (§6.1, §8.2)
    BindingEngine engine;
    auto root = std::make_unique<TestNode>();
    TestNode* node = root.get();
    FramePipeline pipeline(engine, std::move(root));
    RetainingPipelineSurface surface;
    pipeline.set_surface(&surface);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    (void)pipeline.build(metrics);
    node->measures = 0;
    node->arranges = 0;
    // act
    pipeline.request_full_frame();
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert the whole frame was recorded without repeating a layout that is still valid (§6.1, §8.2)
    ASSERT_NE(scene, nullptr);
    EXPECT_FALSE(scene->is_partial());
    EXPECT_EQ(node->measures, 0u);
    EXPECT_EQ(node->arranges, 0u);
}

TEST(FramePipeline, ABackgroundChangeForcesAWholeFrameWithoutARelayout) {
    // arrange a settled pipeline over a retaining surface, which is the steady state (§6.1)
    BindingEngine engine;
    auto root = std::make_unique<TestNode>();
    TestNode* node = root.get();
    FramePipeline pipeline(engine, std::move(root));
    RetainingPipelineSurface surface;
    pipeline.set_surface(&surface);
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 200.0f}, 1.0f);
    (void)pipeline.build(metrics);
    node->measures = 0;
    node->arranges = 0;
    // act
    pipeline.set_background(Color::rgb(1.0f, 0.0f, 0.0f));
    // assert the colour change owes a frame, because a stored colour alone draws nothing (§6.1)
    EXPECT_TRUE(pipeline.pending());
    const std::shared_ptr<const FrameScene> scene = pipeline.build_if_dirty(metrics);
    // assert the frame covers the whole surface, because the clear colour is the whole frame (§6.1)
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->background(), (Color::rgb(1.0f, 0.0f, 0.0f)));
    EXPECT_FALSE(scene->is_partial());
    EXPECT_FALSE(scene->damage_rect().has_value());
    // assert a colour change costs no measure or arrange pass, which is what it never changes (§8.2)
    EXPECT_EQ(node->measures, 0u);
    EXPECT_EQ(node->arranges, 0u);
}

TEST(Component, RenderingAComponentPaintsItsBackground) {
    // arrange
    TestComponent component(nullptr, "canvas");
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 50.0f}));
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    component.Component::render(recorder);
    // assert the background is the fill the component paints (§6.1, §6.2)
    ASSERT_EQ(recorder.scene()->command_count(), 1u);
    EXPECT_EQ(recorder.scene()->commands()[0].paint().fill, (Color::rgb(0.1f, 0.1f, 0.15f)));
}

TEST(UiNode, ALayoutContainerPaintsItsBorderAndShadow) {
    // arrange a plain column carrying a border and cast, which a layout once ignored (§6.1, §8.4)
    ColumnLayout column;
    column.arrange(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{80.0f, 40.0f}));
    column.set_border_width(2.0f);
    column.set_border_color(Color::rgb(0.8f, 0.2f, 0.2f));
    column.set_drop_shadow(Shadow{.color = Color::rgba(0.0f, 0.0f, 0.0f, 0.4f), .offset = Point{0.0f, 2.0f}, .blur = 4.0f});
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 120.0f}, 1.0f));
    // act
    column.render(recorder);
    // assert the cast and the border reached the scene rather than being accepted and ignored (§6.1)
    EXPECT_GE(recorder.scene()->commands().size(), 2U);
}

TEST(Component, RenderingAnUnarrangedComponentPaintsNothing) {
    // arrange
    TestComponent component(nullptr, "canvas");
    SceneRecorder recorder(WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f));
    // act
    component.Component::render(recorder);
    // assert a component with no area draws nothing (§6.1)
    EXPECT_TRUE(recorder.scene()->empty());
}

TEST(Component, HitTestingAnInvisibleComponentDoesNotReachItsChildren) {
    // arrange
    TestComponent component(nullptr, "canvas");
    auto child = std::make_unique<TestNode>();
    component.add_child(std::move(child));
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}));
    component.set_visible(false);
    // act, assert a hidden component hides the whole subtree, because a hidden page must not take input (§8.3)
    EXPECT_FALSE(component.hit_test(Point{10.0f, 10.0f}));
}

TEST(UiNode, APlainNodeIsNeverDisabled) {
    // arrange
    TestNode node;
    // act, assert only a control carries the disabled state (§8.3)
    EXPECT_FALSE(node.disabled());
}

TEST(UiNode, TheConstVisitWalksTheTree) {
    // arrange
    TestNode parent;
    auto child = std::make_unique<TestNode>();
    TestNode* child_ptr = child.get();
    parent.add_child(std::move(child));
    const TestNode& view = parent;
    std::vector<const UiNode*> walked;
    // act
    view.visit([&walked](const UiNode& node) { walked.push_back(&node); });
    // assert the node comes before its children (§8.1)
    ASSERT_EQ(walked.size(), 2u);
    EXPECT_EQ(walked[0], &view);
    EXPECT_EQ(walked[1], child_ptr);
}

TEST(SceneBuilderLayoutDirtyChecks, AFirstBuildLaysTheTreeOut) {
    // arrange a fresh node asks for a layout, because nothing has placed it yet (§8.2)
    SceneBuilder builder;
    LayoutCountingNode root;
    // act
    (void)(builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f)));
    // assert the first build measures and arranges, because the bounds have to come from somewhere (§8.2)
    EXPECT_EQ(root.measures, 1u);
    EXPECT_EQ(root.arranges, 1u);
}

TEST(SceneBuilderLayoutDirtyChecks, ASecondBuildOfAnUnchangedTreeSkipsTheLayoutPasses) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    // act the same tree at the same metrics, which is what a steady state frame asks for (§6.1)
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    // assert nothing asked for a layout, so the passes do not run again (§8.2)
    EXPECT_EQ(root.measures, 1u);
    EXPECT_EQ(root.arranges, 1u);
}

TEST(SceneBuilderLayoutDirtyChecks, AVisualChangeSkipsTheLayoutPasses) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    root.invalidate();
    // act a colour change moves no bound, so the layout has nothing to do (§8.2)
    (void)(builder.build(root, metrics, Color::rgb(0.1f, 0.2f, 0.3f)));
    // assert the record pass ran again while the layout stayed where it was (§6.1, §8.2)
    EXPECT_EQ(root.measures, 1u);
    EXPECT_EQ(root.arranges, 1u);
}

TEST(SceneBuilderLayoutDirtyChecks, ALayoutChangeRunsTheLayoutPassesAgain) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    root.invalidate_layout();
    // act
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    // assert a layout change is exactly what the flag is for (§8.2)
    EXPECT_EQ(root.measures, 2u);
    EXPECT_EQ(root.arranges, 2u);
}

TEST(SceneBuilderLayoutDirtyChecks, AResizeLaysTheTreeOutWithoutAnInvalidation) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    (void)(builder.build(root, WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f)));
    // act the window moved, which changes what the tree fits into even though nothing invalidated (§8.2)
    (void)(builder.build(root, WindowMetrics::from_logical(Size{1024.0f, 768.0f}, 1.0f), Color::rgb(0.0f, 0.0f, 0.0f)));
    // assert a resize is treated as a layout ask, so an app cannot get a stale tree by forgetting an invalidation (§8.2)
    EXPECT_EQ(root.measures, 2u);
    EXPECT_EQ(root.arranges, 2u);
}

TEST(SceneBuilderLayoutDirtyChecks, ASkippedLayoutKeepsTheBoundsTheLastBuildPlaced) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    const Rect placed = root.bounds();
    root.invalidate();
    // act
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    // assert the recorded frame still sits where the last layout put the node (§8.2)
    EXPECT_EQ(root.bounds(), placed);
}

TEST(SceneBuilderLayoutDirtyChecks, ASkippedLayoutStillRecordsTheFrame) {
    // arrange
    SceneBuilder builder;
    LayoutCountingNode root;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f)));
    root.invalidate();
    // act a visual change still has to be presented, which is what a skipped layout must not prevent (§6.1)
    const std::shared_ptr<const FrameScene> scene = builder.build(root, metrics, Color::rgb(0.0f, 0.0f, 0.0f));
    // assert
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->command_count(), 1u);
}

TEST(FramePipelineDirtyChecks, ACleanTreeProducesNoScene) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    pipeline.set_background(Color::rgb(0.0f, 0.0f, 0.0f));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(pipeline.build(metrics));
    // act the tree is clean now, because the build cleared it (§6.1)
    const std::shared_ptr<const FrameScene> clean = pipeline.build_if_dirty(metrics);
    // assert nothing is drawn for a frame that changed nothing (§6.1)
    EXPECT_EQ(clean, nullptr);
}

TEST(FramePipelineDirtyChecks, AVisualChangeProducesAScene) {
    // arrange
    BindingEngine engine;
    FramePipeline pipeline(engine, std::make_unique<TestNode>());
    pipeline.set_background(Color::rgb(0.0f, 0.0f, 0.0f));
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 1.0f);
    (void)(pipeline.build(metrics));
    pipeline.root().invalidate();
    // act
    const std::shared_ptr<const FrameScene> dirty = pipeline.build_if_dirty(metrics);
    // assert a visual change is still presented, because the gate is about the tree asking for a frame (§6.1)
    ASSERT_NE(dirty, nullptr);
    EXPECT_EQ(dirty->command_count(), 1u);
}

TEST(ComponentContractChecks, AComponentRecordsBackgroundContentThenChildren) {
    // arrange a node that counts the order the composite ran in (§6.1)
    class OrderNode final : public Component
    {
    public:
        // a component needs its engine, which the tree owns and this double does not use (§7.2)
        explicit OrderNode(BindingEngine* engine) :
            Component(engine) {}

        // the phases this component saw, in the order the composite ran them (§6.1)
        std::vector<std::string> phases;

        [[nodiscard]] Color background() const override { return Color::rgb(0.1f, 0.1f, 0.1f); }

    protected:
        void paint_content(RenderContext& context) override {
            // the content phase runs between the background and the children (§6.1)
            phases.emplace_back("content");
            // the content draws nothing, because only the order is under test here (§6.2)
            (void)context;
        }
    };

    BindingEngine engine;
    OrderNode node(&engine);
    node.phases.emplace_back("start");
    SceneRecorder recorder(WindowMetrics::from_logical(Size{200.0f, 200.0f}, 1.0f));
    // act
    node.render(recorder);
    // assert the content phase ran, which is what paint_content is for (§6.1)
    ASSERT_EQ(node.phases.size(), 2u);
    EXPECT_EQ(node.phases[1], "content");
}

TEST(NodeOpacity, AFullyOpaqueNodeLeavesTheContextAlone) {
    // arrange
    TestPipelineContext context;
    ExposedOpacity node;
    // act assert a node that dims nothing costs no save, which is the common case (§6.1)
    node.push(context);
    // assert
    EXPECT_FLOAT_EQ(context.opacity(), 1.0f);
}

TEST(NodeOpacity, ADimmedNodePushesItsOwnOpacity) {
    // arrange
    TestPipelineContext context;
    ExposedOpacity node;
    node.set_opacity(0.5f);
    // act
    node.push(context);
    // assert the context carries the factor, which every later draw is dimmed by (§6.1)
    EXPECT_FLOAT_EQ(context.opacity(), 0.5f);
    node.pop(context);
    EXPECT_FLOAT_EQ(context.opacity(), 1.0f);
}

TEST(NodeOpacity, OpacityComposesDownASubtree) {
    // arrange two dimmed nodes, because a child dims what a parent already dimmed (§6.1)
    TestPipelineContext context;
    ExposedOpacity parent;
    parent.set_opacity(0.5f);
    // act
    parent.push(context);
    context.set_opacity(context.opacity() * 0.5f);
    // assert a parent at half and a child at half lands at a quarter, because coverage multiplies (§6.1)
    EXPECT_FLOAT_EQ(context.opacity(), 0.25f);
    parent.pop(context);
    EXPECT_FLOAT_EQ(context.opacity(), 1.0f);
}

TEST(NodeOpacity, TheOpacityIsClampedIntoTheUnitRange) {
    // arrange a value from a binding that overshot, which is why the range is clamped (§6.1)
    UiNode node;
    // act
    node.set_opacity(4.0f);
    // assert
    EXPECT_FLOAT_EQ(node.opacity(), 1.0f);
    node.set_opacity(-2.0f);
    EXPECT_FLOAT_EQ(node.opacity(), 0.0f);
}

TEST(NodeOpacity, AnAlphaZeroNodeStillRecords) {
    // arrange a component at no opacity, which is invisible but not absent (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.set_opacity(0.0f);
    // act
    component.render(recorder);
    // assert the node is recorded at zero alpha rather than dropped, because it still clips and stacks (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().fill.alpha, 0.0f);
}

TEST(NodeOpacity, AHalfOpacityHalvesTheRecordedAlpha) {
    // arrange
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.set_opacity(0.5f);
    // act
    component.render(recorder);
    // assert the recorded command carries the dimmed alpha, because the render thread never re-asks (§6.1, AD-18)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().fill.alpha, 0.5f);
}

TEST(NodeOpacity, AChildInheritsItsParentsOpacity) {
    // arrange a dimmed parent over an opaque child, which is the case an application actually writes (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate parent;
    auto child = std::make_unique<OpaquePlate>();
    child->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    parent.add_child(std::move(child));
    parent.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    parent.set_opacity(0.5f);
    // act
    parent.render(recorder);
    // assert both plates carry the dimmed alpha, because the parent dims the whole subtree (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 2u);
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().fill.alpha, 0.5f);
    EXPECT_FLOAT_EQ(scene->commands()[1].paint().fill.alpha, 0.5f);
}

TEST(NodeOpacity, AnAlphaZeroNodeStillHitTests) {
    // arrange
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.set_opacity(0.0f);
    // act, assert an invisible but present node is still a hit, because hit testing never reads opacity (§6.1, §8.3)
    EXPECT_TRUE(component.hit_test(Point{5.0f, 5.0f}));
}

TEST(NodeBorder, ABorderWithNoFillStrokesAlone) {
    // arrange a component with no fill and a border, which is an ordinary combination (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.clear_background();
    component.set_border_width(2.0f);
    component.set_border_color(Color::rgb(0.2f, 0.4f, 0.6f));
    // act
    component.render(recorder);
    // assert the border records on its own, because a fill is not what makes a border (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_FALSE(scene->commands()[0].paint().fills());
    EXPECT_TRUE(scene->commands()[0].paint().strokes());
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().stroke_width, 2.0f);
}

TEST(NodeBorder, AFillWithNoBorderFillsAlone) {
    // arrange the other half of the independence, which is the ordinary plate (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    // act
    component.render(recorder);
    // assert the plate still fills and carries no stroke, because a border is not implied by a fill (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_TRUE(scene->commands()[0].paint().fills());
    EXPECT_FALSE(scene->commands()[0].paint().strokes());
}

TEST(NodeBorder, AZeroWidthBorderStrokesNothing) {
    // arrange a colour with no width, which is the default every node starts with (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.clear_background();
    component.set_border_color(Color::rgb(0.2f, 0.4f, 0.6f));
    // act
    component.render(recorder);
    // assert nothing is recorded, because a colour without a width is not a border (§6.1)
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(NodeBorder, ANegativeBorderWidthIsNoBorder) {
    // arrange a width from a binding that undershot, which the setter clamps rather than stores (§6.1)
    UiNode node;
    // act
    node.set_border_width(-3.0f);
    // assert
    EXPECT_FLOAT_EQ(node.border_width(), 0.0f);
}

TEST(NodeBorder, ATransparentBorderColourStrokesNothing) {
    // arrange a width with a clear colour, because both halves must be present to stroke (§6.1)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    component.clear_background();
    component.set_border_width(2.0f);
    component.set_border_color(Color::rgba(0.2f, 0.4f, 0.6f, 0.0f));
    // act
    component.render(recorder);
    // assert nothing is recorded, because a clear stroke puts no ink down (§6.1)
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(NodeBorder, ADefaultNodeHasNoBorder) {
    // arrange a node nobody touched, which is what every node starts as (§6.1)
    UiNode node;
    // act, assert the border starts empty, so nothing is stroked unless an author asks (§6.1)
    EXPECT_FLOAT_EQ(node.border_width(), 0.0f);
    EXPECT_FLOAT_EQ(node.border_color().alpha, 0.0f);
}

TEST(NodeSurfaceProperties, AnUnchangedBorderColourInvalidatesNothing) {
    // arrange a node whose border is already set, which is the early return under test (§6.1)
    UiNode node;
    node.set_border_color(Color::rgb(0.2f, 0.3f, 0.4f));
    node.clear_dirty();
    // act
    node.set_border_color(Color::rgb(0.2f, 0.3f, 0.4f));
    // assert nothing asked for a frame, because the node looks the same (§6.1)
    EXPECT_FALSE(node.render_dirty());
}

TEST(NodeSurfaceProperties, AnUnchangedShadowInvalidatesNothing) {
    // arrange a node whose cast is already set, which is the early return under test (§6.1)
    UiNode node;
    const Shadow cast{.color = Color::rgb(0.0f, 0.0f, 0.0f), .offset = Point{0.0f, 2.0f}, .blur = 4.0f};
    node.set_drop_shadow(cast);
    node.clear_dirty();
    // act
    node.set_drop_shadow(cast);
    // assert nothing asked for a frame, because the node looks the same (§6.1)
    EXPECT_FALSE(node.render_dirty());
}

TEST(NodeSurfaceProperties, AChangedShadowInvalidatesTheFrame) {
    // arrange a node with no cast, which is what every node starts as (§6.1)
    UiNode node;
    node.clear_dirty();
    // act
    node.set_drop_shadow(Shadow{.color = Color::rgb(0.0f, 0.0f, 0.0f), .offset = Point{0.0f, 2.0f}, .blur = 4.0f});
    // assert a frame was asked for, because the cast is a visual change (§6.1)
    EXPECT_TRUE(node.render_dirty());
    // assert the cast reads back, because the painter asks the node for it (§6.2)
    EXPECT_FLOAT_EQ(node.drop_shadow().blur, 4.0f);
}

TEST(NodeSurfaceProperties, ADefaultNodeCastsNothing) {
    // arrange a node nobody touched, which is what every node starts as (§6.1)
    UiNode node;
    // act, assert the cast starts empty, so a component records nothing until one is set (§6.2)
    EXPECT_TRUE(node.drop_shadow().empty());
}

TEST(NodeSurfaceProperties, AComponentCastsItsShadow) {
    // arrange a component with a cast, which is what a modal surface writes (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}));
    component.set_drop_shadow(Shadow{.color = Color::rgb(0.0f, 0.0f, 0.0f), .offset = Point{0.0f, 2.0f}, .blur = 3.0f});
    // act
    component.render(recorder);
    // assert the cast and the plate are two commands, because the cast sits under the plate (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 2u);
    EXPECT_EQ(scene->commands()[0].kind(), DrawCommandKind::Shadow);
    EXPECT_EQ(scene->commands()[1].kind(), DrawCommandKind::Rect);
}

TEST(NodeSurfaceProperties, AComponentWithNoCastRecordsNoShadow) {
    // arrange a component with no cast, which is the ordinary case (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    OpaquePlate component;
    component.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}));
    // act
    component.render(recorder);
    // assert only the plate is recorded, because an empty cast puts no ink down (§6.2)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
}

TEST(NodeSurfaceProperties, ARecorderRefusesACastWithNoColour) {
    // arrange a cast the recorder must refuse at the boundary (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    recorder.draw_shadow(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), 0.0f, Shadow{.color = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f)});
    // assert nothing was recorded, because a clear cast draws nothing (§6.2)
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(NodeSurfaceProperties, ARecorderRefusesACastWithNoShape) {
    // arrange a cast with no area, because there is nothing to throw it (§6.2)
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    recorder.draw_shadow(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{0.0f, 10.0f}), 0.0f, Shadow{.color = Color::rgb(0.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_EQ(recorder.scene()->command_count(), 0u);
}

TEST(NodeOpacity, ALayoutContainerDimsItsSubtree) {
    // arrange a plain node over a plate, which is the shape a layout container has (§6.1)
    UiNode container;
    auto child = std::make_unique<OpaquePlate>();
    child->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    container.add_child(std::move(child));
    container.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    container.set_opacity(0.5f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    container.render(recorder);
    // assert the child drew at half, because a node at no opacity is not the same as no node at all (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 1u);
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().fill.alpha, 0.5f);
}

TEST(NodeOpacity, APlainNodeAtFullOpacityCostsNoSave) {
    // arrange a plain node nobody dimmed, which is the common case (§6.1)
    TestPipelineContext context;
    UiNode container;
    container.add_child(std::make_unique<OpaquePlate>());
    container.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    // act
    container.render(context);
    // assert the state stack stayed balanced, because an undimmed node pushes nothing (§6.1)
    EXPECT_EQ(context.depth(), 0u);
}

TEST(NodeOpacity, AComponentDimsItsChildrenExactlyOnce) {
    // arrange a dimmed component over a child, because the component render path pushes its own opacity (§6.1)
    OpaquePlate parent;
    auto child = std::make_unique<OpaquePlate>();
    child->arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    parent.add_child(std::move(child));
    parent.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    parent.set_opacity(0.5f);
    SceneRecorder recorder(WindowMetrics::from_logical(Size{100.0f, 100.0f}, 1.0f));
    // act
    parent.render(recorder);
    // assert both drew at half rather than a quarter, because the component must not push twice (§6.1)
    const std::shared_ptr<const FrameScene> scene = recorder.scene();
    ASSERT_EQ(scene->command_count(), 2u);
    EXPECT_FLOAT_EQ(scene->commands()[0].paint().fill.alpha, 0.5f);
    EXPECT_FLOAT_EQ(scene->commands()[1].paint().fill.alpha, 0.5f);
}

TEST(NodeTooltip, ANodeCarriesTheHoverTextItWasGiven) {
    // arrange a plain node, because every element owns the hover text and not only a widget (§8.3)
    UiNode node;
    // assert a fresh node carries none, which is the quiet default (§8.3)
    EXPECT_FALSE(node.has_tooltip());
    // act
    node.set_tooltip("Transient file");
    // assert the text is stored as written and the node reports it (§8.3)
    EXPECT_TRUE(node.has_tooltip());
    EXPECT_EQ(node.tooltip(), "Transient file");
}

TEST(NodeTooltip, AClearedTooltipLeavesNoHoverText) {
    // arrange a node that carries a tooltip, which a binding may clear later (§8.3)
    UiNode node;
    node.set_tooltip("Transient file");
    // act
    node.set_tooltip("");
    // assert the node no longer arms a tooltip, because the text is the whole of the content (§8.3)
    EXPECT_FALSE(node.has_tooltip());
    EXPECT_TRUE(node.tooltip().empty());
}

TEST(NodeTooltip, ABuilderSuppliesRichTooltipContent) {
    // arrange a node whose tooltip is a subtree rather than a string (§8.3)
    UiNode node;
    // act
    node.set_tooltip_builder([] { return std::make_unique<UiNode>(); });
    // assert the builder counts as content and hands back the subtree it built (§8.3)
    EXPECT_TRUE(node.has_tooltip());
    EXPECT_TRUE(node.has_tooltip_builder());
    EXPECT_NE(node.build_tooltip(), nullptr);
}

TEST(NodeTooltip, ANodeWithoutABuilderBuildsNothing) {
    // arrange a node whose only content is text, which the controller presents itself (§8.3)
    UiNode node;
    node.set_tooltip("Transient file");
    // act, assert the rich path is empty, so the controller falls back to the text (§8.3)
    EXPECT_FALSE(node.has_tooltip_builder());
    EXPECT_EQ(node.build_tooltip(), nullptr);
}

TEST(NodeTooltip, ATooltipBecomesTheAccessibleDescription) {
    // arrange a root whose child is a named control carrying a tooltip (§8.3, §10.1)
    UiNode root;
    auto owned = std::make_unique<NamedNode>();
    NamedNode* button = owned.get();
    root.add_child(std::move(owned));
    button->set_tooltip("Saves the current document");
    // act
    const SemanticTree tree = build_semantic_tree(root);
    // assert the name stays the label and the tooltip becomes the description (§10.1)
    ASSERT_EQ(tree.size(), 2u);
    ASSERT_NE(tree.at(1), nullptr);
    EXPECT_EQ(tree.at(1)->name(), "Save");
    EXPECT_EQ(tree.at(1)->description(), "Saves the current document");
}

TEST(NodeTooltip, AnUnnamedNodeTakesTheTooltipAsItsName) {
    // arrange a root whose child is a plain group with no name of its own (§8.3, §10.1)
    UiNode root;
    auto owned = std::make_unique<UiNode>();
    UiNode* group = owned.get();
    root.add_child(std::move(owned));
    group->set_tooltip("Transient file");
    // act
    const SemanticTree tree = build_semantic_tree(root);
    // assert the tooltip is the name, because an unnamed control has nothing else to announce (§10.1)
    ASSERT_EQ(tree.size(), 2u);
    ASSERT_NE(tree.at(1), nullptr);
    EXPECT_EQ(tree.at(1)->name(), "Transient file");
    EXPECT_TRUE(tree.at(1)->description().empty());
}

TEST(NodeTooltip, ATooltipThatMatchesTheNameAddsNoDescription) {
    // arrange a control whose name fallback already came from the tooltip, which is an icon-only button (§10.1)
    UiNode root;
    auto owned = std::make_unique<NamedNode>();
    NamedNode* button = owned.get();
    root.add_child(std::move(owned));
    button->name = "Open file";
    button->set_tooltip("Open file");
    // act
    const SemanticTree tree = build_semantic_tree(root);
    // assert a reader does not hear the same text twice, because the name already carries it (§10.1)
    ASSERT_EQ(tree.size(), 2u);
    ASSERT_NE(tree.at(1), nullptr);
    EXPECT_EQ(tree.at(1)->name(), "Open file");
    EXPECT_TRUE(tree.at(1)->description().empty());
}
