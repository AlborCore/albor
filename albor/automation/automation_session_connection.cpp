#include "albor/automation/automation_session_connection.h"

#include <utility>

#include "albor/automation/automation_protocol.h"
#include "albor/automation/deferred_reply.h"

namespace albor::automation
{
    SessionConnection::SessionConnection(AutomationRegistry& registry, std::string token) :
        m_session(registry, std::move(token)) {}

    std::optional<std::string> SessionConnection::handle(std::string_view line) {
        // a reply a worker still owns holds every later line, because the wire is one request and one reply (§10.3)
        if (m_pending)
            return std::nullopt;
        // the line runs through the session, which is the only path into the application (§10.3, AD-20)
        const AutomationResult result = m_session.handle(line);
        // a deferred result is stored until the worker finishes, which the transport polls (§6.1, §10.3)
        if (result.waiting()) {
            m_pending = result;
            return std::nullopt;
        }
        // the raw protocol always answers, because a handshake and a completed command both have a result (§10.3)
        return encode_result(result);
    }

    std::optional<std::string> SessionConnection::poll() {
        // a connection with no pending reply has nothing to poll (§10.3)
        if (!m_pending)
            return std::nullopt;
        // a worker that is still running leaves the reply for the next pass (§6.1)
        if (!m_pending->pending_reply->ready())
            return std::nullopt;
        // the reply is consumed once, because the transport writes it once (§10.3)
        const AutomationResult result = m_pending->pending_reply->take();
        // the pending state is cleared before the result is encoded, so a later line may run (§10.3)
        m_pending.reset();
        // the completed result is encoded exactly as a synchronous one (§10.3)
        return encode_result(result);
    }

    bool SessionConnection::waiting() const { return m_pending.has_value(); }
} // namespace albor::automation
