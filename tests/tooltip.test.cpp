#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "albor/application/tooltip_controller.h"
#include "albor/core/constraints.h"
#include "albor/input/input_controller.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/sized_box_layout.h"
#include "albor/style/theme.h"
#include "albor/style/theme_builder.h"
#include "albor/text/text_engine.h"
#include "albor/ui/tooltip.h"
#include "albor/ui/tooltip_view.h"
#include "albor/ui/ui_node.h"
#include "albor/widgets/widget.h"

using namespace albor;

namespace
{
    // the text double that measures one line per wrapped chunk, which keeps the tooltip checks off any shaper (§9.1)
    class StubTextEngine final : public TextEngine
    {
    public:
        [[nodiscard]] TextLayout measure(std::string_view text, float max_width) const override {
            // the default size overload forwards to the explicit one, which is the whole implementation (§9.1)
            return measure(text, max_width, DEFAULT_FONT_SIZE);
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            // an empty run carries no glyphs, so the bubble measures to its padding (§9.1)
            if (text.empty())
                return TextLayout{};
            // the double advances half a font size per byte, which stands in for shaping without a font backend (§9.1)
            const float natural = static_cast<float>(text.size()) * font_size * 0.5f;
            // the run wraps at the offered width, which is what a real engine does for a long tooltip (§9.1)
            const float width = max_width > 0.0f ? std::min(natural, max_width) : natural;
            // the height is one line per wrapped chunk, which is what the bubble frames (§8.2)
            const float lines = width > 0.0f ? std::ceil(natural / width) : 1.0f;
            TextLayout layout;
            // the measured extent is what a tooltip bubble sizes itself around (§8.2)
            layout.size = Size{.width = width, .height = font_size * 1.4f * std::max(1.0f, lines)};
            return layout;
        }

        [[nodiscard]] bool ready() const override { return true; }
    };
    // the text double that records the direction its caller declares, which the wiring of a tooltip is about (§9.2)
    class DirectionTextEngine final : public TextEngine
    {
    public:
        // the direction the last measure declared, which a test reads back (§9.2)
        mutable TextDirection declared = TextDirection::Inherit;

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width) const override {
            // the default size overload forwards to the explicit one, which is the whole implementation (§9.1)
            return measure(text, max_width, DEFAULT_FONT_SIZE);
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            // the extent is fixed, because the check is about the declared direction rather than the shape (§9.2)
            (void)text;
            (void)max_width;
            return TextLayout{.size = Size{.width = 40.0f, .height = font_size}};
        }

        [[nodiscard]] TextLayout measure(std::string_view text, float max_width, float font_size, TextDirection direction) const override {
            // the declared base is recorded, because it is what the controller hands its engine (§9.2)
            declared = direction;
            return measure(text, max_width, font_size);
        }

        [[nodiscard]] bool ready() const override { return true; }
    };
} // namespace

TEST(TooltipLifecycle, AHoveredTargetShowsAfterTheArmDelay) {
    // arrange a root and a target the controller can present over (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Save the document");
    target.arrange(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{80.0f, 24.0f}));
    // act hover the target and run half the delay, which must not show a bubble (§8.3)
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY * 0.5f);
    // assert the tooltip is still arming and nothing was added to the root (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Arming);
    EXPECT_TRUE(root.overlays().empty());
    // act run the whole delay, which is the conventional half second (§8.3)
    tips.advance(TooltipController::ARM_DELAY);
    // assert the bubble is an overlay carrying the target's text (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Save the document");
    EXPECT_EQ(tips.phase(), TooltipPhase::Visible);
}

TEST(TooltipLifecycle, AMixedTooltipMeasuresInTheTreesReadingDirection) {
    // arrange a target inside a right to left tree, whose tooltip mixes both scripts (§9.2)
    UiNode root;
    root.set_reading_direction(ReadingDirection::RightToLeft);
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    auto target = std::make_unique<UiNode>();
    UiNode* target_ptr = target.get();
    target->set_tooltip("abc \xD7\x90\xD7\x91\xD7\x92");
    root.add_child(std::move(target));
    target_ptr->arrange(Rect::from_origin_size(Point{100.0f, 100.0f}, Size{80.0f, 24.0f}));
    DirectionTextEngine text;
    TooltipController tips(root, text);
    // act the bubble is armed and shown, which measures the tooltip text (§8.3)
    tips.set_target(target_ptr);
    tips.advance(TooltipController::ARM_DELAY * 2.0f);
    // assert the tree's direction reached the engine, which is what orders a mixed tooltip (§9.2)
    EXPECT_EQ(text.declared, TextDirection::Rtl);
    // assert the bubble carries the text, so the measure was the one the paint reads (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "abc \xD7\x90\xD7\x91\xD7\x92");
}

