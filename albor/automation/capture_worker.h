#pragma once

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "albor/automation/capture_commands.h"

namespace albor::automation
{
    // the worker that turns a captured frame into a png away from the ui thread (§6.1, §10.3)
    class CaptureWorker final : public CaptureEncoder
    {
    public:
        // start the worker thread, which waits idle until the first capture arrives (§10.3)
        CaptureWorker();

        // stop the worker after the job it already started, which a test and a shutdown both need (§6.1)
        ~CaptureWorker() override;

        CaptureWorker(const CaptureWorker&) = delete;
        CaptureWorker& operator=(const CaptureWorker&) = delete;
        CaptureWorker(CaptureWorker&&) = delete;
        CaptureWorker& operator=(CaptureWorker&&) = delete;

        // take an owned frame and answer a png when the worker finishes (§6.1, §10.3)
        [[nodiscard]] std::shared_ptr<DeferredReply> encode(CapturedFrame frame) override;

    private:
        // one frame the worker still has to encode, which owns the pixels and the reply (§6.1, §10.3)
        struct Job
        {
            // the frame read on the ui thread, which moves here without a copy (§6.1)
            CapturedFrame frame;

            // the reply the worker completes when the picture is ready (§10.3)
            std::shared_ptr<DeferredReply> reply;
        };

        // the worker body, which encodes one queued frame at a time (§6.1)
        void run();

        // the thread that owns every encode, which is the one stage the ui thread never runs (§6.1, §10.3)
        std::thread m_thread;

        // the frames waiting to be encoded, in the order the captures arrived (§10.3)
        std::deque<Job> m_jobs;

        // the lock every queue operation holds, because the ui thread pushes while the worker pops (§6.1)
        std::mutex m_mutex;

        // the condition the worker waits on for the next frame (§6.1)
        std::condition_variable m_condition;

        // whether the worker was asked to stop, which it observes after the queued jobs (§10.3)
        bool m_stopping = false;
    };
} // namespace albor::automation
