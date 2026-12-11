#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>

#include <gtest/gtest.h>

#include "albor/automation/automation_session.h"
#include "albor/automation/semantic_commands.h"
#include "albor/core/json.h"
#include "albor/semantics/semantic_provider.h"

using namespace albor;
using namespace albor::automation;

namespace
{
    // a counter an action can move without capturing anything that dies, which is what a copied node needs (§10.1)
    using PressCount = std::shared_ptr<std::size_t>;

    // the button a scene publishes, which carries the id and the activate action (§10.1, AD-11)
    class ButtonNode final : public SemanticProvider
    {
    public:
        // the counter is shared, because the tree copies this node and the copy must not outlive its own object (§10.1)
        explicit ButtonNode(PressCount presses) :
            m_presses(std::move(presses)) {}

        SemanticNode semantic_node() const override {
            // the node is a button, which is what a press performs (§10.1)
            SemanticNode node{SemanticRole::Button};
            // the id is the only selector a client may use (§18.1, AD-11)
            node.set_explicit_id("save_button");
            // the name is the label, which is what a screen reader speaks (§10.1)
            node.set_name("Save");
            // the action moves the shared counter rather than capturing this, because the tree keeps a copy (§10.1)
            (void)node.add_action("activate", [presses = m_presses] { (*presses)++; });
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }

        // the counter this provider's action moves, which survives the copy the tree keeps (§10.1)
        PressCount m_presses;
    };

    // a node with no author id, which automation must not be able to select (AD-11, §18.1)
    class AnonymousNode final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the node is a label, which carries no action and no id (§10.1)
            SemanticNode node{SemanticRole::Label};
            // the name is set but the id deliberately is not, because an unnamed node is unaddressable (AD-11)
            node.set_name("anonymous");
            // the description is the hover text a tooltip supplies, which the dump carries beside the name (§8.3, §10.1)
            node.set_description("has no author id");
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the viewport the scene publishes, which a client addresses by the id the author wrote (§10.1, AD-11)
    class ViewportNode final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the role is the viewport, which is what a screen reader needs to offer scrolling (§10.1, AD-08)
            SemanticNode node{SemanticRole::ScrollView};
            // the id is the author written one, because that is the only selector automation offers (§18.1, AD-11)
            node.set_explicit_id("log_view");
            // the name is what a reader announces, so it carries the heading (§10.1)
            node.set_name("Log");
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the text field the scene publishes, which carries a value and a selection beside it (§10.1)
    class FieldNode final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the role is an editable field, which is what a client reads a selection from (§10.1)
            SemanticNode node{SemanticRole::TextField};
            // the id is the author written one, because that is the only selector automation offers (§18.1, AD-11)
            node.set_explicit_id("netlist");
            // the name is what a reader announces for the field (§10.1)
            node.set_name("Netlist");
            // the value is the text the field edits, which the selection is relative to (§10.1)
            node.set_value("alpha beta");
            // the selection is the half open byte range a double click leaves behind (§8.3, §10.1)
            node.set_selection(0, 5);
            // the field edits more than one line, which a reader announces (§10.1)
            node.set_multiline(true);
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the unknown-length bar the scene publishes, which carries the state a client reads (§10.1)
    class ProgressBarNode final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the role is a progress bar, which a reader announces as unknown-length (§10.1)
            SemanticNode node{SemanticRole::ProgressBar};
            // the id is the author written one, because that is the only selector automation offers (§18.1, AD-11)
            node.set_explicit_id("download");
            // the name carries no fraction, because the remaining length is unknown (§10.1)
            node.set_name("download");
            // the state is what tells a client the two modes apart (§10.1)
            node.set_indeterminate(true);
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the provider a suite drives, which publishes a button and a label with author ids (§10.1, AD-11)
    class SceneProvider final : public SemanticProvider
    {
    public:
        // the counter is handed in, because the button it publishes must outlive its own provider (§10.1)
        explicit SceneProvider(PressCount shared) :
            presses(std::move(shared)) {}

        SemanticNode semantic_node() const override {
            // the root is a group, which is what a window publishes (§10.1)
            SemanticNode node{SemanticRole::Group};
            // the root carries an id too, because a client may target it (§18.1, AD-11)
            node.set_explicit_id("root");
            // the name is empty, because a window announces no label (§10.1)
            node.set_name("window");
            return node;
        }

        std::size_t semantic_child_count() const override { return 5; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t index) const override {
            // the first child is the identified button, which is what most commands target (§18.1, AD-11)
            if (index == 0)
                return std::make_unique<ButtonNode>(presses);
            // the second child is a node with no author id, which no selector may reach (AD-11)
            if (index == 1)
                return std::make_unique<AnonymousNode>();
            // the third child is the viewport, which a reader reaches by its own role (§10.1)
            if (index == 2)
                return std::make_unique<ViewportNode>();
            // the fourth child is the text field, whose selection a client reads beside its value (§10.1)
            if (index == 3)
                return std::make_unique<FieldNode>();
            // the fifth child is the unknown-length bar, whose state tells the modes apart (§10.1)
            if (index == 4)
                return std::make_unique<ProgressBarNode>();
            // an index past the end names no child (§10.1)
            return nullptr;
        }

    private:
        // the counter the published button's action moves, which must outlive the provider itself (§10.1)
        PressCount presses;
    };

    // the registry the commands are registered into, which a test drives through a session (§10.3)
    struct Fixture
    {
        // the scene every command reads, which a rebuild would replace (§10.3)
        SemanticTree tree;

        // the shared counter the published button's action moves, which the copy in the tree can still reach (§10.1)
        PressCount presses = std::make_shared<std::size_t>(0);

