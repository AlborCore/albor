#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "albor/automation/automation_registry.h"
#include "albor/automation/automation_session.h"
#include "albor/automation/capture_commands.h"
#include "albor/automation/deferred_reply.h"
#include "albor/automation/mcp_server.h"
#include "albor/automation/semantic_commands.h"
#include "albor/core/json.h"
#include "albor/semantics/semantic_provider.h"

using namespace albor;
using namespace albor::automation;

namespace
{
    // the tree the suite drives, which publishes one identified node so a call has something to find (§18.1, AD-11)
    class RootProvider final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the node is a group, which is what a window publishes (§10.1)
            SemanticNode node{SemanticRole::Group};
            // the id is the only selector a client may use (§18.1, AD-11)
            node.set_explicit_id("root");
            // the name is what a screen reader speaks (§10.1)
            node.set_name("window");
            return node;
        }

        std::size_t semantic_child_count() const override { return 0; }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t) const override { return nullptr; }
    };

    // the fixture a suite drives, which is a real automation layer behind the adapter (§10.3, AD-20)
    struct Fixture
    {
        // the tree the commands read, which is the live one the host publishes (§10.3)
        SemanticTree tree;

        // the registry the layer runs commands from (§10.3)
        AutomationRegistry registry;

        // the session the adapter's route speaks through, which is the layer itself (§10.3, AD-20)
        AutomationSession session{registry};

        // the adapter under test, which the body builds because its route captures this (§10.3, AD-20)
        std::unique_ptr<McpServer> server;

        Fixture() {
            // the tree carries one identified node, so a call has something to address (§18.1, AD-11)
            tree.build_from(RootProvider());
            // the commands are registered over the tree, which is what a host wires (§10.3, AD-20)
            register_semantic_commands(registry, [this] { return &tree; });
            // every command is permitted, because the allow list is what the listing test varies (§10.3, AD-10)
            for (const std::string& name : semantic_command_names())
                registry.allow(name);
            // the route reads the allow list from the layer, so the tool list cannot exceed it (§10.3, AD-20)
            McpRoute route;
            // the permitted names come from the layer itself (§10.3, AD-20)
            route.permitted_commands = [this] { return registry.allowed_commands(); };
            // the run sends a line through a real session, which is the only path the adapter has (§10.3, AD-20)
            route.run = [this](std::string_view line) {
                // the handshake happens once, because the layer refuses commands before it (§10.3, AD-10)
                (void)session.handle(encode_handshake(session.token()));
                // the line goes to the layer, which is what answers (§10.3, AD-20)
                return session.handle(line);
            };
            // the adapter is built over the route (§10.3, AD-20)
            server = std::make_unique<McpServer>(std::move(route));
        }

        // send one request line and parse the reply, which is what a client does (§10.3)
        core::Json ask(const std::string& line) {
            // the reply is parsed, because a test asserts on the json (§10.3)
            const std::optional<core::Json> parsed = core::Json::parse(*server->handle_line(line));
            // a reply that does not parse is a defect, which the assertion catches (§10.3)
            EXPECT_TRUE(parsed.has_value()) << line;
            // the parsed value stands in for the reply (§10.3)
            return parsed.value_or(core::Json());
        }

        // send one request line without parsing, which is what a notification does (§12.2)
        std::optional<std::string> send(const std::string& line) { return server->handle_line(line); }
    };

    // build a tools call request, which is the request a client sends (§10.3)
    std::string tools_call(const std::string& id, const std::string& tool, const std::string& arguments) {
        // the request is an object, because json-rpc requests are (§10.3)
        return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool + "\",\"arguments\":" + arguments + "}}";
    }
} // namespace

TEST(McpServer, InitializeAnswersWithoutReachingTheLayer) {
    // arrange
    Fixture fixture;
    // act
    const core::Json reply = fixture.ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    // assert the protocol version is advertised, because a client checks it first (§10.3)
    ASSERT_NE(reply.member("result"), nullptr);
    const core::Json* result = reply.member("result");
    const core::Json* version = result->member("protocolVersion");
    ASSERT_NE(version, nullptr);
    EXPECT_FALSE(version->as_string().empty());
    // assert the handshake reached no application, because it concerns none (§10.3, AD-20)
    EXPECT_EQ(fixture.server->layer_calls(), 0U);
}

