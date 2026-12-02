#pragma once

#include "albor/core/geometry.h"

namespace albor
{
    // which surface owns a press that landed in a popup's reserved cast margin (§5.2)
    enum class PopupPressTarget
    {
        // the press belongs to the trigger the popup hangs from, which keeps the trigger clickable (§5.2)
        Owner,

        // the press dismisses the popup, because it landed on no control of the owner (§5.2)
        Dismiss,
    };

    // the window geometry a popup reports, which is the card the surface carries inside its cast margin (§5.2)
    [[nodiscard]] Rect popup_window_geometry(Size surface, float card_inset);

    // decide which surface owns a press in the reserved margin, which only the trigger reclaims (§5.2)
    [[nodiscard]] PopupPressTarget popup_margin_press_target(Rect trigger, Point point_in_owner);
} // namespace albor