TEST(TooltipLifecycle, AnAdjacentTargetShowsAfterTheWarmDelay) {
    // arrange two targets and one shown bubble, which is the adjacent control case (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode first;
    first.set_tooltip("Cut");
    first.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    UiNode second;
    second.set_tooltip("Copy");
    second.arrange(Rect::from_origin_size(Point{110.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&first);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act move onto the adjacent target and run a very short pass (§8.3)
    tips.set_target(&second);
    tips.advance(0.001f);
    // assert the old bubble left and the new one is still arming, because the warm tick is 50 ms (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Arming);
    EXPECT_TRUE(root.overlays().empty());
    // act run the warm delay, which is what makes a toolbar scan quick (§8.3)
    tips.advance(TooltipController::WARM_ARM_DELAY);
    // assert the adjacent target presents after 50 ms rather than 500 ms (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Copy");
}

TEST(TooltipLifecycle, ASecondAdjacentTargetStaysWarm) {
    // arrange a shown bubble and a third control, which a quick toolbar scan reaches before the second opens (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode first;
    first.set_tooltip("Cut");
    first.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    UiNode second;
    second.set_tooltip("Copy");
    second.arrange(Rect::from_origin_size(Point{110.0f, 20.0f}, Size{80.0f, 24.0f}));
    UiNode third;
    third.set_tooltip("Paste");
    third.arrange(Rect::from_origin_size(Point{200.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&first);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act move to the second, then to the third before the second opens (§8.3)
    tips.set_target(&second);
    tips.advance(TooltipController::WARM_ARM_DELAY * 0.5f);
    tips.set_target(&third);
    tips.advance(TooltipController::WARM_ARM_DELAY);
    // assert the third still opens quickly, because the warmth is not reset by an unshown target (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Paste");
}

TEST(TooltipLifecycle, AGapWithinTheGraceKeepsTheWarmDelay) {
    // arrange a shown bubble whose pointer leaves for a moment, which starts the grace (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode first;
    first.set_tooltip("Cut");
    first.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    UiNode second;
    second.set_tooltip("Copy");
    second.arrange(Rect::from_origin_size(Point{110.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&first);
    tips.advance(TooltipController::ARM_DELAY);
    tips.set_target(nullptr);
    ASSERT_EQ(tips.phase(), TooltipPhase::Warmup);
    // act spend part of the grace and land on the adjacent target (§8.3)
    tips.advance(TooltipController::WARM_GRACE * 0.5f);
    tips.set_target(&second);
    tips.advance(TooltipController::WARM_ARM_DELAY);
    // assert the warmth survived the gap, so the adjacent target still opens quickly (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Visible);
    EXPECT_EQ(root.overlays().size(), 1U);
}

TEST(TooltipLifecycle, TheGraceExpiresToHidden) {
    // arrange a shown bubble whose pointer left, which starts the grace (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    tips.set_target(nullptr);
    ASSERT_EQ(tips.phase(), TooltipPhase::Warmup);
    // act run the whole grace, because nothing adjacent was reached (§8.3)
    tips.advance(TooltipController::WARM_GRACE);
    // assert the controller is idle and the next target would be cold again (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Hidden);
    EXPECT_TRUE(root.overlays().empty());
}

TEST(TooltipLifecycle, AVisibleTooltipDismissesAfterTenSeconds) {
    // arrange a shown bubble, which waits the fixed timeout before it leaves (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act run the whole visible timeout, because the pointer never left (§8.3)
    tips.advance(TooltipController::VISIBLE_TIMEOUT);
    // assert the bubble left and the warmth still covers the next target (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Warmup);
    EXPECT_TRUE(root.overlays().empty());
}

TEST(TooltipLifecycle, APressDismissesAndSuppressesUntilThePointerMoves) {
    // arrange a shown bubble, which a press dismisses at once (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act press, which dismisses the bubble even though the pointer stays (§8.3)
    tips.dismiss();
    // assert the bubble left and the same target stays quiet (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Hidden);
    EXPECT_TRUE(root.overlays().empty());
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    EXPECT_EQ(tips.phase(), TooltipPhase::Hidden);
    // act leave the target and come back, which clears the suppression (§8.3)
    tips.pointer_left();
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    // assert a fresh hover arms again, because the pointer moved on (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Visible);
}

TEST(TooltipLifecycle, ALongTooltipWrapsInsideThePlate) {
    // arrange a target whose text is far wider than the bubble ceiling (§8.2, §8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip(std::string(120, 'x'));
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    // act
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    // assert the plate stays inside the ceiling and its padding does not eat the run (§8.2, §8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    const TooltipStyle& style = view->style();
    EXPECT_LE(view->bounds().width, style.max_width);
    EXPECT_GE(view->bounds().width, view->layout().size.width + style.padding_horizontal * 2.0f);
}

TEST(TooltipLifecycle, ADismissalSurvivesAnUnrelatedGesture) {
    // arrange a shown bubble that a press dismissed, which leaves the target suppressed (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    tips.dismiss();
    // act dismiss again from a hidden controller, which a later key or wheel does (§8.3)
    tips.dismiss();
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    // assert the same target stays quiet, because the pointer never left it (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Hidden);
    EXPECT_TRUE(root.overlays().empty());
}

TEST(TooltipLifecycle, ABlurDoesNotSuppressTheTarget) {
    // arrange a shown bubble, which a window that loses key status hides (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act
    tips.dismiss_transient();
    // assert a returning window may show the same target again, because the pointer never moved (§8.3)
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    EXPECT_EQ(tips.phase(), TooltipPhase::Visible);
}

TEST(TooltipLifecycle, ADynamicTextUpdateWhileArmingShowsTheLatestText) {
    // arrange an armed target whose text changes before the delay elapses (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY * 0.4f);
    ASSERT_EQ(tips.phase(), TooltipPhase::Arming);
    // act change the text before the delay elapses, which a binding may do (§8.3)
    target.set_tooltip("Copy");
    tips.advance(TooltipController::ARM_DELAY);
    // assert the bubble presents the text the target carries when it opens (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Copy");
}

TEST(TooltipLifecycle, AShrinkingViewReplacesTheVisibleBubble) {
    // arrange a shown bubble near the bottom right of a wide view (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{350.0f, 260.0f}, Size{40.0f, 20.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(root.overlays().size(), 1U);
    const Rect before = root.overlays().front()->bounds();
    // act shrink the view, which a resize reports (§5.3, §8.3)
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 120.0f}));
    tips.advance(0.016f);
    // assert the bubble was placed again inside the new edges rather than left outside them (§8.3)
    const Rect after = root.overlays().front()->bounds();
    EXPECT_NE(after, before);
    EXPECT_GE(after.x, 4.0f);
    EXPECT_GE(after.y, 4.0f);
    EXPECT_LE(after.x + after.width, 196.0f + 0.01f);
    EXPECT_LE(after.y + after.height, 116.0f + 0.01f);
}

TEST(TooltipLifecycle, AChangedTextRebuildsTheVisibleBubble) {
    // arrange a shown bubble whose target text changes under the pointer (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.set_tooltip("Cut");
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act change the text, which the next frame notices (§8.3)
    target.set_tooltip("Cut the row");
    tips.advance(0.016f);
    // assert the stale bubble left and the new text arms with the warm delay (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Arming);
    EXPECT_TRUE(root.overlays().empty());
    tips.advance(TooltipController::WARM_ARM_DELAY);
    // assert the rebuilt bubble carries the new text (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const auto* view = dynamic_cast<const TooltipView*>(root.overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Cut the row");
}

TEST(TooltipTarget, AContainerTooltipCoversItsDescendant) {
    // arrange a container with a tooltip and a leaf without one, which is the sidebar row case (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    auto row_owned = std::make_unique<UiNode>();
    UiNode* row = row_owned.get();
    root.add_child(std::move(row_owned));
    row->set_tooltip("Transient files");
    auto leaf_owned = std::make_unique<UiNode>();
    UiNode* leaf = leaf_owned.get();
    row->add_child(std::move(leaf_owned));
    // act point the controller at the leaf, which carries no tooltip itself (§8.3)
    tips.set_target(leaf);
    // assert the nearest tooltipped ancestor is the target, so the row covers its content (§8.3)
    EXPECT_EQ(tips.target(), row);
}

TEST(TooltipTarget, AnEmptyTooltipLeavesTheAncestorInCharge) {
    // arrange a row with hover text and a leaf that clears its own (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    auto row_owned = std::make_unique<UiNode>();
    UiNode* row = row_owned.get();
    root.add_child(std::move(row_owned));
    row->set_tooltip("Transient files");
    auto leaf_owned = std::make_unique<UiNode>();
    UiNode* leaf = leaf_owned.get();
    row->add_child(std::move(leaf_owned));
    // act the leaf writes the empty string, which means it has no tooltip of its own (§8.3)
    leaf->set_tooltip("");
    tips.set_target(leaf);
    // assert the ancestor still applies, because an empty text is not an own tooltip (§8.3)
    EXPECT_EQ(tips.target(), row);
}

TEST(TooltipTarget, TheInnerTooltipWinsOverItsParent) {
    // arrange a container and a leaf that both carry a tooltip (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    auto row_owned = std::make_unique<UiNode>();
    UiNode* row = row_owned.get();
    root.add_child(std::move(row_owned));
    row->set_tooltip("Transient files");
    auto leaf_owned = std::make_unique<UiNode>();
    UiNode* leaf = leaf_owned.get();
    row->add_child(std::move(leaf_owned));
    leaf->set_tooltip("Rename the file");
    // act
    tips.set_target(leaf);
    // assert the leaf wins, because the deepest tooltip is the one the pointer names (§8.3)
    EXPECT_EQ(tips.target(), leaf);
}

TEST(TooltipTarget, ARichBuilderSuppliesThePresentation) {
    // arrange a target whose tooltip is a subtree rather than a string (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    target.set_tooltip_builder([] {
        // the rich bubble is a real node, so the measure and arrange path is exercised (§8.2, §8.3)
        TextLayout layout;
        layout.size = Size{.width = 80.0f, .height = 20.0f};
        auto bubble = std::make_unique<TooltipView>("Rich", layout);
        bubble->set_explicit_id("rich-bubble");
        return bubble;
    });
    // act
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    // assert the presented overlay is the subtree the builder returned (§8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    EXPECT_EQ(root.overlays().front()->identity().explicit_id, "rich-bubble");
    // assert the controller measured and placed the rich subtree where the bubble belongs (§8.2, §8.3)
    const Rect expected = place_tooltip(target.bounds(), Size{.width = 98.0f, .height = 30.0f}, root.bounds(), 6.0f, 4.0f);
    EXPECT_EQ(root.overlays().front()->bounds(), expected);
}

TEST(TooltipTarget, ARichBuilderWithANestedLayoutIsArranged) {
    // arrange a target whose rich tooltip is a column of two fixed boxes (§8.2, §8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    UiNode target;
    target.arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    target.set_tooltip_builder([] {
        // the column is the author's rich content, which the controller measures and arranges (§8.2)
        auto column = std::make_unique<ColumnLayout>();
        // the first row is a fixed box, so its arranged extent is what the test reads (§8.2)
        auto top = std::make_unique<SizedBoxLayout>();
        top->set_width(40.0f);
        top->set_height(10.0f);
        column->add_child(std::move(top));
        // the second row is taller, which makes the column arrange two different extents (§8.2)
        auto bottom = std::make_unique<SizedBoxLayout>();
        bottom->set_width(60.0f);
        bottom->set_height(12.0f);
        column->add_child(std::move(bottom));
        return column;
    });
    // act
    tips.set_target(&target);
    tips.advance(TooltipController::ARM_DELAY);
    // assert the controller arranged the rich subtree and its children inside the bubble (§8.2, §8.3)
    ASSERT_EQ(root.overlays().size(), 1U);
    const UiNode* content = root.overlays().front().get();
    ASSERT_EQ(content->child_count(), 2U);
    const UiNode* top = content->child_at(0);
    const UiNode* bottom = content->child_at(1);
    ASSERT_NE(top, nullptr);
    ASSERT_NE(bottom, nullptr);
    EXPECT_FLOAT_EQ(top->bounds().height, 10.0f);
    EXPECT_FLOAT_EQ(bottom->bounds().height, 12.0f);
    EXPECT_GE(bottom->bounds().y, top->bounds().y + top->bounds().height);
    EXPECT_GE(top->bounds().x, content->bounds().x);
    EXPECT_GE(bottom->bounds().x, content->bounds().x);
    EXPECT_LE(bottom->bounds().x + bottom->bounds().width, content->bounds().x + content->bounds().width);
    EXPECT_LE(bottom->bounds().y + bottom->bounds().height, content->bounds().y + content->bounds().height);
}

TEST(TooltipViewChecks, ATooltipOverlayTakesNoPointerInput) {
    // arrange a placed bubble, which sits over the control that owns it (§8.3)
    TooltipStyle style;
    TextLayout layout;
    layout.size = Size{.width = 60.0f, .height = 18.0f};
    TooltipView view("Tip", layout, style);
    view.arrange(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{78.0f, 28.0f}));
    // act
    const bool hit = view.hit_test(Point{20.0f, 20.0f});
    // assert the point inside the bubble is not a hit, so the hover stays on the control (§8.3)
    EXPECT_FALSE(hit);
}