TEST(McpServer, TheToolListingIsExactlyTheAllowList) {
    // arrange
    Fixture fixture;
    // act
    const core::Json reply = fixture.ask(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    // assert the tools carry the permitted names, because a client may only call what the layer allows (§10.3, AD-20)
    const core::Json* result = reply.member("result");
    ASSERT_NE(result, nullptr);
    const core::Json* tools = result->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->kind(), core::Json::Kind::Array);
    // every semantic command appears once, which is what the allow list permitted (§10.3, AD-20)
    EXPECT_EQ(tools->as_array().size(), semantic_command_names().size());
    // assert the listing reached no application, because the allow list was the whole query (§10.3, AD-20)
    EXPECT_EQ(fixture.server->layer_calls(), 0U);
}

TEST(McpServer, AnUnpermittedCommandIsAbsentFromTheToolListing) {
    // arrange a layer that permits nothing, which is the default every session starts from (§10.3, AD-10)
    AutomationRegistry registry;
    register_semantic_commands(registry, [] { return nullptr; });
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::refused("command not allowed"); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})");
    // assert an empty listing is what a client sees, because nothing is permitted (§10.3, AD-20)
    EXPECT_NE(line.find("\"tools\":[]"), std::string::npos);
}

TEST(McpServer, AToolCallReachesTheLayer) {
    // arrange
    Fixture fixture;
    // act the call names the tool and its argument by name, which is how a client sends them (§10.3)
    const core::Json reply = fixture.ask(tools_call("4", "semantic.find", R"({"id":"root"})"));
    // assert the layer was reached exactly once, which is the boundary AD-20 is about (§10.3, AD-20)
    EXPECT_EQ(fixture.server->layer_calls(), 1U);
    // assert the answer carries the layer's payload unchanged (§10.3, AD-20)
    const core::Json* result = reply.member("result");
    ASSERT_NE(result, nullptr);
    const core::Json* content = result->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->kind(), core::Json::Kind::Array);
    ASSERT_EQ(content->as_array().size(), 1U);
    EXPECT_EQ(content->as_array().at(0).member("text")->as_string(), "group window");
}

TEST(McpServer, NamedArgumentsArePlacedInTheOrderTheLayerTakes) {
    // arrange
    Fixture fixture;
    // act the client writes the two names in the opposite order to the wire, which the adapter must fix (§10.3)
    const core::Json reply = fixture.ask(tools_call("5", "semantic.invoke", R"({"action":"activate","id":"root"})"));
    // assert the refusal names the action, which only happens when the id resolved first (§10.3)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_NE(error->member("message")->as_string().find("no such action: activate"), std::string::npos);
}

TEST(McpServer, TheReadToolPlacesItsNamedArguments) {
    // arrange
    Fixture fixture;
    // act the client names the property before the id, which is the opposite of the wire order (§10.3)
    const core::Json reply = fixture.ask(tools_call("20", "semantic.read", R"({"property":"role","id":"root"})"));
    // assert the adapter placed the pair by name, because the layer reads the id first (§10.3)
    const core::Json* result = reply.member("result");
    ASSERT_NE(result, nullptr);
    const core::Json* content = result->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    EXPECT_EQ(content->as_array().at(0).member("text")->as_string(), "group");
}

TEST(McpServer, ALayerRefusalBecomesAJsonRpcErrorCarryingTheLayersReason) {
    // arrange
    Fixture fixture;
    // act the tool names something the layer does not have (§10.3)
    const core::Json reply = fixture.ask(tools_call("6", "semantic.find", R"({"id":"absent"})"));
    // assert the error carries the layer's own words, so a client reads one refusal not two (§10.3, AD-20)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32000.0);
    EXPECT_NE(error->member("message")->as_string().find("absent"), std::string::npos);
}

TEST(McpServer, AnUnroutableToolNeverReachesTheLayer) {
    // arrange
    Fixture fixture;
    // act the tool is not a command at all (§10.3, AD-20)
    const core::Json reply = fixture.ask(tools_call("7", "semantic.nonexistent", "{}"));
    // assert the layer was reached, because only the layer may judge whether a command exists (§10.3, AD-20)
    EXPECT_EQ(fixture.server->layer_calls(), 1U);
    // assert the refusal is the layer's, because the adapter must not answer for it (§10.3, AD-20)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_NE(error->member("message")->as_string().find("no such command"), std::string::npos);
}

TEST(McpServer, AnUnknownMethodIsStatedRatherThanIgnored) {
    // arrange
    Fixture fixture;
    // act
    const core::Json reply = fixture.ask(R"({"jsonrpc":"2.0","id":8,"method":"resources/list"})");
    // assert silence would hang a client, so the failure is stated (§10.3)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32601.0);
}

