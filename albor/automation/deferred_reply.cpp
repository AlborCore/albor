#include "albor/automation/deferred_reply.h"

#include <utility>

namespace albor::automation
{
    void DeferredReply::complete(AutomationResult result) {
        // a completion cannot itself wait on a worker, because no later poll would reach it (§10.3)
        result.pending_reply.reset();
        // the lock is taken because the ui thread reads the reply while the worker writes it (§6.1)
        const std::lock_guard<std::mutex> lock(m_mutex);
        // the first completion wins, so a second worker cannot rewrite an answer already handed over (§10.3)
        if (m_ready)
            return;
        // the completed reply is what take hands to the connection (§10.3)
        m_result = std::move(result);
        // the flag is raised last, so a poll that sees it sees the whole result (§6.1)
        m_ready = true;
    }

    bool DeferredReply::ready() const {
        // the lock is taken because the worker raises the flag while the ui thread reads it (§6.1)
        const std::lock_guard<std::mutex> lock(m_mutex);
        // the flag is the whole state a poll reads (§10.3)
        return m_ready;
    }

    AutomationResult DeferredReply::take() {
        // the lock is taken because take consumes the result the worker wrote (§6.1)
        const std::lock_guard<std::mutex> lock(m_mutex);
        // a reply taken before it is ready has nothing to hand over, which is stated rather than guessed (§10.3)
        if (!m_ready)
            return AutomationResult::refused("the reply is not ready");
        // the reply is consumed once, because the connection delivers it once (§10.3)
        m_ready = false;
        // the completed result moves out, which leaves the cell empty for no second take (§10.3)
        return std::move(m_result);
    }
} // namespace albor::automation
