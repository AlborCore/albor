#include "albor/automation/capture_worker.h"

#include <new>
#include <string>
#include <utility>

#include "albor/automation/deferred_reply.h"
#include "albor/automation/png_writer.h"

namespace albor::automation
{
    CaptureWorker::CaptureWorker() {
        // the thread starts after every member exists, because run() locks the queue and the condition (§6.1)
        m_thread = std::thread([this] { run(); });
    }

    CaptureWorker::~CaptureWorker() {
        {
            // the lock is taken because the worker reads the flag while it waits (§6.1)
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        // the worker is woken, so it observes the flag instead of waiting for another frame (§6.1)
        m_condition.notify_all();
        // a thread that was never started cannot be joined, so only a live one is (§10.3)
        if (m_thread.joinable())
            m_thread.join();
    }

    std::shared_ptr<DeferredReply> CaptureWorker::encode(CapturedFrame frame) {
        // the reply is created before the job, because the caller polls it while the worker writes it (§6.1, §10.3)
        const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
        {
            // the lock is taken because the worker pops while the ui thread pushes (§6.1)
            const std::lock_guard<std::mutex> lock(m_mutex);
            // a worker that is stopping refuses the frame, because its thread is about to end (§10.3)
            if (m_stopping) {
                // the refusal completes now, so the caller never waits on a reply no thread will write (§10.3)
                reply->complete(AutomationResult::refused("the capture encoder is stopping"));
                return reply;
            }
            // the frame moves into the queue, because the ui thread owns it no longer (§6.1)
            m_jobs.push_back(Job{.frame = std::move(frame), .reply = reply});
        }
        // the worker is woken so that the encode starts without waiting for another capture (§6.1)
        m_condition.notify_one();
        // the pending reply is handed back, which the transport polls on a later frame (§10.3)
        return reply;
    }

    void CaptureWorker::run() {
        for (;;) {
            Job job;
            {
                // the lock is taken because the ui thread pushes while the worker waits (§6.1)
                std::unique_lock<std::mutex> lock(m_mutex);
                // the wait ends on a queued frame or on the stopping flag, never on a timer (§6.1)
                m_condition.wait(lock, [this] { return m_stopping || !m_jobs.empty(); });
                // a stopping worker with no frame left ends its thread, because it owes no reply (§10.3)
                if (m_jobs.empty())
                    return;
                // the oldest capture runs first, which keeps the replies in request order (§10.3)
                job = std::move(m_jobs.front());
                // the frame leaves the queue before it is encoded, because the queue only holds work (§6.1)
                m_jobs.pop_front();
            }
            try {
                // the png is encoded away from the ui thread, where the denser level costs no frame (§6.1, §10.3)
                std::string png = encode_png(job.frame.width, job.frame.height, job.frame.pixels, PngCompression::Dense);
                // a frame the encoder could not compress is refused, because an empty picture reads as a black one (§6.3)
                if (png.empty())
                    job.reply->complete(AutomationResult::refused("the frame could not be encoded as a png"));
                else
                    job.reply->complete(AutomationResult::answered(ValueKind::Image, std::move(png)));
            }
            catch (const std::bad_alloc&) {
                // a frame the build cannot allocate is refused, because automation never terminates the window (§10.3)
                job.reply->complete(AutomationResult::refused("the frame could not be encoded: out of memory"));
            }
            catch (...) {
                // any other failure is refused too, because an exception on a thread terminates the process (§10.3)
                job.reply->complete(AutomationResult::refused("the frame could not be encoded"));
            }
        }
    }
} // namespace albor::automation
