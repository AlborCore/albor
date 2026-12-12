#include <cstddef>
#include <memory>
#include <utility>

#include <gtest/gtest.h>

#include "albor/accessibility/accessibility_adapter.h"
#include "albor/accessibility/accessibility_session.h"
#include "albor/runtime/binding_engine.h"
#include "albor/semantics/semantic_node.h"
#include "albor/semantics/semantic_provider.h"
#include "albor/text/text_engine.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/widgets/text_field.h"
#include "albor/window/popup_host.h"

using namespace albor;

namespace
{
    // the label child the button publishes, which carries an accessible name of its own (§10.1)
    class LabelProvider final : public SemanticProvider
    {
    public:
        // the index is what distinguishes one child from another, so an order assertion can read it (§10.1)
        explicit LabelProvider(std::size_t index) :
            m_index(index) {}

        SemanticNode semantic_node() const override {
            // the node is static text, which assistive technology announces without an action (§10.1)
            SemanticNode node{SemanticRole::Label};
            // the name carries the index, so a reader can tell which child it reached (§10.1)
            node.set_name("label" + std::to_string(m_index));
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }

    private:
        // which child this provider is, which the name carries (§10.1)
        std::size_t m_index;
    };

    // the provider a suite publishes, which is a button over two labels (§10.1, AD-09)
    class ButtonProvider final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the node is a button with an accessible name, which is the minimum assistive technology reads (§10.1)
            SemanticNode node{SemanticRole::Button};
            // the name is what a screen reader speaks, so it is the whole point of the node (§10.1)
            node.set_name("Save");
            // the action is what assistive technology invokes when it presses the control (§10.1)
            (void)node.add_action("activate", [this] { m_presses++; });
            return node;
        }

        std::size_t semantic_child_count() const override { return 2; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t index) const override {
            // an index past the end names no child, which the protocol treats as absent (§10.1)
            if (index >= 2)
                return nullptr;
            // the child is a label carrying the index, which makes the order observable (§10.1)
            return std::make_unique<LabelProvider>(index);
        }

        // how many times assistive technology pressed the control, which the tree copy cannot observe (§10.2)
        mutable std::size_t m_presses = 0;
    };

    // the bridge double the session checks drive, which records what the session asked it to publish (§10.2)
    class RecordingAdapter final : public accessibility::AccessibilityAdapter
    {
    public:
        // whether the double models a window scoped bridge, which is what macOS and Windows build (§10.2)
        bool window_scoped = true;

        // the window the bridge was last attached to, which a switch assertion reads (§10.2)
        const void* attached = nullptr;

        // how many nodes the last publication held (§10.2)
        std::size_t published = 0;

        // how many times a publication arrived, which proves a repeated detach did not republish (§10.2)
        std::size_t publishes = 0;

        void attach_window(NativeWindowHandle window) override {
            // the attached window is recorded, because a session switch is what the test observes (§10.2)
            attached = window.object();
        }

        void publish(const SemanticTree& tree) override {
            // the publication size is recorded, because the session must republish the right tree (§10.2)
            published = tree.size();
            // the count proves a repeated detach did not publish the main tree again (§10.2)
            publishes++;
        }

        void detach_window() override {
            // a detached bridge names no window and holds no publication (§10.2)
            attached = nullptr;
            published = 0;
        }

        [[nodiscard]] std::size_t published_node_count() const override { return published; }

        [[nodiscard]] bool application_scoped() const override { return !window_scoped; }
    };

    // the text engine double a field test measures against, which draws nothing (§9.1)
    class EmptyTextEngine final : public TextEngine
    {
    public:
        // override: the empty layout is enough for a menu structure test (§9.1)
        [[nodiscard]] TextLayout measure(std::string_view, float) const override { return {}; }

        // override: the empty layout at the explicit size, because the field asks for both (§9.1)
        [[nodiscard]] TextLayout measure(std::string_view, float, float) const override { return {}; }

        // override: the engine reports ready, because the field checks the flag before it opens (§9.1)
        [[nodiscard]] bool ready() const override { return true; }
    };

} // namespace