        // the registry under test, which is permitted wholesale because these tests are about the commands (§10.3, AD-10)
        AutomationRegistry registry;

        // the session, which authenticates the way a real client does (§10.3, AD-10)
        std::unique_ptr<AutomationSession> session;

        Fixture() {
            // the tree is built once, because a command reads a snapshot (§10.3)
            tree.build_from(SceneProvider(presses));
            // the commands are registered over the snapshot, which is what a host wires (§10.3, AD-20)
            register_semantic_commands(registry, [this] { return &tree; });
            // every command is permitted, because the allow list is tested in the automation suite (§10.3, AD-10)
            for (const std::string& name : semantic_command_names())
                registry.allow(name);
            // the session is built, which mints the token this test presents (§10.3, AD-10)
            session = std::make_unique<AutomationSession>(registry);
        }

        // run one line as an authenticated client, which is how every assertion below reaches a command (§10.3)
        AutomationResult run(const std::string& line) {
            // the handshake happens once, because a command before it would be refused (§10.3, AD-10)
            (void)session->handle(encode_handshake(session->token()));
            // the line is sent, which is the whole of the client's part (§10.3)
            return session->handle(line);
        }
    };

    // the fixture that publishes one node of each scalar shape, which the typed reads assert against (§10.1)
    struct ScalarFixture
    {
        // the tree the commands read, which the fixture fills before the session exists (§10.3)
        SemanticTree tree;

        // the registry under test, which permits every semantic command (§10.3, AD-10)
        AutomationRegistry registry;

        // the session, which authenticates the way a real client does (§10.3)
        std::unique_ptr<AutomationSession> session;

        ScalarFixture() {
            // the slider publishes a bounded number, which the value command reads as a number (§10.1)
            SemanticNode slider{SemanticRole::Slider};
            // the id is the only selector automation offers (§18.1, AD-11)
            slider.set_explicit_id("level");
            // the name is what a reader announces for the control (§10.1)
            slider.set_name("Level");
            // the range is the numeric value and the bounds a client reads, with a write that carries it (§10.1)
            slider.set_range(SemanticRange{.value = 0.5, .minimum = 0.0, .maximum = 1.0, .step = 0.1}, [](double) {});
            // the slider joins the tree under its own index (§10.1)
            tree.add(std::move(slider));
            // the unchecked box publishes the false half of a boolean (§10.1)
            SemanticNode check{SemanticRole::Checkbox};
            // the id is what the value query selects (§18.1, AD-11)
            check.set_explicit_id("armed");
            // the name is the accessible label a reader speaks (§10.1)
            check.set_name("Armed");
            // the unchecked state is the boolean false the query reports (§10.1)
            check.set_check(CheckState::Unchecked);
            // the box joins the tree beside the slider (§10.1)
            tree.add(std::move(check));
            // the mixed box publishes the third state, which has no boolean answer (§10.1)
            SemanticNode mixed{SemanticRole::Checkbox};
            // the id is what the value query selects (§18.1, AD-11)
            mixed.set_explicit_id("mixed");
            // the name is the accessible label a reader speaks (§10.1)
            mixed.set_name("Mixed");
            // the indeterminate state is the third answer the value command names (§10.1)
            mixed.set_check(CheckState::Indeterminate);
            // the box joins the tree beside the other two (§10.1)
            tree.add(std::move(mixed));
            // the field publishes text, which a form test reads back (§10.1)
            SemanticNode field{SemanticRole::TextField};
            // the id is what the value query selects (§18.1, AD-11)
            field.set_explicit_id("name");
            // the name is the accessible label a reader speaks (§10.1)
            field.set_name("Name");
            // the value is the text the field edits (§10.1)
            field.set_value("alpha");
            // the selection is the half open range a client reads beside the value (§10.1)
            field.set_selection(1, 4);
            // the field joins the tree with the other scalar nodes (§10.1)
            tree.add(std::move(field));
            // the button publishes no value at all, which the query refuses (§10.1)
            SemanticNode button{SemanticRole::Button};
            // the id is what the refusal names (§18.1, AD-11)
            button.set_explicit_id("press");
            // the name is the accessible label a reader speaks (§10.1)
            button.set_name("Press");
            // the button joins the tree with the other scalar nodes (§10.1)
            tree.add(std::move(button));
            // the rect node publishes the arranged area, which the bounds query answers (§10.1)
            SemanticNode panel{SemanticRole::Group};
            // the id is what the bounds query selects (§18.1, AD-11)
            panel.set_explicit_id("panel");
            // the name is the accessible label a reader speaks (§10.1)
            panel.set_name("Panel");
            // the rect is the logical window area the layout assigned (§8.2)
            panel.set_bounds(Rect::from_origin_size(Point{16.0f, 24.0f}, Size{120.0f, 40.0f}));
            // the panel joins the tree with the other scalar nodes (§10.1)
            tree.add(std::move(panel));
            // the box publishes the settled true half, which the check read answers as a boolean (§10.1)
            SemanticNode on{SemanticRole::Checkbox};
            // the id is what the read query selects (§18.1, AD-11)
            on.set_explicit_id("on");
            // the name is the accessible label a reader speaks (§10.1)
            on.set_name("On");
            // the checked state is the boolean true the read reports (§10.1)
            on.set_check(CheckState::Checked);
            // the box joins the tree after the nodes the older assertions index (§10.1)
            tree.add(std::move(on));
            // the group publishes every state flag at once, which one read answers property by property (§10.1)
            SemanticNode busy{SemanticRole::Group};
            // the id is what the read query selects (§18.1, AD-11)
            busy.set_explicit_id("busy");
            // the name is the accessible label a reader speaks (§10.1)
            busy.set_name("Busy");
            // the keyboard focus is one of the flags the read answers (§10.1)
            busy.set_focused(true);
            // the selection is another flag, which a list client reads (§10.1)
            busy.set_selected(true);
            // the disabled state is what keeps a client from driving the node (§10.1)
            busy.set_disabled(true);
            // the read only state still takes focus and still permits a copy (§10.1)
            busy.set_read_only(true);
            // the multi line state is what a reader announces for a field (§10.1)
            busy.set_multiline(true);
            // the expanded state is what a popup control reports while it is open (§10.1)
            busy.set_expanded(true);
            // the indeterminate state is what a bar with unknown remaining work reports (§10.1)
            busy.set_indeterminate(true);
            // the group joins the tree after the nodes the older assertions index (§10.1)
            tree.add(std::move(busy));
            // the slider publishes a value with no decimal spelling, which the range read must refuse (§10.3)
            SemanticNode broken{SemanticRole::Slider};
            // the id is what the refusal names (§18.1, AD-11)
            broken.set_explicit_id("broken");
            // the name is the accessible label a reader speaks (§10.1)
            broken.set_name("Broken");
            // the value is not finite, so the object cannot carry it (§10.3)
            broken.set_range(SemanticRange{.value = std::numeric_limits<double>::quiet_NaN(), .minimum = 0.0, .maximum = 1.0, .step = 0.1}, [](double) {});
            // the slider joins the tree after the nodes the older assertions index (§10.1)
            tree.add(std::move(broken));
            // the slider publishes a step with no decimal spelling, which the range read must refuse (§10.3)
            SemanticNode broken_step{SemanticRole::Slider};
            // the id is what the refusal names (§18.1, AD-11)
            broken_step.set_explicit_id("broken_step");
            // the name is the accessible label a reader speaks (§10.1)
            broken_step.set_name("BrokenStep");
            // the step is not finite, so the object cannot carry it either (§10.3)
            broken_step.set_range(SemanticRange{.value = 0.5, .minimum = 0.0, .maximum = 1.0, .step = std::numeric_limits<double>::quiet_NaN()}, [](double) {});
            // the slider joins the tree after the nodes the older assertions index (§10.1)
            tree.add(std::move(broken_step));
            // the commands are registered over the snapshot, which is what a host wires (§10.3, AD-20)
            register_semantic_commands(registry, [this] { return &tree; });
            // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
            for (const std::string& name : semantic_command_names())
                registry.allow(name);
            // the session is built, which mints the token this test presents (§10.3, AD-10)
            session = std::make_unique<AutomationSession>(registry);
        }

