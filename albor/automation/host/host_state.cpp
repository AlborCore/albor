#include "albor/automation/host/host_state.h"

#include <algorithm>

namespace albor::automation
{
    void HostBindings::bind(const dev::WindowBinding& binding) {
        // an existing root is removed first, because binding it again must not duplicate its observation (§10.3)
        const auto existing = std::ranges::find(m_bindings, binding.root, &HostBinding::root);
        // the old entry is erased before the new one is appended, so the same tree cannot appear twice (§10.3)
        if (existing != m_bindings.end())
            m_bindings.erase(existing);
        // the tree is appended last, which makes it the active one and keeps every handle the seam carried (§10.3)
        m_bindings.push_back(binding);
    }

    void HostBindings::unbind(void* root) {
        // an unknown root is ignored, because closing one window must not release another binding (§10.3)
        const auto existing = std::ranges::find(m_bindings, root, &HostBinding::root);
        // the entry is erased only when it was found, which leaves every other tree untouched (§10.3)
        if (existing != m_bindings.end())
            m_bindings.erase(existing);
    }

    bool HostBindings::empty() const {
        // the stack is empty only when no tree is left, which is what triggers a stop (§10.3)
        return m_bindings.empty();
    }

    std::size_t HostBindings::count() const {
        // the count is the number of live trees, which a duplicate test reads back (§10.3)
        return m_bindings.size();
    }

    const HostBinding* HostBindings::active() const {
        // an empty stack has no active tree, which every semantic command checks (§10.3)
        if (m_bindings.empty())
            return nullptr;
        // the most recently bound tree is active, because it is the window the user just opened (§10.3)
        return &m_bindings.back();
    }

    const HostBinding* HostBindings::active_main() const {
        // the stack is walked back for the newest ordinary window, which a main capture reads (§10.3)
        for (auto binding = m_bindings.rbegin(); binding != m_bindings.rend(); ++binding) {
            // a popup is captured by name, so the ordinary window stays the main target (§5.2, §10.3)
            if (!binding->popup)
                return &*binding;
        }
        // no ordinary window is bound, which the caller reports as no capture target (§10.3)
        return nullptr;
    }

    const HostBinding* HostBindings::newest_popup() const {
        // the stack is walked back for the newest popup, which is the transient the user just opened (§5.2)
        for (auto binding = m_bindings.rbegin(); binding != m_bindings.rend(); ++binding) {
            // a popup surface is what the dedicated capture reads (§10.3)
            if (binding->popup)
                return &*binding;
        }
        // no popup is bound, which the caller reports as no capture target (§10.3)
        return nullptr;
    }

    const HostBinding* HostBindings::active_tree() const {
        // the stack is walked back, because a hand drawn window observes automation without carrying a tree (§6.1)
        for (auto binding = m_bindings.rbegin(); binding != m_bindings.rend(); ++binding) {
            // the newest window that carries a semantic tree is the one a semantic walk reads (§10.3)
            if (!binding->semantic_tree)
                continue;
            // a hidden window has left the screen, so a client drives the newest visible tree again (§5.1, §10.3)
            if (!binding->visible)
                continue;
            // the first visible semantic tree is the one a client drives (§10.3)
            return &*binding;
        }
        // no window carries a tree, which the caller reports as an empty one (§10.3)
        return nullptr;
    }
} // namespace albor::automation