TEST(TooltipViewChecks, AMoveDamagesTheOldCast) {
    // arrange a placed bubble whose cast paints outside the plate (§6.1, §6.2)
    TooltipStyle style;
    TextLayout layout;
    layout.size = Size{.width = 60.0f, .height = 18.0f};
    auto owned = std::make_unique<TooltipView>("Tip", layout, style);
    TooltipView* view = owned.get();
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    root.add_overlay(std::move(owned));
    view->place(Rect::from_origin_size(Point{50.0f, 50.0f}, Size{80.0f, 24.0f}), root.bounds());
    const Rect old_visual = view->visual_bounds();
    root.clear_damage_region();
    // act move the bubble, which a scrolled target asks for (§8.3)
    view->place(Rect::from_origin_size(Point{200.0f, 150.0f}, Size{80.0f, 24.0f}), root.bounds());
    // assert the damage covers the old cast, because its fringe is still on the surface (§6.1)
    const std::optional<Rect>& damage = root.damage_region();
    ASSERT_TRUE(damage.has_value());
    EXPECT_LE(damage->x, old_visual.x);
    EXPECT_LE(damage->y, old_visual.y);
    EXPECT_GE(damage->x + damage->width, old_visual.x + old_visual.width);
    EXPECT_GE(damage->y + damage->height, old_visual.y + old_visual.height);
}