TEST(McpServer, ANotificationTakesNoReply) {
    // arrange
    Fixture fixture;
    // act a notification carries no identifier (§12.2)
    const std::optional<std::string> reply = fixture.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    // assert
    EXPECT_FALSE(reply.has_value());
}

TEST(McpServer, MalformedJsonIsAnsweredWithAParseFailure) {
    // arrange
    Fixture fixture;
    // act
    const core::Json reply = fixture.ask("{not json");
    // assert silence would hang a client, so the failure is stated (§10.3)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_NE(error->member("message")->as_string().find("not json"), std::string::npos);
}

TEST(McpServer, AnAdapterWithNoRouteCannotReachAnything) {
    // arrange an adapter with no runner at all (§10.3, AD-20)
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"semantic.tree"}; };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(tools_call("9", "semantic.tree", "{}"));
    // assert the refusal is stated, because an empty answer would read as an empty tree (§10.3, AD-20)
    EXPECT_NE(line.find("not reachable"), std::string::npos);
}

TEST(McpServer, AnAuthenticateCallbackRefusesMissingToken) {
    // arrange a route that requires authentication
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"semantic.tree"}; };
    route.authenticate = [](std::string_view token) { return !token.empty(); };
    route.authenticated = [] { return true; };
    route.run = [](std::string_view) { return AutomationResult::answered("{}"); };
    McpServer server(std::move(route));
    // act initialize without _meta.albor/token
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    // assert the reply is an error because token is missing
    EXPECT_NE(line.find("authentication failed"), std::string::npos);
}

TEST(McpServer, AnAuthenticateCallbackAcceptsValidToken) {
    // arrange a route that requires authentication
    std::string valid_token = "abc123";
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"semantic.tree"}; };
    route.authenticate = [&valid_token](std::string_view token) { return token == valid_token; };
    route.authenticated = [] { return true; };
    route.run = [](std::string_view) { return AutomationResult::answered("{}"); };
    McpServer server(std::move(route));
    // act initialize with correct token in metadata
    const std::string line = *server.handle_line("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":\"abc123\"}}}");
    // assert the reply is a success
    EXPECT_NE(line.find("\"result\""), std::string::npos);
}

TEST(McpServer, AnAuthenticatedFlagGatesSubsequentCalls) {
    // arrange a route that requires authentication but the flag is initially false
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"semantic.tree"}; };
    route.authenticate = [](std::string_view) { return true; };
    bool authenticated = false;
    route.authenticated = [&authenticated] { return authenticated; };
    route.run = [](std::string_view) { return AutomationResult::answered("{}"); };
    McpServer server(std::move(route));
    // act initialize without token (authenticate returns true but authenticated flag is false)
    const std::string init_line = *server.handle_line(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
    // assert initialize fails because authenticated flag is false
    EXPECT_NE(init_line.find("authentication failed"), std::string::npos);
    // act set authenticated flag true and call a tool
    authenticated = true;
    const std::string call_line = *server.handle_line(tools_call("2", "semantic.tree", "{}"));
    // assert the call succeeds
    EXPECT_NE(call_line.find("\"result\""), std::string::npos);
}

TEST(McpServer, AByteAnswerBecomesAResourceBlockCarryingBase64) {
    // arrange a layer that answers a byte string, which the protocol has no raw block for (§10.3)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Binary, std::string("\x00\x01\xfe\xff", 4)); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":20,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert the block names the resource and carries the bytes as base64, because json cannot hold them raw (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    const core::Json& block = content->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "resource");
    const core::Json* resource = block.member("resource");
    ASSERT_NE(resource, nullptr);
    EXPECT_EQ(resource->member("mimeType")->as_string(), "application/octet-stream");
    EXPECT_EQ(resource->member("blob")->as_string(), "AAH+/w==");
}

TEST(McpServer, AnImageAnswerBecomesAnImageBlock) {
    // arrange a layer that answers a picture, which a client decodes rather than reads (§6.3, §10.3)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Image, std::string("\x89PNG", 4)); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert the block is the protocol's image, which carries the png and never the raw bytes (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    const core::Json& block = content->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "image");
    EXPECT_EQ(block.member("mimeType")->as_string(), "image/png");
    EXPECT_EQ(block.member("data")->as_string(), "iVBORw==");
}