        // run one line as an authenticated client, which is how every assertion below reaches a command (§10.3)
        AutomationResult run(const std::string& line) {
            // the handshake happens once, because a command before it would be refused (§10.3, AD-10)
            (void)session->handle(encode_handshake(session->token()));
            // the line is sent, which is the whole of the client's part (§10.3)
            return session->handle(line);
        }
    };
} // namespace

TEST(SemanticCommands, ATreeDumpNamesEveryNodeWithItsRoleAndId) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert the dump carries the root and its children, in depth first order (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("group root window"), std::string::npos);
    EXPECT_NE(result.payload.find("button save_button Save"), std::string::npos);
}

TEST(SemanticCommands, ATextFieldDumpsItsSelectionBesideItsValue) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert a client reads the edited range the same way it reads the value (§8.3, §10.1)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("textfield netlist Netlist value=alpha beta selection=0:5 multiline"), std::string::npos);
}

TEST(SemanticCommands, AnIndeterminateBarDumpsTheState) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert the dump marks the bar's unknown-length state (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("progress_bar download download indeterminate"), std::string::npos);
}

TEST(SemanticCommands, ANodeWithNoAuthorIdIsDumpedButNotAddressable) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert an unidentified node still reaches a screen reader, reported with a dash (§18.1, AD-11)
    EXPECT_NE(result.payload.find("label - anonymous"), std::string::npos);
}

TEST(SemanticCommands, ADescriptionIsDumpedBesideTheName) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert the hover text a tooltip supplies reaches the client as the description (§8.3, §10.1)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("label - anonymous description=has no author id"), std::string::npos);
}

TEST(SemanticCommands, FindingByAnAuthorIdAnswersTheRoleAndName) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.find save_button");
    // assert
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload, "button Save");
}

TEST(SemanticCommands, FindingAnAbsentIdIsRefusedWithTheSelector) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.find nothing_here");
    // assert the refusal names what failed, so a client can correct itself (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("nothing_here"), std::string::npos);
}

TEST(SemanticCommands, ANameIsNotASelector) {
    // arrange
    Fixture fixture;
    // act the accessible name is passed where an id belongs (§18.1, AD-11)
    const AutomationResult result = fixture.run("semantic.find Save");
    // assert the name does not resolve, because identity is the id and the name is presentation (§18.1, AD-11)
    EXPECT_FALSE(result.ok);
}

TEST(SemanticCommands, FindWithNoIdIsRefusedRatherThanScanning) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.find");
    // assert a lookup with no key would be a scan, which automation does not offer (§10.3, AD-11)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("needs an id"), std::string::npos);
}

TEST(SemanticCommands, ActionsAreListedByName) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.actions save_button");
    // assert a client reads the listing before it acts (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload, "activate");
}

TEST(SemanticCommands, InvokingAnActionRunsIt) {
    // arrange
    Fixture fixture;
    // act the command names the node and the action, which is the whole call (§10.3)
    const AutomationResult result = fixture.run("semantic.invoke save_button activate");
    // assert the command itself succeeded, which is what the client reads (§10.3)
    EXPECT_TRUE(result.ok);
    // assert the action actually ran, which is the only thing that makes an invocation mean anything (§10.3)
    EXPECT_EQ(*fixture.presses, 1U);
}