TEST(TooltipViewChecks, TheBubbleFramesItsRunWithTheStylePadding) {
    // arrange a run of known extent and the default padding, which the bubble adds on every side (§8.2)
    TextLayout layout;
    layout.size = Size{.width = 60.0f, .height = 18.0f};
    TooltipStyle style;
    TooltipView view("Tip", layout, style);
    // act
    Size measured{};
    view.measure(SizeConstraints::unconstrained(), measured);
    // assert the run plus the padding is the extent the controller places (§8.2, §8.3)
    EXPECT_EQ(view.bubble_size(), (Size{.width = 78.0f, .height = 28.0f}));
    EXPECT_EQ(measured, (Size{.width = 78.0f, .height = 28.0f}));
}

TEST(TooltipPlacement, TheBubbleStaysBelowWithRoom) {
    // arrange an anchor in the middle of the view, where the bubble fits below (§8.3)
    const Rect viewport = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f});
    const Rect anchor = Rect::from_origin_size(Point{100.0f, 100.0f}, Size{80.0f, 24.0f});
    // act
    const Rect bubble = place_tooltip(anchor, Size{.width = 120.0f, .height = 40.0f}, viewport, 6.0f, 4.0f);
    // assert the bubble hangs below the anchor by the gap and is centred on it (§8.3)
    EXPECT_FLOAT_EQ(bubble.y, 130.0f);
    EXPECT_FLOAT_EQ(bubble.x, 80.0f);
}

