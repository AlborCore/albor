#include "albor/automation/host/capture_target.h"

#include <chrono>
#include <utility>

#include "albor/render/render_context.h"
#include "albor/render/render_executor.h"
#include "albor/render/screenshot.h"

namespace albor::automation
{
    CapturedFrame capture_window(const dev::WindowBinding& binding, std::chrono::milliseconds budget) {
        // a binding without a surface or an executor names no window a capture can read (§6.3, §10.3)
        if (binding.surface == nullptr || binding.executor == nullptr)
            return CapturedFrame{.error = "the binding carries no surface to capture", .width = 0, .height = 0, .pixels = {}};
        const RenderSurface& surface = *static_cast<const RenderSurface*>(binding.surface);
        // a surface with no frame at its current extent is refused before the wait (§6.3)
        if (surface.presented_frames() == 0)
            return CapturedFrame{.error = "the window has not presented a frame at its current size", .width = 0, .height = 0, .pixels = {}};
        // one deadline spans the settle and the read, so the ui thread waits at most one budget (§6.1, §6.3)
        const auto deadline = std::chrono::steady_clock::now() + budget;
        // the settle gets the whole budget, because an occluded window may never present (§6.1, §6.3)
        const auto settle_budget = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        // a settle with no budget left is the stated refusal rather than another wait (§6.3)
        if (settle_budget <= std::chrono::milliseconds::zero())
            return CapturedFrame{.error = "the window did not present a frame within the capture budget", .width = 0, .height = 0, .pixels = {}};
        // the executor is settled within the budget, because an occluded window may never present (§6.1, §6.3)
        if (!static_cast<RenderExecutor*>(binding.executor)->flush_for(settle_budget))
            return CapturedFrame{.error = "the window did not present a frame within the capture budget", .width = 0, .height = 0, .pixels = {}};
        // a surface that lost its device is refused once the executor is idle, because no frame can be read (§6.3)
        if (!surface.valid())
            return CapturedFrame{.error = "the window cannot present a frame", .width = 0, .height = 0, .pixels = {}};
        // the read gets what the settle left, because both waits share one deadline (§6.1, §6.3)
        const auto read_budget = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        // a settle that spent the whole budget leaves the read no time, which is stated rather than waited for (§6.3)
        if (read_budget <= std::chrono::milliseconds::zero())
            return CapturedFrame{.error = "the window did not present a frame within the capture budget", .width = 0, .height = 0, .pixels = {}};
        // the last frame the window presented is read within the same deadline (§6.3, §6.1)
        Screenshot shot = capture_surface(surface, read_budget);
        // a read that produced no bytes is a refusal, and an expired deadline states the budget (§6.3)
        if (shot.empty()) {
            // an expired deadline is the budget refusal, because the device did not answer in time (§6.3)
            if (std::chrono::steady_clock::now() >= deadline)
                return CapturedFrame{.error = "the window did not present a frame within the capture budget", .width = 0, .height = 0, .pixels = {}};
            // a read that returned at once names the missing frame, which keeps a black frame as a refusal (§6.3)
            return CapturedFrame{.error = "the window has not presented a frame at its current size", .width = 0, .height = 0, .pixels = {}};
        }
        // the bytes move out of the read, because a window frame is large enough that a copy would be felt (§6.3)
        return CapturedFrame{.error = "", .width = shot.width, .height = shot.height, .pixels = std::move(shot.pixels)};
    }
} // namespace albor::automation