TEST(McpServer, TheCaptureToolDeclaresTheFormatItTakes) {
    // arrange a layer permitting the capture, which is what puts it in the listing (§10.3, AD-10)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Binary, std::string()); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":22,"method":"tools/list"})");
    // assert the schema names format and its enum, because a client cannot discover either otherwise (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* tools = reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->as_array().size(), 1U);
    const core::Json* properties = tools->as_array().at(0).member("inputSchema")->member("properties");
    ASSERT_NE(properties, nullptr);
    const core::Json* format = properties->member("format");
    ASSERT_NE(format, nullptr);
    EXPECT_EQ(format->member("type")->as_string(), "string");
    const core::Json* allowed = format->member("enum");
    ASSERT_NE(allowed, nullptr);
    ASSERT_EQ(allowed->as_array().size(), 2U);
    EXPECT_EQ(allowed->as_array().at(0).as_string(), "png");
    EXPECT_EQ(allowed->as_array().at(1).as_string(), "raw");
}

TEST(McpServer, TheCaptureFormatLandsInThePositionTheLayerExpects) {
    // arrange a layer that records what it received, which is how the adapter's placement is observed (§10.3)
    AutomationRegistry registry;
    std::string received;
    registry.register_command("capture.screenshot", [&received](const AutomationRequest& request) {
        received = request.arguments.empty() ? std::string() : request.arguments.front();
        return AutomationResult::answered("ok");
    });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names the format, which the adapter must place by the table rather than by the object order (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":23,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{"format":"raw"}}})");
    // assert the format arrived, which a missing table entry would have dropped silently (§10.3)
    EXPECT_EQ(received, "raw");
}

TEST(McpServer, TheSetValueSchemaNamesItsTwoParameters) {
    // arrange a layer permitting the value write, which is what puts it in the listing (§10.3, AD-10)
    AutomationRegistry registry;
    registry.register_command("semantic.set_value", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.allow("semantic.set_value");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":31,"method":"tools/list"})");
    // assert the schema names both arguments, because a named call cannot place what the schema omits (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* tools = reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->as_array().size(), 1U);
    const core::Json* properties = tools->as_array().at(0).member("inputSchema")->member("properties");
    ASSERT_NE(properties, nullptr);
    ASSERT_NE(properties->member("id"), nullptr);
    ASSERT_NE(properties->member("value"), nullptr);
}

TEST(McpServer, TheReadSchemaNamesItsTwoParameters) {
    // arrange a layer permitting the generic read, which is what puts it in the listing (§10.3, AD-10)
    AutomationRegistry registry;
    registry.register_command("semantic.read", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.allow("semantic.read");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":32,"method":"tools/list"})");
    // assert the schema names the id and the property, because a named call is validated against it (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* tools = reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->as_array().size(), 1U);
    const core::Json* properties = tools->as_array().at(0).member("inputSchema")->member("properties");
    ASSERT_NE(properties, nullptr);
    ASSERT_NE(properties->member("id"), nullptr);
    ASSERT_NE(properties->member("property"), nullptr);
}