// the bridge every accessibility check runs over, which every desktop platform now provides (§10.2, BDG-10)
class AccessibilityBridge : public ::testing::Test
{
protected:
    void SetUp() override {
        // the three desktop platforms must provide a bridge, so a missing one fails rather than skips (§10.2, BDG-10)
        ASSERT_TRUE(accessibility::AccessibilityAdapter::available()) << "this platform must install the accessibility adapter";
    }
};

TEST_F(AccessibilityBridge, ABuildThatHasABridgeSaysSo) {
    // assert the bridge exists on this platform, because the adapter it was built with publishes one (§10.2)
    EXPECT_TRUE(accessibility::AccessibilityAdapter::available());
}

TEST_F(AccessibilityBridge, TheFactoryHandsBackABridge) {
    // act
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    // assert
    ASSERT_NE(adapter, nullptr);
}

TEST_F(AccessibilityBridge, ANewBridgeHasPublishedNothing) {
    // arrange
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    // assert a bridge that has never published reports nothing (§10.2)
    EXPECT_EQ(adapter->published_node_count(), 0U);
}

TEST_F(AccessibilityBridge, PublishingReportsHowManyNodesItCarries) {
    // arrange
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    SemanticTree tree;
    tree.build_from(ButtonProvider());
    // act
    adapter->publish(tree);
    // assert the count is the whole tree, which is the coverage a test reads (§10.2)
    EXPECT_EQ(adapter->published_node_count(), 3U);
}

TEST_F(AccessibilityBridge, PublishingTwiceReplacesRatherThanAccumulates) {
    // arrange
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    SemanticTree first;
    first.build_from(ButtonProvider());
    SemanticTree second;
    second.build_from(ButtonProvider());
    // act
    adapter->publish(first);
    adapter->publish(second);
    // assert assistive technology reads one tree at a time, so the count is not the sum (§10.2)
    EXPECT_EQ(adapter->published_node_count(), 3U);
}

TEST_F(AccessibilityBridge, PublishingWithoutAWindowIsStillAccepted) {
    // arrange
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    SemanticTree tree;
    tree.build_from(ButtonProvider());
    // act, assert a headless publication is held, because automation publishes with no screen reader (§10.2)
    adapter->publish(tree);
    EXPECT_EQ(adapter->published_node_count(), 3U);
}

TEST_F(AccessibilityBridge, ASessionSwitchesAWindowScopedPublicationToAPopupAndBack) {
    // arrange a window scoped bridge double and a main tree plus a popup menu (§10.2)
    auto adapter = std::make_unique<RecordingAdapter>();
    RecordingAdapter* record = adapter.get();
    accessibility::AccessibilitySession session(std::move(adapter));
    ASSERT_TRUE(session.available());
    int main_window = 1;
    int popup_window = 2;
    SemanticTree main;
    main.add(SemanticNode{SemanticRole::Window});
    SemanticTree popup;
    const std::size_t menu = popup.add(SemanticNode{SemanticRole::Menu});
    popup.add(SemanticNode{SemanticRole::MenuItem}, menu);
    // act the main window is attached and published (§10.2)
    session.attach_main(NativeWindowHandle::from_object(&main_window), main);
    // assert the main window and tree are the first publication (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(session.published_node_count(), main.size());
    // act the popup becomes the active surface, which is what opening a menu does (§10.2, §18.2)
    session.attach_popup(NativeWindowHandle::from_object(&popup_window), popup);
    // assert a window scoped bridge moved to the popup and published its tree (§10.2)
    EXPECT_EQ(record->attached, &popup_window);
    EXPECT_EQ(session.published_node_count(), popup.size());
    // act the popup closes, which returns the publication to the main window (§10.2)
    session.detach_popup(main);
    // assert the bridge moved back and republished the main tree (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(session.published_node_count(), main.size());
}

