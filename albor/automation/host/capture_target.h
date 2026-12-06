#pragma once

#include <chrono>

#include "albor/automation/capture_commands.h"
#include "albor/core/dev_hook.h"

namespace albor::automation
{
    // the longest a capture waits for a window to settle and its device to answer (§6.1, §6.3)
    inline constexpr std::chrono::milliseconds CAPTURE_BUDGET{250};

    // read the last frame a window presented within the budget, which is the one capture seam (§6.3, §10.3)
    [[nodiscard]] CapturedFrame capture_window(const dev::WindowBinding& binding, std::chrono::milliseconds budget = CAPTURE_BUDGET);
} // namespace albor::automation
