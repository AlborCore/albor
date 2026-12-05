#pragma once

#include <optional>
#include <string>

#include "albor/automation/automation_connection.h"
#include "albor/automation/automation_registry.h"
#include "albor/automation/automation_session.h"

namespace albor::automation
{
    // default manual host connection, no adapter installed
    class SessionConnection final : public AutomationConnection
    {
    public:
        // session built over published token, client authenticates transport
        SessionConnection(AutomationRegistry& registry, std::string token);

        // answer a handshake or a command with the documented raw wire line, which is a reply every time (§10.3)
        [[nodiscard]] std::optional<std::string> handle(std::string_view line) override;

        // take a reply a worker completed since the last pass, or nothing while it is still running (§6.1, §10.3)
        [[nodiscard]] std::optional<std::string> poll() override;

        // report whether the command is still waiting for a worker (§6.1, §10.3)
        [[nodiscard]] bool waiting() const override;

    private:
        // the conversation this client owns, which gates every command on its handshake (§10.3, AD-10)
        AutomationSession m_session;

        // the reply a worker still owns, which the transport polls until it lands (§6.1, §10.3)
        std::optional<AutomationResult> m_pending;
    };
} // namespace albor::automation