TEST_F(AccessibilityBridge, ASessionKeepsAnApplicationScopedBridgeOnItsBus) {
    // arrange an application scoped bridge double, which is what the Linux adapter builds (§10.2)
    auto adapter = std::make_unique<RecordingAdapter>();
    RecordingAdapter* record = adapter.get();
    record->window_scoped = false;
    accessibility::AccessibilitySession session(std::move(adapter));
    int main_window = 1;
    int popup_window = 2;
    SemanticTree main;
    main.add(SemanticNode{SemanticRole::Window});
    SemanticTree popup;
    popup.add(SemanticNode{SemanticRole::Menu});
    // act the main tree is attached, then the popup tree is published (§10.2)
    session.attach_main(NativeWindowHandle::from_object(&main_window), main);
    session.attach_popup(NativeWindowHandle::from_object(&popup_window), popup);
    // assert the one application bridge stayed attached and only its publication changed (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(session.published_node_count(), popup.size());
    // act the popup closes, which republishes the main tree on the same bridge (§10.2)
    session.detach_popup(main);
    // assert the application scoped bridge never moved windows and returned to the main tree (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(session.published_node_count(), main.size());
}

TEST_F(AccessibilityBridge, ASessionDetachesWhenAPopupHasNoMainWindow) {
    // arrange a session whose popup is attached before any main window is named (§10.2)
    auto adapter = std::make_unique<RecordingAdapter>();
    RecordingAdapter* record = adapter.get();
    accessibility::AccessibilitySession session(std::move(adapter));
    SemanticTree main;
    main.add(SemanticNode{SemanticRole::Window});
    SemanticTree popup;
    popup.add(SemanticNode{SemanticRole::Menu});
    // act
    session.attach_popup(NativeWindowHandle::from_object(record), popup);
    // assert the popup is published while no main window exists (§10.2)
    EXPECT_EQ(session.published_node_count(), popup.size());
    // act the popup closes with no main window to return to (§10.2)
    session.detach_popup(main);
    // assert the session detaches instead of publishing a tree it never attached (§10.2)
    EXPECT_EQ(session.published_node_count(), 0U);
    EXPECT_EQ(record->attached, nullptr);
}

TEST_F(AccessibilityBridge, ASessionIgnoresARepeatedPopupDetach) {
    // arrange a session with a main window and a published popup (§10.2)
    auto adapter = std::make_unique<RecordingAdapter>();
    RecordingAdapter* record = adapter.get();
    accessibility::AccessibilitySession session(std::move(adapter));
    int main_window = 1;
    SemanticTree main;
    main.add(SemanticNode{SemanticRole::Window});
    SemanticTree popup;
    popup.add(SemanticNode{SemanticRole::Menu});
    session.attach_main(NativeWindowHandle::from_object(&main_window), main);
    session.attach_popup(NativeWindowHandle::from_object(record), popup);
    // act the popup is detached twice, which a close callback may do (§5.2)
    session.detach_popup(main);
    const std::size_t publishes = record->publishes;
    session.detach_popup(main);
    // assert the second detach leaves the main publication untouched and publishes nothing again (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(record->publishes, publishes);
    EXPECT_EQ(session.published_node_count(), main.size());
    // act the session detaches after the popup was already closed (§10.2)
    session.detach();
    // assert no publication survives the detach (§10.2)
    EXPECT_EQ(session.published_node_count(), 0U);
}

TEST_F(AccessibilityBridge, ASessionWithoutABridgeIsInert) {
    // arrange a session built without a platform bridge, which a headless build may have (§10.2)
    accessibility::AccessibilitySession session(std::unique_ptr<accessibility::AccessibilityAdapter>{});
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Window});
    // assert the session reports no bridge and hands out none (§10.2)
    EXPECT_FALSE(session.available());
    EXPECT_EQ(session.adapter(), nullptr);
    // act every publication entry point is called without a bridge (§10.2)
    session.attach_main(NativeWindowHandle{}, tree);
    session.attach_popup(NativeWindowHandle{}, tree);
    session.detach_popup(tree);
    session.detach();
    // assert the session published nothing, because there was no bridge to publish through (§10.2)
    EXPECT_EQ(session.published_node_count(), 0U);
}

