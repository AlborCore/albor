#pragma once

#include <xcb/xcb.h>

namespace albor::x11
{
    // dispatch one clipboard event, which reports whether it belonged to the selection (§3.5)
    [[nodiscard]] bool dispatch_clipboard_event(xcb_generic_event_t* event);

    // dispatch the window events a blocking paste stashed, which the loop calls each iteration (§3.5)
    void drain_clipboard_pending_events();
} // namespace albor::x11
