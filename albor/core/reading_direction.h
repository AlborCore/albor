#pragma once

namespace albor
{
    // the direction a reader follows, which layout mirrors for and text shapes in (§8.2, §9.2)
    enum class ReadingDirection
    {
        // the reader starts at the left edge and moves toward the right (§8.2)
        LeftToRight,

        // the reader starts at the right edge and moves toward the left (§8.2)
        RightToLeft
    };
} // namespace albor