TEST(SemanticCommands, InvokingAnAbsentActionIsRefused) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.invoke save_button explode");
    // assert the refusal names the action, so a client knows which selector failed (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("explode"), std::string::npos);
}

TEST(SemanticCommands, InvokingWithNoActionIsRefusedRatherThanGuessed) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.invoke save_button");
    // assert a guess would press the wrong control (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("needs an action name"), std::string::npos);
}

TEST(SemanticCommands, FocusIsRecordedAndReadBack) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.set_focused save_button 1");
    // assert the change is answered, so a client knows it landed (§10.3)
    ASSERT_TRUE(result.ok);
    // assert the tree now reports the state, which is what assistive technology reads (§10.1)
    const SemanticNode* node = fixture.tree.at(1);
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->focused());
}

TEST(SemanticCommands, FocusTakesOnlyZeroOrOne) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.set_focused save_button maybe");
    // assert anything else is a client mistake (§10.3)
    EXPECT_FALSE(result.ok);
}

TEST(SemanticCommands, ACommandIsRefusedWhenTheHostSuppliedNoSnapshot) {
    // arrange a registry whose host wired no snapshot at all (§10.3, AD-20)
    AutomationRegistry registry;
    register_semantic_commands(registry, nullptr);
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the command refuses rather than answering empty, which a client would read as an empty tree (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no semantic snapshot"), std::string::npos);
}

TEST(SemanticCommands, EverySemanticCommandIsRefusedUntilItIsPermitted) {
    // arrange a registry that registered the commands but permitted none of them (§10.3, AD-10)
    AutomationRegistry registry;
    SemanticTree scratch;
    register_semantic_commands(registry, [&scratch] { return &scratch; });
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act and assert each command is refused, because registration is not consent (§10.3, AD-10)
    for (const std::string& name : semantic_command_names()) {
        // act
        const AutomationResult result = session.handle(name);
        // assert
        EXPECT_FALSE(result.ok) << name;
        EXPECT_NE(result.error.find("not allowed"), std::string::npos) << name;
    }
}

TEST(SemanticCommands, AViewportIsNamedByItsOwnRole) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.find log_view");
    // assert the answer names the viewport with the role a screen reader expects, not a generic group (§10.1, AD-08)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload, "scroll_view Log");
}

TEST(SemanticCommands, AViewportAppearsInTheTreeDumpWithItsRole) {
    // arrange
    Fixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert the dump reaches the viewport, because a reader walks the same tree (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("scroll_view log_view Log"), std::string::npos);
}

TEST(SemanticCommands, AMenuItemAppearsInTheTreeDumpWithItsRole) {
    // arrange a tree whose root is a menu row, which is what a reader reaches through the strip (§10.1, §18.2)
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(0)->set_explicit_id("menu_save");
    tree.mutable_at(0)->set_name("Save");
    tree.mutable_at(0)->set_value("Cmd+S");
    AutomationRegistry registry;
    register_semantic_commands(registry, [&tree] { return &tree; });
    registry.allow("semantic.tree");
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the row is named as a menu item and keeps its accelerator beside it (§10.3, §18.5)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("menu_item menu_save Save value=Cmd+S"), std::string::npos);
}

TEST(SemanticCommands, AMenuAndMenuBarAppearInTheTreeDumpWithTheirRoles) {
    // arrange a menu bar holding a menu and one row, which is the hierarchy a reader walks (§10.1, §18.2)
    SemanticTree tree;
    const std::size_t bar = tree.add(SemanticNode{SemanticRole::MenuBar});
    tree.mutable_at(bar)->set_explicit_id("main_bar");
    tree.mutable_at(bar)->set_name("Main bar");
    const std::size_t menu = tree.add(SemanticNode{SemanticRole::Menu}, bar);
    tree.mutable_at(menu)->set_explicit_id("file_menu");
    tree.mutable_at(menu)->set_name("File");
    const std::size_t row = tree.add(SemanticNode{SemanticRole::MenuItem}, menu);
    tree.mutable_at(row)->set_explicit_id("menu_save");
    tree.mutable_at(row)->set_name("Save");
    AutomationRegistry registry;
    register_semantic_commands(registry, [&tree] { return &tree; });
    registry.allow("semantic.tree");
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert both container roles keep their own spelling and the row remains under the menu (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("menu_bar main_bar Main bar"), std::string::npos);
    EXPECT_NE(result.payload.find("menu file_menu File"), std::string::npos);
    EXPECT_NE(result.payload.find("menu_item menu_save Save"), std::string::npos);
}

TEST(SemanticCommands, AnEditableNodeAppearsInTheDumpWithTheValueItPublishes) {
    // arrange a tree whose root is an editable field carrying text (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_name("Notes");
    tree.mutable_at(0)->set_value("Albor");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the value reaches the client, because a text assertion must be possible without a tree walk (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("textfield field Notes value=Albor"), std::string::npos);
}

TEST(SemanticCommands, AnEditableNodeWithNoValueCarriesNoValueToken) {
    // arrange a tree whose root is an editable field that published nothing (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_name("Notes");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert an emptied field announces no value rather than an empty one, because the token is the value (§10.1)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload.find("value="), std::string::npos);
    EXPECT_NE(result.payload.find("textfield field Notes"), std::string::npos);
}

