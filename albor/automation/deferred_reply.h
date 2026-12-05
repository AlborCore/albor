#pragma once

#include <mutex>

#include "albor/automation/automation_protocol.h"

namespace albor::automation
{
    // one reply a worker is still producing, which the connection polls until it is ready (§6.1, §10.3)
    class DeferredReply
    {
    public:
        DeferredReply() = default;

        DeferredReply(const DeferredReply&) = delete;
        DeferredReply& operator=(const DeferredReply&) = delete;
        DeferredReply(DeferredReply&&) = delete;
        DeferredReply& operator=(DeferredReply&&) = delete;
        ~DeferredReply() = default;

        // complete the reply, which the worker calls once and which every later poll observes (§6.1, §10.3)
        void complete(AutomationResult result);

        // report whether the worker has completed the reply, which the ui thread polls (§6.1, §10.3)
        [[nodiscard]] bool ready() const;

        // take the completed reply, which the ui thread calls once after ready (§6.1, §10.3)
        [[nodiscard]] AutomationResult take();

    private:
        // the lock every state change holds, because the worker and the ui thread meet here (§6.1)
        mutable std::mutex m_mutex;

        // whether the result is ready, which complete raises and take consumes (§10.3)
        bool m_ready = false;

        // the result the worker completed, which take moves out (§10.3)
        AutomationResult m_result;
    };
} // namespace albor::automation
