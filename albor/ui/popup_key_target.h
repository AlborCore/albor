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
    };
} // namespace albor
