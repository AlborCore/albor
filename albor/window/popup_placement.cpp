#include "albor/window/popup_placement.h"

#include <algorithm>
#include <cmath>

namespace albor
{
    // the margin a window actually carries, where a write that is not a positive number reserves nothing (§5.2)
    namespace
    {
        float margin_of(float card_inset) {
            // a margin that is not a number cannot be laid out, so it reserves nothing (§5.2)
            return std::isfinite(card_inset) && card_inset > 0.0f ? card_inset : 0.0f;
        }
    } // namespace

    Rect popup_window_geometry(Size surface, float card_inset) {
        // the margin is read once, because the geometry and the extent both derive from it (§5.2)
        const float inset = margin_of(card_inset);
        // a margin wider than the surface leaves no card, so the geometry keeps one drawable pixel (§5.2)
        const float width = std::max(1.0f, std::max(0.0f, surface.width) - inset * 2.0f);
        // the same floor applies to the height, which keeps the reported card presentable (§5.2)
        const float height = std::max(1.0f, std::max(0.0f, surface.height) - inset * 2.0f);
        // the card is the surface without its cast margin, which is the rectangle the compositor places (§5.2)
        return Rect{.x = inset, .y = inset, .width = width, .height = height};
    }

    PopupPressTarget popup_margin_press_target(Rect trigger, Point point_in_owner) {
        // a point inside the trigger is the control the popup hangs from, so the toggle stays reachable (§5.2)
        const bool on_trigger = point_in_owner.x >= trigger.x && point_in_owner.y >= trigger.y && point_in_owner.x < trigger.x + trigger.width && point_in_owner.y < trigger.y + trigger.height;
        // the trigger reclaims its own press, while every other margin press dismisses the popup (§5.2)
        return on_trigger ? PopupPressTarget::Owner : PopupPressTarget::Dismiss;
    }
} // namespace albor