TEST(SemanticCommands, SettingAValueWritesThroughTheControl) {
    // arrange a field whose write records the text a client sets (§10.1, §10.3)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_name("Notes");
    tree.mutable_at(0)->set_value("before");
    std::string written;
    tree.mutable_at(0)->set_value_action([&written](std::string_view text, SemanticValueState& state) {
        written = std::string(text);
        state.value = written;
        return true;
    });
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.set_value field after");
    // assert the command reached the control, which is the real edit path (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(written, "after");
    // assert the next dump reads the text a client just wrote and marks the node writable (§10.2, §10.3)
    const AutomationResult dump = session.handle("semantic.tree");
    ASSERT_TRUE(dump.ok);
    EXPECT_NE(dump.payload.find("textfield field Notes value=after writable"), std::string::npos);
}

TEST(SemanticCommands, SettingAValueCarriesASpaceThroughTheWire) {
    // arrange a field whose write records the text, which a path makes long enough to hold spaces (§10.3)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("path");
    std::string written;
    tree.mutable_at(0)->set_value_action([&written](std::string_view text, SemanticValueState& state) {
        written = std::string(text);
        state.value = written;
        return true;
    });
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act a value the positional wire can only carry escaped (§10.3)
    const AutomationResult result = session.handle("semantic.set_value path C:%5CProgram%20Files%5Cxyce.exe");
    // assert the space survived the transport and reached the control (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(written, "C:\\Program Files\\xyce.exe");
}

TEST(SemanticCommands, SettingAValueWithoutAWriteIsRefused) {
    // arrange a label that carries text but accepts no write (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Label});
    tree.mutable_at(0)->set_explicit_id("caption");
    tree.mutable_at(0)->set_value("fixed");
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.set_value caption changed");
    // assert the refusal names the selector, because a client must know which node it could not write (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no writable value on node: caption"), std::string::npos);
}

TEST(SemanticCommands, SettingAValueOnAReadOnlyFieldIsRefused) {
    // arrange a read only field whose write would run if the state allowed it (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_read_only(true);
    bool ran = false;
    tree.mutable_at(0)->set_value_action([&ran](std::string_view, SemanticValueState&) {
        ran = true;
        return true;
    });
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.set_value field changed");
    // assert a read only control refuses the edit, which the command reports rather than ignores (§10.1, §10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(ran);
}

TEST(SemanticCommands, SettingAnEmptyValueClearsTheField) {
    // arrange a field whose write records the text and reports what it now holds (§10.2)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_value("before");
    std::string written;
    tree.mutable_at(0)->set_value_action([&written](std::string_view text, SemanticValueState& state) {
        written = std::string(text);
        state.value = written;
        return true;
    });
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act the trailing empty argument, which the wire now carries (§10.3)
    const AutomationResult result = session.handle("semantic.set_value field ");
    // assert the empty text reached the control and cleared the published value (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(written, "");
    const AutomationResult dump = session.handle("semantic.tree");
    ASSERT_TRUE(dump.ok);
    EXPECT_EQ(dump.payload.find("value="), std::string::npos);
}

TEST(SemanticCommands, SettingAValueOnADisabledFieldIsRefused) {
    // arrange a disabled field whose write would run if the state allowed it (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_disabled(true);
    bool ran = false;
    tree.mutable_at(0)->set_value_action([&ran](std::string_view, SemanticValueState&) {
        ran = true;
        return true;
    });
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.set_value field changed");
    // assert a disabled control refuses the edit, which the command reports rather than ignores (§10.1, §10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(ran);
}

TEST(SemanticCommands, SettingAValueNeedsAnIdAndAValue) {
    // arrange a permitted tree with one field (§10.3)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    register_semantic_commands(registry, [&tree] { return &tree; });
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult no_id = session.handle("semantic.set_value");
    const AutomationResult no_value = session.handle("semantic.set_value field");
    // assert each refusal names the argument it was missing, because guessing one selects the wrong node (§10.3)
    EXPECT_FALSE(no_id.ok);
    EXPECT_FALSE(no_value.ok);
    EXPECT_NE(no_id.error.find("needs an id"), std::string::npos);
    EXPECT_NE(no_value.error.find("needs a value"), std::string::npos);
}

TEST(SemanticCommands, TheEditableStatesAppearInTheDumpWhenTheyHold) {
    // arrange a tree whose field is read only and spans lines (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_name("Notes");
    tree.mutable_at(0)->set_read_only(true);
    tree.mutable_at(0)->set_multiline(true);
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert both states reach the client, because the states are what a client must respect (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find(" read_only"), std::string::npos);
    EXPECT_NE(result.payload.find(" multiline"), std::string::npos);
}

TEST(SemanticCommands, TheEditableStatesCarryNoTokenWhenTheyDoNotHold) {
    // arrange a tree whose field is a plain editable single line one (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("field");
    tree.mutable_at(0)->set_name("Notes");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the default states are silent, because a dump without them stays parseable as before (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload.find(" read_only"), std::string::npos);
    EXPECT_EQ(result.payload.find(" multiline"), std::string::npos);
}

TEST(SemanticCommands, AMultiLineValueDoesNotSplitTheDumpIntoMoreLines) {
    // arrange a multi line field whose value carries the breaks that make the tree multi line (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("notes");
    tree.mutable_at(0)->set_name("Notes");
    tree.mutable_at(0)->set_value("first\nsecond");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the payload holds one line per node, which is what a client splits on (§10.3)
    ASSERT_TRUE(result.ok);
    const std::size_t lines = static_cast<std::size_t>(std::count(result.payload.begin(), result.payload.end(), '\n'));
    EXPECT_EQ(lines, 1u);
    // assert the break is spelled as an escape, so a client reads the value back whole (§10.3)
    EXPECT_NE(result.payload.find("value=first\\nsecond"), std::string::npos);
}

TEST(SemanticCommands, AMultiByteValueSurvivesTheDumpUnchanged) {
    // arrange a field whose value is not ascii, which an escape must leave byte identical (§10.3)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_explicit_id("notes");
    tree.mutable_at(0)->set_name("Notes");
    tree.mutable_at(0)->set_value("été");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the two byte characters passed through, because an escape is about control characters only (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("value=été"), std::string::npos);
}

