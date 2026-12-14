#pragma once

#include <cstddef>
#include <memory>

#include "albor/accessibility/accessibility_adapter.h"
#include "albor/core/native_window_handle.h"
#include "albor/semantics/semantic_provider.h"

namespace albor::accessibility
{
    // one bridge that follows the active surface, which is the main window or the popup over it (§10.2)
    class AccessibilitySession
    {
    public:
        // build the session over the platform bridge, which is absent where the platform has none (§10.2)
        AccessibilitySession();

        // build the session over a bridge the caller supplies, which a test substitutes (§10.2)
        explicit AccessibilitySession(std::unique_ptr<AccessibilityAdapter> adapter);

        // detach the bridge before the windows it published into go away (§5.2, §10.2)
        ~AccessibilitySession();

        AccessibilitySession(const AccessibilitySession&) = delete;

        AccessibilitySession& operator=(const AccessibilitySession&) = delete;

        // report whether this build has a bridge for the session to drive (§10.2)
        [[nodiscard]] bool available() const;

        // hand out the bridge, which a platform suite reads its native publication through (§10.2)
        [[nodiscard]] AccessibilityAdapter* adapter() const;

        // attach the session to the main window and publish its tree (§10.2)
        void attach_main(NativeWindowHandle window, const SemanticTree& tree);

        // switch the publication to a popup window and publish the popup tree (§10.2)
        void attach_popup(NativeWindowHandle popup, const SemanticTree& tree);

        // switch back to the main window and republish its tree (§10.2)
        void detach_popup(const SemanticTree& main_tree);

        // detach the bridge from whichever window it currently names (§5.2, §10.2)
        void detach();

        // report how many nodes the last publication held, which a test reads (§10.2)
        [[nodiscard]] std::size_t published_node_count() const;

    private:
        // the platform bridge, which the session owns for the application's lifetime (§10.2)
        std::unique_ptr<AccessibilityAdapter> m_adapter;

        // the main window the popup falls back to, which the caller owns (§5.2)
        NativeWindowHandle m_main;

        // whether a main window was attached, because a popup may open before one is named (§10.2)
        bool m_main_attached = false;

        // whether the current publication is a popup, which detach_popup consumes (§10.2)
        bool m_popup_attached = false;
    };
} // namespace albor::accessibility
