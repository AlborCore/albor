#pragma once

namespace albor::x11
{
    // install the x11 clipboard selection, which the platform adapter calls once at load (§3.5, AD-16)
    void install_x11_clipboard();
} // namespace albor::x11