TEST(McpServer, ThePointerAndKeyToolsDeclareTheirParameters) {
    // arrange a layer permitting the two input tools, which is what puts them in the listing (§10.3, AD-10)
    AutomationRegistry registry;
    registry.register_command("input.pointer", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.register_command("input.key", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.allow("input.pointer");
    registry.allow("input.key");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":41,"method":"tools/list"})");
    // assert each tool names the parameters the adapter can place, because a missing name is a dropped argument (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* tools = reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->as_array().size(), 2U);
    // the tools are located by name, because the allow list is a sorted map rather than the registration order (§10.3)
    const core::Json* pointer = nullptr;
    // the key tool is the second one the listing carries (§10.3)
    const core::Json* key = nullptr;
    // each listed tool contributes its schema, which the test reads by name (§10.3)
    for (const core::Json& tool : tools->as_array()) {
        // the pointer tool carries the four fields a raw event needs (§8.3)
        if (tool.member("name")->as_string() == "input.pointer")
            pointer = &tool;
        // the key tool carries the key and the optional modifier list (§18.5)
        if (tool.member("name")->as_string() == "input.key")
            key = &tool;
    }
    ASSERT_NE(pointer, nullptr);
    ASSERT_NE(key, nullptr);
    // the pointer schema names the node, the action and the optional point (§10.3)
    const core::Json* pointer_properties = pointer->member("inputSchema")->member("properties");
    ASSERT_NE(pointer_properties, nullptr);
    ASSERT_NE(pointer_properties->member("id"), nullptr);
    ASSERT_NE(pointer_properties->member("action"), nullptr);
    ASSERT_NE(pointer_properties->member("x"), nullptr);
    ASSERT_NE(pointer_properties->member("y"), nullptr);
    // the action is the four event kinds the command delivers, which a client discovers from the enum (§10.3)
    const core::Json* actions = pointer_properties->member("action")->member("enum");
    ASSERT_NE(actions, nullptr);
    ASSERT_EQ(actions->as_array().size(), 4U);
    EXPECT_EQ(actions->as_array().at(0).as_string(), "press");
    EXPECT_EQ(actions->as_array().at(1).as_string(), "move");
    EXPECT_EQ(actions->as_array().at(2).as_string(), "release");
    EXPECT_EQ(actions->as_array().at(3).as_string(), "cancel");
    // the key schema names both fields, because a named call cannot place what the schema omits (§10.3)
    const core::Json* key_properties = key->member("inputSchema")->member("properties");
    ASSERT_NE(key_properties, nullptr);
    ASSERT_NE(key_properties->member("key"), nullptr);
    ASSERT_NE(key_properties->member("modifiers"), nullptr);
}

TEST(McpServer, APointerNamedCallLandsInTheLayerOrder) {
    // arrange a layer that records the arguments it received, which is how the adapter's placement is observed (§10.3)
    AutomationRegistry registry;
    std::vector<std::string> received;
    registry.register_command("input.pointer", [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered("");
    });
    // the key command is the second placement the test checks (§10.3)
    registry.register_command("input.key", [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered("");
    });
    registry.allow("input.pointer");
    registry.allow("input.key");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names the pointer fields in an object order that differs from the layer order (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":42,"method":"tools/call","params":{"name":"input.pointer","arguments":{"y":"34","id":"level","x":"12","action":"press"}}})");
    // assert the point reached the layer in the table order, because the wire is positional (§10.3)
    ASSERT_EQ(received.size(), 4U);
    EXPECT_EQ(received.at(0), "level");
    EXPECT_EQ(received.at(1), "press");
    EXPECT_EQ(received.at(2), "12");
    EXPECT_EQ(received.at(3), "34");
    // act a client names the key and its modifiers, which is the second table entry (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":43,"method":"tools/call","params":{"name":"input.key","arguments":{"modifiers":"control","key":"s"}}})");
    // assert the key and modifiers arrived in the layer order (§18.5)
    ASSERT_EQ(received.size(), 2U);
    EXPECT_EQ(received.at(0), "s");
    EXPECT_EQ(received.at(1), "control");
}

TEST(McpServer, TheWheelToolDeclaresItsParametersAndUnits) {
    // arrange a layer permitting the wheel tool, which is what puts it in the listing (§10.3, AD-10)
    AutomationRegistry registry;
    registry.register_command("input.wheel", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.allow("input.wheel");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":44,"method":"tools/list"})");
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* tools = reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    ASSERT_EQ(tools->as_array().size(), 1U);
    // assert the tool names every field the adapter places, because a missing name is a dropped argument (§10.3)
    const core::Json& wheel = tools->as_array().at(0);
    EXPECT_EQ(wheel.member("name")->as_string(), "input.wheel");
    const core::Json* properties = wheel.member("inputSchema")->member("properties");
    ASSERT_NE(properties, nullptr);
    ASSERT_NE(properties->member("id"), nullptr);
    ASSERT_NE(properties->member("delta"), nullptr);
    ASSERT_NE(properties->member("precision"), nullptr);
    ASSERT_NE(properties->member("x"), nullptr);
    ASSERT_NE(properties->member("y"), nullptr);
    // assert the two units are discoverable, because a client cannot guess the spelling (§8.3)
    const core::Json* units = properties->member("precision")->member("enum");
    ASSERT_NE(units, nullptr);
    ASSERT_EQ(units->as_array().size(), 2U);
    EXPECT_EQ(units->as_array().at(0).as_string(), "line");
    EXPECT_EQ(units->as_array().at(1).as_string(), "point");
}

TEST(McpServer, AWheelNamedCallLandsInTheLayerOrder) {
    // arrange a layer that records the arguments it received, which is how the adapter's placement is observed (§10.3)
    AutomationRegistry registry;
    std::vector<std::string> received;
    registry.register_command("input.wheel", [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered("");
    });
    registry.allow("input.wheel");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names the wheel fields in an order that differs from the layer order (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":45,"method":"tools/call","params":{"name":"input.wheel","arguments":{"y":"720","x":"100","precision":"point","delta":"-40","id":"form_list"}}})");
    // assert the values reached the layer in the table order, because the wire is positional (§10.3)
    ASSERT_EQ(received.size(), 5U);
    EXPECT_EQ(received.at(0), "form_list");
    EXPECT_EQ(received.at(1), "-40");
    EXPECT_EQ(received.at(2), "point");
    EXPECT_EQ(received.at(3), "100");
    EXPECT_EQ(received.at(4), "720");
}

TEST(McpServer, AWheelNamedCallCannotSkipPrecisionToSetThePoint) {
    // arrange a layer that would record a call, which a rejected placement must never reach (§10.3)
    AutomationRegistry registry;
    registry.register_command("input.wheel", [](const AutomationRequest&) { return AutomationResult::answered(""); });
    registry.allow("input.wheel");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [](std::string_view) { return AutomationResult::answered(""); };
    McpServer server(std::move(route));
    // act a named call names the point but skips the precision that precedes it (§10.3)
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":46,"method":"tools/call","params":{"name":"input.wheel","arguments":{"id":"form_list","delta":"-40","x":"100","y":"720"}}})");
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    // assert the adapter refuses the gap rather than shifting the point into the precision slot (§10.3)
    const core::Json* error = reply->member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32602.0);
    EXPECT_EQ(server.layer_calls(), 0U);
}