TEST(SemanticCommands, ANameCarryingALineBreakDoesNotSplitTheDumpIntoMoreLines) {
    // arrange a node whose accessible name carries a break, which the dump must escape as well (§10.1, §10.3)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Label});
    tree.mutable_at(0)->set_explicit_id("caption");
    tree.mutable_at(0)->set_name("two\nlines");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the payload is still one line, because a name is text rather than a protocol delimiter (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(std::count(result.payload.begin(), result.payload.end(), '\n'), 1u);
    EXPECT_NE(result.payload.find("two\\nlines"), std::string::npos);
}

TEST(SemanticCommands, AListAppearsInTheDumpWithItsOwnRole) {
    // arrange a tree whose root is a list, which is not a generic group (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::List});
    tree.mutable_at(0)->set_explicit_id("inbox");
    tree.mutable_at(0)->set_name("Inbox");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the dump names the list with the role a reader navigates rows in, not a generic group (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find("list inbox Inbox"), std::string::npos);
}

TEST(SemanticCommands, FindingAListAnswersTheListRole) {
    // arrange a tree whose root is an addressed list (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::List});
    tree.mutable_at(0)->set_explicit_id("inbox");
    tree.mutable_at(0)->set_name("Inbox");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.find inbox");
    // assert the answer names the list role, so a client targets the container it expects (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload, "list Inbox");
}

TEST(SemanticCommands, AFocusedNodeSaysSoInTheDump) {
    // arrange a tree whose list node holds the focus (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::List});
    tree.mutable_at(0)->set_explicit_id("inbox");
    tree.mutable_at(0)->set_name("Inbox");
    tree.mutable_at(0)->set_focused(true);
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the focused state reaches the client, because a client reads the focus back (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find(" focused"), std::string::npos);
}

TEST(SemanticCommands, ADisabledSelectedNodeSaysSoInTheDump) {
    // arrange a tree whose row is disabled and selected, which is what a list client reads back (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::ListItem});
    tree.mutable_at(0)->set_explicit_id("row");
    tree.mutable_at(0)->set_name("Row");
    tree.mutable_at(0)->set_disabled(true);
    tree.mutable_at(0)->set_selected(true);
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert both states reach the client, because a client must read what it may drive (§10.1)
    ASSERT_TRUE(result.ok);
    EXPECT_NE(result.payload.find(" disabled"), std::string::npos);
    EXPECT_NE(result.payload.find(" selected"), std::string::npos);
}

TEST(SemanticCommands, TheSelectionStatesCarryNoTokenWhenTheyDoNotHold) {
    // arrange a tree whose node is neither disabled, selected nor focused (§10.1)
    AutomationRegistry registry;
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::ListItem});
    tree.mutable_at(0)->set_explicit_id("row");
    tree.mutable_at(0)->set_name("Row");
    register_semantic_commands(registry, [&tree] { return &tree; });
    // every command is permitted, because these tests are about the answering, not the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.tree");
    // assert the default states are silent, so a dump without them stays parseable as before (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload.find(" disabled"), std::string::npos);
    EXPECT_EQ(result.payload.find(" selected"), std::string::npos);
    EXPECT_EQ(result.payload.find(" focused"), std::string::npos);
}

TEST(SemanticCommands, AValueQueryAnswersANumber) {
    // arrange a tree whose slider publishes a bounded number (§10.1)
    ScalarFixture fixture;
    // act the value query names the node by identity (§10.3, AD-11)
    const AutomationResult result = fixture.run("semantic.value level");
    // assert the answer is a number rather than text, which is what removes the dump parsing (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Number);
    EXPECT_DOUBLE_EQ(std::stod(result.payload), 0.5);
}

TEST(SemanticCommands, AValueQueryAnswersABoolean) {
    // arrange a tree whose box publishes the false half of a boolean (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.value armed");
    // assert the answer is a boolean, which a form test reads without a parser (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Boolean);
    EXPECT_EQ(result.payload, "no");
}

TEST(SemanticCommands, AValueQueryNamesAnIndeterminateCheck) {
    // arrange a tree whose box publishes the third check state (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.value mixed");
    // assert the third state is named rather than forced into a boolean (§10.1, §10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Text);
    EXPECT_EQ(result.payload, "indeterminate");
}

TEST(SemanticCommands, AValueQueryAnswersText) {
    // arrange a tree whose field publishes a string (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.value name");
    // assert the field value is answered as text, which an edit test reads back (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Text);
    EXPECT_EQ(result.payload, "alpha");
}

TEST(SemanticCommands, AValueQueryRefusesANodeWithNoValue) {
    // arrange a tree whose button publishes no value (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.value press");
    // assert the refusal names the node, because an empty answer would read as an empty value (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no value on node: press"), std::string::npos);
}

TEST(SemanticCommands, AValueQueryNeedsAnId) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act the query names no node
    const AutomationResult result = fixture.run("semantic.value");
    // assert a query with no selector is refused rather than defaulted (§10.3, AD-11)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("needs an id"), std::string::npos);
}