TEST_F(AccessibilityBridge, ADetachedBridgePublishesNothing) {
    // arrange
    const std::unique_ptr<accessibility::AccessibilityAdapter> adapter = accessibility::create_adapter();
    SemanticTree tree;
    tree.build_from(ButtonProvider());
    adapter->publish(tree);
    // act
    adapter->detach_window();
    // assert a closed window takes the publication, because assistive technology must not read a dead tree (§5.2)
    EXPECT_EQ(adapter->published_node_count(), 0U);
}

TEST_F(AccessibilityBridge, AFieldMenuPublishesItsMenuRoleAndRowsThroughTheSession) {
    // arrange a field whose own standard menu is the publication under test (§8.3, §10.1)
    BindingEngine engine;
    EmptyTextEngine text;
    TextField field(&engine, &text, "hello");
    field.arrange(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 30.0f}));
    // the host double captures the card the field would present, which the semantic tree is built from (§5.1)
    class RecordingPopupHost final : public PopupHost
    {
    public:
        // the tree builder the field hands over, which a test invokes to cover the real card (§5.1)
        PopupRootBuilder builder;

        // the fake handle the field records, which no native surface backs (§5.1)
        WindowHandle handle = WindowHandle::from_id(335);

        [[nodiscard]] WindowHandle open_popup(const UiNode&, Rect, Size, PopupRootBuilder root_builder, Color, std::function<void()>) override {
            // the builder is kept, because the test builds the card the field would show (§5.1)
            builder = std::move(root_builder);
            return handle;
        }

        void close_popup(WindowHandle) override {}

        void show_popup(WindowHandle) override {}

        void destroy_popup(WindowHandle) override {}
    };
    RecordingPopupHost host;
    PopupHost* const previous = window_popup_host();
    // the field reaches the double, which records the card without opening a native window (§5.1)
    set_window_popup_host(&host);
    const bool opened = field.request_context_menu(Point{10.0f, 10.0f});
    set_window_popup_host(previous);
    ASSERT_TRUE(opened);
    // act the field's menu is flattened into the semantic tree a session publishes (§10.1, §10.2)
    std::unique_ptr<UiNode> surface = host.builder(engine, text);
    ASSERT_NE(surface, nullptr);
    auto* menu = dynamic_cast<Menu*>(surface.get());
    ASSERT_NE(menu, nullptr);
    SemanticTree tree;
    tree.build_from(*menu);
    auto adapter = std::make_unique<RecordingAdapter>();
    RecordingAdapter* record = adapter.get();
    accessibility::AccessibilitySession session(std::move(adapter));
    int main_window = 1;
    int popup_window = 2;
    SemanticTree main;
    main.add(SemanticNode{SemanticRole::Window});
    session.attach_main(NativeWindowHandle::from_object(&main_window), main);
    session.attach_popup(NativeWindowHandle::from_object(&popup_window), tree);
    // assert the popup publication carries the menu role and the four standard rows (§10.1, §10.2)
    EXPECT_EQ(record->attached, &popup_window);
    EXPECT_EQ(session.published_node_count(), tree.size());
    EXPECT_EQ(tree.count_role(SemanticRole::Menu), 1U);
    EXPECT_EQ(tree.count_role(SemanticRole::MenuItem), 4U);
    EXPECT_NE(tree.find("Copy"), nullptr);
    // act the popup closes, which restores the main publication (§10.2)
    session.detach_popup(main);
    // assert the bridge returned to the main window and its tree (§10.2)
    EXPECT_EQ(record->attached, &main_window);
    EXPECT_EQ(session.published_node_count(), main.size());
}
