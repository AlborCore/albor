#pragma once

#include "albor/ui/ui_event.h"

namespace albor
{
    // a node that accepts the keys an owner window keeps while a popup floats over it (§8.3)
    class PopupKeyTarget
    {
    public:
        virtual ~PopupKeyTarget() = default;

        // offer one forwarded key, reporting whether the target consumed it (§8.3)
        virtual bool dispatch_popup_key(Event& event) = 0;

        // report whether an escape that reached the target dismisses the surface (§5.1, §8.3)
        [[nodiscard]] virtual bool popup_escape_dismisses() const {
            // a target without a nested level dismisses on the one escape, which is the ordinary popup rule (§5.1)
            return true;
        }

        // report whether an activation that reached the target dismisses the surface (§5.1, §8.3)
        [[nodiscard]] virtual bool popup_activation_dismisses() const {
            // a target without a nested level dismisses after the action, which is the ordinary popup rule (§5.1)
            return true;
        }

        // tell the target the surface left the screen, which lets it reset a nested level (§5.1)
        virtual void popup_did_close() {}
    };
} // namespace albor