TEST(SemanticCommands, ABoundsQueryAnswersTheLogicalRect) {
    // arrange a tree whose panel publishes the arranged area (§8.2, §10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.bounds panel");
    // assert the answer is json, because a client reads the four fields as one rect (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Json);
    // the payload is parsed, because a client reads it the same way (§10.3)
    const std::optional<core::Json> bounds = core::Json::parse(result.payload);
    ASSERT_TRUE(bounds.has_value());
    // each field is the logical coordinate the layout assigned (§8.2)
    ASSERT_NE(bounds->member("x"), nullptr);
    ASSERT_NE(bounds->member("y"), nullptr);
    ASSERT_NE(bounds->member("width"), nullptr);
    ASSERT_NE(bounds->member("height"), nullptr);
    EXPECT_DOUBLE_EQ(bounds->member("x")->as_number(), 16.0);
    EXPECT_DOUBLE_EQ(bounds->member("y")->as_number(), 24.0);
    EXPECT_DOUBLE_EQ(bounds->member("width")->as_number(), 120.0);
    EXPECT_DOUBLE_EQ(bounds->member("height")->as_number(), 40.0);
}

TEST(SemanticCommands, ABoundsQueryRefusesAnUnknownId) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act the query names no node
    const AutomationResult result = fixture.run("semantic.bounds absent");
    // assert the refusal names the selector, because a missing rect must not answer as zero (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no node with id: absent"), std::string::npos);
}

TEST(SemanticCommands, AValueQueryAnswersTheCheckedHalf) {
    // arrange a tree whose armed box is moved to the checked half (§10.1)
    ScalarFixture fixture;
    fixture.tree.mutable_at(1)->set_check(CheckState::Checked);
    // act
    const AutomationResult result = fixture.run("semantic.value armed");
    // assert the checked half is the boolean true, which the unchecked test does not cover (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Boolean);
    EXPECT_EQ(result.payload, "yes");
}

TEST(SemanticCommands, AValueQueryTakesOneId) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act the query names a second argument, which the command does not take
    const AutomationResult result = fixture.run("semantic.value level extra");
    // assert the excess argument is refused rather than ignored, because the wire is positional (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("takes an id"), std::string::npos);
}

TEST(SemanticCommands, ABoundsQueryTakesOneId) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act the query names a second argument, which the command does not take
    const AutomationResult result = fixture.run("semantic.bounds panel extra");
    // assert the excess argument is refused rather than ignored, because the wire is positional (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("takes an id"), std::string::npos);
}

TEST(SemanticCommands, AStateFlagIsReadAsABoolean) {
    // arrange a tree whose node carries every state flag at once (§10.1)
    ScalarFixture fixture;
    // act every boolean property names the state it reads (§10.3)
    for (const char* property : {"focused", "selected", "disabled", "read_only", "multiline", "expanded", "indeterminate"}) {
        // each read is one command line, which the session answers (§10.3)
        const AutomationResult result = fixture.run(std::string("semantic.read busy ") + property);
        // the answer is the boolean the state holds, which is what a typed test reads (§10.3)
        ASSERT_TRUE(result.ok) << property;
        EXPECT_EQ(result.kind, ValueKind::Boolean) << property;
        EXPECT_EQ(result.payload, "yes") << property;
    }
}

TEST(SemanticCommands, AnUnsetStateFlagAnswersNo) {
    // arrange a tree whose plain button carries no state flag (§10.1)
    ScalarFixture fixture;
    // act every boolean property names a state the button does not hold (§10.3)
    for (const char* property : {"focused", "selected", "disabled", "read_only", "multiline", "expanded", "indeterminate"}) {
        // each read is one command line, which the session answers (§10.3)
        const AutomationResult result = fixture.run(std::string("semantic.read press ") + property);
        // assert an unset flag is the boolean false rather than a refusal, because the state exists (§10.1, §10.3)
        ASSERT_TRUE(result.ok) << property;
        EXPECT_EQ(result.kind, ValueKind::Boolean) << property;
        EXPECT_EQ(result.payload, "no") << property;
    }
}

TEST(SemanticCommands, ACheckOnANonCheckableNodeIsRefused) {
    // arrange a tree whose button is not checkable at all (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read press check");
    // assert the absence of a check is refused, which must not read as the indeterminate state (§10.1, §10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no check on node: press"), std::string::npos);
}

TEST(SemanticCommands, ACheckAnswersItsThreeStates) {
    // arrange a tree with one box in each check state (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult unchecked = fixture.run("semantic.read armed check");
    const AutomationResult checked = fixture.run("semantic.read on check");
    const AutomationResult indeterminate = fixture.run("semantic.read mixed check");
    // assert the settled halves are booleans, which is the pair the value query also reports (§10.1, §10.3)
    ASSERT_TRUE(unchecked.ok);
    EXPECT_EQ(unchecked.kind, ValueKind::Boolean);
    EXPECT_EQ(unchecked.payload, "no");
    ASSERT_TRUE(checked.ok);
    EXPECT_EQ(checked.kind, ValueKind::Boolean);
    EXPECT_EQ(checked.payload, "yes");
    // assert the third state is named as text, because it has no boolean answer (§10.1)
    ASSERT_TRUE(indeterminate.ok);
    EXPECT_EQ(indeterminate.kind, ValueKind::Text);
    EXPECT_EQ(indeterminate.payload, "indeterminate");
}

TEST(SemanticCommands, TheSelectionAnswersItsHalfOpenRange) {
    // arrange a tree whose field publishes a selection beside its value (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read name selection");
    // assert the range is one text payload, which a client parses as start:end (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Text);
    EXPECT_EQ(result.payload, "1:4");
}

TEST(SemanticCommands, TheRoleAndNameAreReadAsText) {
    // arrange a tree whose slider and button carry a role and a name (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult role = fixture.run("semantic.read level role");
    const AutomationResult name = fixture.run("semantic.read press name");
    // assert the role is the word the dump uses, so the two surfaces cannot drift (§10.1, §10.3)
    ASSERT_TRUE(role.ok);
    EXPECT_EQ(role.kind, ValueKind::Text);
    EXPECT_EQ(role.payload, "slider");
    // assert the name is the accessible label the node publishes (§10.1)
    ASSERT_TRUE(name.ok);
    EXPECT_EQ(name.kind, ValueKind::Text);
    EXPECT_EQ(name.payload, "Press");
}