TEST(TooltipPlacement, TheBubbleFlipsAboveNearTheBottom) {
    // arrange an anchor near the bottom, where a bubble below would leave the view (§8.3)
    const Rect viewport = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f});
    const Rect anchor = Rect::from_origin_size(Point{100.0f, 260.0f}, Size{80.0f, 24.0f});
    // act
    const Rect bubble = place_tooltip(anchor, Size{.width = 120.0f, .height = 40.0f}, viewport, 6.0f, 4.0f);
    // assert the bubble flipped above and still keeps its inset from the top (§8.3)
    EXPECT_LT(bubble.y + bubble.height, anchor.y);
    EXPECT_GE(bubble.y, 4.0f);
}

TEST(TooltipPlacement, TheBubbleClampsInsideTheViewport) {
    // arrange an anchor at each side edge, where the centred bubble would leave the view (§8.3)
    const Rect viewport = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f});
    const Size size{.width = 120.0f, .height = 40.0f};
    // act
    const Rect leading = place_tooltip(Rect::from_origin_size(Point{0.0f, 100.0f}, Size{40.0f, 24.0f}), size, viewport, 6.0f, 4.0f);
    const Rect trailing = place_tooltip(Rect::from_origin_size(Point{360.0f, 100.0f}, Size{40.0f, 24.0f}), size, viewport, 6.0f, 4.0f);
    // assert both edges clamp to the inset rather than clipping the text (§8.3)
    EXPECT_FLOAT_EQ(leading.x, 4.0f);
    EXPECT_FLOAT_EQ(trailing.x, 276.0f);
}

