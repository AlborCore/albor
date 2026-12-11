#include "albor/accessibility/accessibility_session.h"

#include <utility>

namespace albor::accessibility
{
    AccessibilitySession::AccessibilitySession() :
        m_adapter(create_adapter()) {}

    AccessibilitySession::AccessibilitySession(std::unique_ptr<AccessibilityAdapter> adapter) :
        m_adapter(std::move(adapter)) {}

    AccessibilitySession::~AccessibilitySession() {
        // the bridge lets go before the windows it published into die, which is the detach contract (§5.2, §10.2)
        detach();
    }

    bool AccessibilitySession::available() const {
        // a platform with no bridge has no adapter to drive (§10.2)
        return m_adapter != nullptr;
    }

    AccessibilityAdapter* AccessibilitySession::adapter() const {
        // the bridge is borrowed for the session's lifetime, which is how a suite reads the native publication (§10.2)
        return m_adapter.get();
    }

    void AccessibilitySession::attach_main(NativeWindowHandle window, const SemanticTree& tree) {
        // a session without a bridge publishes nothing, which a platform without accessibility expects (§10.2)
        if (!m_adapter)
            return;
        // the main window is the fallback a later popup returns to, so its handle is kept (§10.2)
        m_main = window;
        // the main window is now the publication target, which a popup may replace temporarily (§10.2)
        m_main_attached = true;
        // the publication is main scoped, so no popup is attached (§10.2)
        m_popup_attached = false;
        // the bridge attaches to the main window, which is where assistive technology enters (§10.2)
        m_adapter->attach_window(window);
        // the main tree is the first publication (§10.2)
        m_adapter->publish(tree);
    }

    void AccessibilitySession::attach_popup(NativeWindowHandle popup, const SemanticTree& tree) {
        // a session without a bridge publishes nothing (§10.2)
        if (!m_adapter)
            return;
        // a window scoped bridge moves to the popup, while an application scoped bridge keeps its one bus (§10.2)
        if (!m_adapter->application_scoped())
            m_adapter->attach_window(popup);
        // the current publication is the popup, which detach_popup consumes (§10.2)
        m_popup_attached = true;
        // the popup tree is what assistive technology reads while the menu is open (§10.2)
        m_adapter->publish(tree);
    }

    void AccessibilitySession::detach_popup(const SemanticTree& main_tree) {
        // a popup that was never attached has no publication to restore (§10.2)
        if (!m_adapter || !m_popup_attached)
            return;
        // the popup leaves the publication, so a repeated detach is a no operation (§10.2)
        m_popup_attached = false;
        // a window scoped bridge returns to the main window, while an application scoped bridge keeps its bus (§10.2)
        if (!m_adapter->application_scoped() && m_main_attached)
            m_adapter->attach_window(m_main);
        // a named main window receives its tree again, which is the fallback publication (§10.2)
        if (m_main_attached) {
            m_adapter->publish(main_tree);
            return;
        }
        // a popup opened before any main window leaves nothing to publish, so the bridge detaches (§10.2)
        detach();
    }

    void AccessibilitySession::detach() {
        // a session without a bridge has nothing to detach (§10.2)
        if (m_adapter)
            m_adapter->detach_window();
        // the main handle and both attachment facts reset, so a later attach starts clean (§10.2)
        m_main = NativeWindowHandle{};
        // a detached session has no main window (§10.2)
        m_main_attached = false;
        // a detached session has no popup (§10.2)
        m_popup_attached = false;
    }

    std::size_t AccessibilitySession::published_node_count() const {
        // a session without a bridge published nothing (§10.2)
        if (!m_adapter)
            return 0;
        // the bridge reports how many nodes its last publication held (§10.2)
        return m_adapter->published_node_count();
    }
} // namespace albor::accessibility