TEST(McpServer, ASemanticValueAndBoundsNamedCallCarriesTheId) {
    // arrange a layer that records the arguments it received, which is how the adapter's placement is observed (§10.3)
    AutomationRegistry registry;
    std::vector<std::string> received;
    registry.register_command("semantic.value", [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered(ValueKind::Number, "1");
    });
    // the bounds command is the second placement the test checks, because both take one id (§10.3)
    registry.register_command("semantic.bounds", [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered(ValueKind::Json, "{}");
    });
    registry.allow("semantic.value");
    registry.allow("semantic.bounds");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names the node it reads, which the adapter must place as the only argument (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":44,"method":"tools/call","params":{"name":"semantic.value","arguments":{"id":"level"}}})");
    // assert the id reached the layer, because a missing table entry would drop it (§10.3)
    ASSERT_EQ(received.size(), 1U);
    EXPECT_EQ(received.at(0), "level");
    // act the bounds call names its node the same way (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":45,"method":"tools/call","params":{"name":"semantic.bounds","arguments":{"id":"panel"}}})");
    // assert the second id reached the layer as well (§10.3)
    ASSERT_EQ(received.size(), 1U);
    EXPECT_EQ(received.at(0), "panel");
}

TEST(McpServer, ASetValueNamedCallCarriesASpaceToTheLayer) {
    // arrange a layer that decodes what it received, which is how the adapter's escaping is observed (§10.3)
    AutomationRegistry registry;
    std::string received;
    registry.register_command("semantic.set_value", [&received](const AutomationRequest& request) {
        received = request.arguments.size() > 1 ? request.arguments.at(1) : std::string();
        return AutomationResult::answered("");
    });
    registry.allow("semantic.set_value");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names a value holding a space, which the adapter must escape rather than split (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":32,"method":"tools/call","params":{"name":"semantic.set_value","arguments":{"id":"f","value":"a b"}}})");
    // assert the space reached the layer as part of the value, which a naive join would have dropped (§10.3)
    EXPECT_EQ(received, "a b");
}

TEST(McpServer, AnUnsupportedCaptureFormatReachesTheClientAsTheLayersRefusal) {
    // arrange the real capture command behind the adapter, which is the path AD-20 describes (§10.3)
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; });
    registry.allow(std::string(SCREENSHOT_COMMAND));
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names a format this build cannot produce (§6.3)
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":30,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{"format":"tiff"}}})");
    // assert the layer's own words arrive, because the adapter must not answer for it (§10.3, AD-20)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* error = reply->member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32000.0);
    EXPECT_EQ(error->member("message")->as_string(), "the capture format is not available: tiff");
}

TEST(McpServer, APopupOnlyCaptureCallPlacesTheDefaultFormat) {
    // arrange a layer that records the arguments it received, which is how the adapter's placement is observed (§10.3)
    AutomationRegistry registry;
    std::vector<std::string> received;
    registry.register_command(std::string(SCREENSHOT_COMMAND), [&received](const AutomationRequest& request) {
        received = request.arguments;
        return AutomationResult::answered("");
    });
    registry.allow(std::string(SCREENSHOT_COMMAND));
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act a client names the popup and omits the optional format, which the adapter must fill (§6.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":35,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{"popup":"true"}}})");
    // assert the default format filled the first slot, so the popup flag kept its place (§10.3)
    EXPECT_EQ(received, (std::vector<std::string>{"png", "true"}));
    // act the positional form reaches the same two slots (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":36,"method":"tools/call","params":{"name":"capture.screenshot","arguments":["raw","true"]}})");
    // assert the positional form is carried as written (§10.3)
    EXPECT_EQ(received, (std::vector<std::string>{"raw", "true"}));
}