TEST(SemanticCommands, TheRangeAnswersItsFourFields) {
    // arrange a tree whose slider publishes a bounded number (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read level range");
    // assert the answer is one json object, because a client reads a range as a whole (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Json);
    // the payload is parsed, because a client reads it the same way (§10.3)
    const std::optional<core::Json> range = core::Json::parse(result.payload);
    ASSERT_TRUE(range.has_value());
    // each field is the number the control published (§10.1)
    ASSERT_NE(range->member("value"), nullptr);
    ASSERT_NE(range->member("minimum"), nullptr);
    ASSERT_NE(range->member("maximum"), nullptr);
    ASSERT_NE(range->member("step"), nullptr);
    EXPECT_DOUBLE_EQ(range->member("value")->as_number(), 0.5);
    EXPECT_DOUBLE_EQ(range->member("minimum")->as_number(), 0.0);
    EXPECT_DOUBLE_EQ(range->member("maximum")->as_number(), 1.0);
    EXPECT_DOUBLE_EQ(range->member("step")->as_number(), 0.1);
}

TEST(SemanticCommands, ARangeOnANodeThatCarriesNoneIsRefused) {
    // arrange a tree whose button publishes no range (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read press range");
    // assert a range read without a range is refused, because zeros would claim a bounded control (§10.1, §10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no range on node: press"), std::string::npos);
}

TEST(SemanticCommands, ANonFiniteRangeIsRefused) {
    // arrange a tree whose slider publishes a value with no decimal spelling (§10.3)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read broken range");
    // assert the refusal names the node, because a json object cannot carry the number (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("the range is not finite: broken"), std::string::npos);
}

TEST(SemanticCommands, ReadingAnUnknownPropertyIsRefused) {
    // arrange a tree whose slider carries the known properties (§10.1)
    ScalarFixture fixture;
    // act the command names a state no property carries
    const AutomationResult result = fixture.run("semantic.read level nope");
    // assert the refusal repeats the name, because a typo must not read as a state (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no such property: nope"), std::string::npos);
}

TEST(SemanticCommands, ReadingAnAbsentIdIsRefusedWithTheSelector) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act the command names no node
    const AutomationResult result = fixture.run("semantic.read absent role");
    // assert the refusal names the selector, because a missing node must not answer as none (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no node with id: absent"), std::string::npos);
}

TEST(SemanticCommands, ReadingNeedsAnIdAndAProperty) {
    // arrange a tree of scalar nodes (§10.1)
    ScalarFixture fixture;
    // act three client mistakes, each of which names too little or too much (§10.3)
    const AutomationResult no_id = fixture.run("semantic.read");
    const AutomationResult no_property = fixture.run("semantic.read level");
    const AutomationResult extra = fixture.run("semantic.read level role extra");
    // assert each is refused with the argument it wanted, because the wire is positional (§10.3)
    EXPECT_FALSE(no_id.ok);
    EXPECT_NE(no_id.error.find("read needs an id"), std::string::npos);
    EXPECT_FALSE(no_property.ok);
    EXPECT_NE(no_property.error.find("read needs a property"), std::string::npos);
    EXPECT_FALSE(extra.ok);
    EXPECT_NE(extra.error.find("read takes an id and a property"), std::string::npos);
}

TEST(SemanticCommands, ACollapsedSelectionAnswersZero) {
    // arrange a tree whose button carries no selection, which the generic read reports as a collapsed caret (§10.1)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read press selection");
    // assert the empty range is the text zero to zero, which a client parses like any other range (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Text);
    EXPECT_EQ(result.payload, "0:0");
}

TEST(SemanticCommands, APropertyNameIsNotCaseFolded) {
    // arrange a tree whose slider carries the lower case property names (§10.3)
    ScalarFixture fixture;
    // act the client capitalizes the property, which no alias accepts
    const AutomationResult result = fixture.run("semantic.read level Role");
    // assert the name is refused as written, because a case fold would hide a client's mistake (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no such property: Role"), std::string::npos);
}

TEST(SemanticCommands, ANonFiniteStepIsRefused) {
    // arrange a tree whose slider publishes a step with no decimal spelling (§10.3)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.read broken_step range");
    // assert every one of the four numbers is checked, not only the value (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("the range is not finite: broken_step"), std::string::npos);
}

TEST(SemanticCommands, AReadIsRefusedWhenTheHostSuppliedNoSnapshot) {
    // arrange a registry whose snapshot answers nothing, which is a host without an active window (§10.3)
    AutomationRegistry registry;
    register_semantic_commands(registry, nullptr);
    // every command is permitted, so the refusal is the snapshot rather than the allow list (§10.3, AD-10)
    for (const std::string& name : semantic_command_names())
        registry.allow(name);
    AutomationSession session(registry);
    (void)session.handle(encode_handshake(session.token()));
    // act
    const AutomationResult result = session.handle("semantic.read level role");
    // assert the missing snapshot is refused, because an empty answer would read as a missing node (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("no semantic snapshot"), std::string::npos);
}

TEST(SemanticCommands, TheTreeDumpCarriesNoRectToken) {
    // arrange a tree whose panel has a rect, which the dump must still not carry (§10.1, §10.3)
    ScalarFixture fixture;
    // act
    const AutomationResult result = fixture.run("semantic.tree");
    // assert the dump stays the state surface, because a rect token would duplicate the bounds query (§10.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload.find("bounds="), std::string::npos);
    EXPECT_EQ(result.payload.find(" x="), std::string::npos);
    EXPECT_EQ(result.payload.find(" width="), std::string::npos);
}