TEST(TooltipPlacement, AZeroSizedAnchorStillPlacesTheBubble) {
    // arrange an anchor with no extent, which an unarranged target may supply (§8.2)
    const Rect viewport = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f});
    // act
    const Rect bubble = place_tooltip(Rect{}, Size{.width = 120.0f, .height = 40.0f}, viewport, 6.0f, 4.0f);
    const Rect empty = place_tooltip(Rect{}, Size{}, viewport, 6.0f, 4.0f);
    // assert both land on the leading inset with their own extent, which never turns into a NaN (§8.3)
    EXPECT_FLOAT_EQ(bubble.x, 4.0f);
    EXPECT_FLOAT_EQ(bubble.y, 6.0f);
    EXPECT_FLOAT_EQ(bubble.width, 120.0f);
    EXPECT_FLOAT_EQ(bubble.height, 40.0f);
    EXPECT_FLOAT_EQ(empty.x, 4.0f);
    EXPECT_FLOAT_EQ(empty.y, 6.0f);
    EXPECT_FLOAT_EQ(empty.width, 0.0f);
    EXPECT_FLOAT_EQ(empty.height, 0.0f);
}

TEST(TooltipLifecycle, ARemovedTargetDismissesTheVisibleTooltip) {
    // arrange a shown bubble over a target that is about to leave the tree (§8.3)
    UiNode root;
    root.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{400.0f, 300.0f}));
    StubTextEngine text;
    TooltipController tips(root, text);
    InputController input;
    input.attach(root);
    input.set_subtree_released_handler([&tips](UiNode* node) { tips.forget(node); });
    auto owned = std::make_unique<UiNode>();
    UiNode* row = owned.get();
    root.add_child(std::move(owned));
    row->set_tooltip("Transient files");
    row->arrange(Rect::from_origin_size(Point{20.0f, 20.0f}, Size{80.0f, 24.0f}));
    tips.set_target(row);
    tips.advance(TooltipController::ARM_DELAY);
    ASSERT_EQ(tips.phase(), TooltipPhase::Visible);
    // act remove the row, which reports the subtree before it dies (§8.3)
    const std::unique_ptr<UiNode> removed = root.remove_child(row);
    // assert the bubble left and no timer names the destroyed node (§8.3)
    EXPECT_EQ(tips.phase(), TooltipPhase::Hidden);
    EXPECT_TRUE(root.overlays().empty());
    EXPECT_EQ(tips.target(), nullptr);
}

TEST(TooltipStyleChecks, TheThemedStyleResolvesTheBubbleTokens) {
    // arrange a preset theme, which an application installs over the window (§8.4)
    const Theme theme = Theme::pro_dark(Accents{});
    // act
    const TooltipStyle style = tooltip_style(theme);
    // assert every token the bubble paints comes from the theme rather than a literal (§8.4)
    EXPECT_EQ(style.background, theme.palette().panel_background[state_index(ControlState::Normal)]);
    EXPECT_EQ(style.border, theme.palette().panel_border[state_index(ControlState::Normal)]);
    EXPECT_EQ(style.text, theme.palette().label_foreground[state_index(ControlState::Normal)]);
    EXPECT_FLOAT_EQ(style.corner_radius, theme.metrics().panel_radius);
    EXPECT_FLOAT_EQ(style.font_size, theme.typography().caption);
}