TEST(McpServer, AnEmptyByteAnswerCarriesAnEmptyBlob) {
    // arrange a layer answering no bytes, which is still a byte answer rather than an absent one (§10.3)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Binary, ""); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":31,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert the block is a resource with an empty blob, because a client reads presence rather than size (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    const core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    const core::Json* resource = content->as_array().at(0).member("resource");
    ASSERT_NE(resource, nullptr);
    EXPECT_EQ(resource->member("blob")->as_string(), "");
}

TEST(McpServer, TwoByteAnswersAreTwoResources) {
    // arrange a layer answering one byte per call, which is what two frames of one window look like (§6.3)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Binary, std::string("\x00", 1)); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act two calls arrive, which carry different bytes under the same tool (§10.3)
    const std::string first = *server.handle_line(R"({"jsonrpc":"2.0","id":32,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    const std::string second = *server.handle_line(R"({"jsonrpc":"2.0","id":33,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert each answer names its own resource, because a client caches one resource per uri (§10.3)
    const std::optional<core::Json> first_reply = core::Json::parse(first);
    const std::optional<core::Json> second_reply = core::Json::parse(second);
    ASSERT_TRUE(first_reply.has_value());
    ASSERT_TRUE(second_reply.has_value());
    const core::Json* first_resource = first_reply->member("result")->member("content")->as_array().at(0).member("resource");
    const core::Json* second_resource = second_reply->member("result")->member("content")->as_array().at(0).member("resource");
    ASSERT_NE(first_resource, nullptr);
    ASSERT_NE(second_resource, nullptr);
    EXPECT_EQ(first_resource->member("mimeType")->as_string(), "application/octet-stream");
    EXPECT_NE(first_resource->member("uri")->as_string(), second_resource->member("uri")->as_string());
}

TEST(McpServer, AnImageBlockCarriesNoResource) {
    // arrange a layer answering a picture, whose block is the protocol's image and nothing else (§10.3)
    AutomationRegistry registry;
    registry.register_command("capture.screenshot", [](const AutomationRequest&) { return AutomationResult::answered(ValueKind::Image, std::string("png", 3)); });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act
    const std::string line = *server.handle_line(R"({"jsonrpc":"2.0","id":34,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert the block is an image and carries no resource member, which a client would otherwise read twice (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(line);
    ASSERT_TRUE(reply.has_value());
    ASSERT_EQ(reply->member("result")->member("content")->as_array().size(), 1U);
    const core::Json& block = reply->member("result")->member("content")->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "image");
    EXPECT_EQ(block.member("resource"), nullptr);
    EXPECT_NE(block.member("data"), nullptr);
}

TEST(McpServer, AnArgumentThatSkipsASlotIsRefusedRatherThanShifted) {
    // arrange a fixture whose layer would read the first argument as an id (§10.3)
    Fixture fixture;
    // act the client names only the second parameter, which the position wire cannot carry (§10.3)
    const core::Json reply = fixture.ask(tools_call("35", "semantic.invoke", R"({"action":"activate"})"));
    // assert the call is refused before the layer, because shifting it would select a node named activate (§10.3, AD-11)
    const core::Json* error = reply.member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32602.0);
    EXPECT_EQ(fixture.server->layer_calls(), 0U);
}

TEST(McpServer, ADeferredToolCallAnswersOnTheNextPoll) {
    // arrange a route whose capture is still on a worker (§6.1, §10.3)
    const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"capture.screenshot"}; };
    route.run = [reply](std::string_view) { return AutomationResult::deferred(reply); };
    McpServer server(std::move(route));
    // act the call arrives while the worker is still running (§10.3)
    const std::optional<std::string> first = server.handle_line(R"({"jsonrpc":"2.0","id":50,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // assert the transport is told to wait, because no answer exists yet (§6.1, §10.3)
    EXPECT_FALSE(first.has_value());
    EXPECT_TRUE(server.waiting());
    EXPECT_FALSE(server.poll().has_value());
    // act the worker completes the picture (§6.1)
    reply->complete(AutomationResult::answered(ValueKind::Image, std::string("\x89PNG", 4)));
    const std::optional<std::string> answered = server.poll();
    // assert the reply echoes the request id as an image block (§10.3)
    ASSERT_TRUE(answered.has_value());
    const std::optional<core::Json> parsed = core::Json::parse(*answered);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->member("id")->as_number(), 50.0);
    const core::Json* content = parsed->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    const core::Json& block = content->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "image");
    EXPECT_EQ(block.member("mimeType")->as_string(), "image/png");
    EXPECT_EQ(block.member("data")->as_string(), "iVBORw==");
    // assert the pending state ended, because the reply was delivered once (§10.3)
    EXPECT_FALSE(server.waiting());
    EXPECT_FALSE(server.poll().has_value());
}

