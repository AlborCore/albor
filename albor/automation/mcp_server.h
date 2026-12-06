#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "albor/automation/automation_protocol.h"
#include "albor/core/json.h"

namespace albor::automation
{
    // the MCP revision this adapter speaks, which the transparent host also publishes in discovery (§10.3)
    [[nodiscard]] std::string_view mcp_protocol_version();

    // how the adapter reaches the automation layer, which is the only path it may take (AD-20, §10.3)
    struct McpRoute
    {
        // the commands the allow list currently permits, which becomes the tool list a client sees (§10.3, AD-20)
        std::function<std::vector<std::string>()> permitted_commands;

        // run one command line through the automation layer, which is where every request ends (§10.3, AD-20)
        std::function<AutomationResult(std::string_view)> run;

        // authenticate the token an initialize request carries, which the session compares (§10.3, AD-10)
        std::function<bool(std::string_view)> authenticate;

        // report whether the conversation has authenticated, which gates every later request (§10.3, AD-10)
        std::function<bool()> authenticated;
    };

    // the protocol adapter, which reaches nothing the automation layer would refuse (§10.3, AD-20)
    class McpServer
    {
    public:
        // build an adapter over a route, which is the only thing it can reach (§10.3, AD-20)
        explicit McpServer(McpRoute route);

        // handle one json-rpc request line, returning nothing for a notification, which takes no reply (§12.2)
        [[nodiscard]] std::optional<std::string> handle_line(std::string_view line);

        // take the reply a worker completed since the last pass, or nothing while it is still running (§6.1, §10.3)
        [[nodiscard]] std::optional<std::string> poll();

        // report whether a tool call is still waiting for a worker (§6.1, §10.3)
        [[nodiscard]] bool waiting() const;

        // how many calls reached the automation layer, which a test asserts against (§10.3, AD-20)
        [[nodiscard]] std::size_t layer_calls() const;

    private:
        // build the result envelope for a completed tool call, which both the immediate and the polled path share (§10.3)
        [[nodiscard]] std::string render_result(const core::Json& id, const std::string& tool, const AutomationResult& result);

        // the route every call takes, which is the only path into the application (§10.3, AD-20)
        McpRoute m_route;

        // the request id a pending tool call answers, which the reply must echo (§10.3)
        std::optional<core::Json> m_pending_id;

        // the tool name a pending call answers, which names a binary resource (§10.3)
        std::optional<std::string> m_pending_tool;

        // the tool call a worker still owns, which a later poll renders (§6.1, §10.3)
        std::optional<AutomationResult> m_pending;

        // how many calls reached the layer, which a test asserts against (§10.3, AD-20)
        std::size_t m_layer_calls = 0;

        // how many byte replies this server carried, which names each resource distinctly (§10.3)
        std::size_t m_resource_sequence = 0;
    };
} // namespace albor::automation