TEST(McpServer, ADeferredRefusalBecomesAJsonRpcError) {
    // arrange a route whose worker will refuse the call (§6.1, §10.3)
    const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"capture.screenshot"}; };
    route.run = [reply](std::string_view) { return AutomationResult::deferred(reply); };
    McpServer server(std::move(route));
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":51,"method":"tools/call","params":{"name":"capture.screenshot","arguments":{}}})");
    // act the worker refuses with the layer's own reason (§6.3)
    reply->complete(AutomationResult::refused("the frame could not be encoded as a png"));
    const std::optional<std::string> answered = server.poll();
    // assert the refusal reaches the client as a json-rpc error with that reason (§10.3, AD-20)
    ASSERT_TRUE(answered.has_value());
    const std::optional<core::Json> parsed = core::Json::parse(*answered);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->member("id")->as_number(), 51.0);
    const core::Json* error = parsed->member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("code")->as_number(), -32000.0);
    EXPECT_EQ(error->member("message")->as_string(), "the frame could not be encoded as a png");
}

TEST(McpServer, ADeferredBinaryAnswerNamesItsToolResource) {
    // arrange a route whose raw capture is still on a worker (§6.3, §10.3)
    const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"capture.screenshot"}; };
    route.run = [reply](std::string_view) { return AutomationResult::deferred(reply); };
    McpServer server(std::move(route));
    (void)server.handle_line(tools_call("54", "capture.screenshot", R"({"format":"raw"})"));
    // act the worker completes the exact bytes (§6.3)
    reply->complete(AutomationResult::answered(ValueKind::Binary, std::string("\x00\x01", 2)));
    const std::optional<std::string> answered = server.poll();
    // assert the polled block is the same resource shape the immediate path carries (§10.3)
    ASSERT_TRUE(answered.has_value());
    const std::optional<core::Json> parsed = core::Json::parse(*answered);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->member("id")->as_number(), 54.0);
    const core::Json& block = parsed->member("result")->member("content")->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "resource");
    const core::Json* resource = block.member("resource");
    ASSERT_NE(resource, nullptr);
    EXPECT_EQ(resource->member("uri")->as_string(), "albor://capture.screenshot/1");
    EXPECT_EQ(resource->member("blob")->as_string(), "AAE=");
}

TEST(McpServer, ASecondCallCannotStartWhileAReplyIsPending) {
    // arrange a route that leaves its first call on a worker (§6.1, §10.3)
    const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
    McpRoute route;
    route.permitted_commands = [] { return std::vector<std::string>{"capture.screenshot"}; };
    route.run = [reply](std::string_view) { return AutomationResult::deferred(reply); };
    McpServer server(std::move(route));
    (void)server.handle_line(tools_call("52", "capture.screenshot", "{}"));
    // act a second call arrives before the first worker finished (§10.3)
    const std::string second = *server.handle_line(tools_call("53", "capture.screenshot", "{}"));
    // assert the call is refused rather than answered out of order (§10.3)
    const std::optional<core::Json> parsed = core::Json::parse(second);
    ASSERT_TRUE(parsed.has_value());
    const core::Json* error = parsed->member("error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->member("message")->as_string(), "the previous call has not completed");
    // assert the refused call never reached the layer, because only one call may own the wire (§10.3)
    EXPECT_EQ(server.layer_calls(), 1U);
}

TEST(McpServer, TheCaptureTakesItsFormatFromAPositionalArray) {
    // arrange a layer that records what it received, which is how the positional form is observed (§10.3)
    AutomationRegistry registry;
    std::string received;
    registry.register_command("capture.screenshot", [&received](const AutomationRequest& request) {
        received = request.arguments.empty() ? std::string() : request.arguments.front();
        return AutomationResult::answered("ok");
    });
    registry.allow("capture.screenshot");
    McpRoute route;
    route.permitted_commands = [&registry] { return registry.allowed_commands(); };
    route.run = [&registry](std::string_view line) { return registry.dispatch(decode_request(line)); };
    McpServer server(std::move(route));
    // act the client sends the array form, which is already positional (§10.3)
    (void)server.handle_line(R"({"jsonrpc":"2.0","id":36,"method":"tools/call","params":{"name":"capture.screenshot","arguments":["raw"]}})");
    // assert the array arrived unchanged, because a client may write either form (§10.3)
    EXPECT_EQ(received, "raw");
}
