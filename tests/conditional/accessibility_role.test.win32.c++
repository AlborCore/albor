// the win32 half of the accessibility bridge: a role is reachable once it hands its tree to ui automation (§10.2, AD-16)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
// clang-format off
#include <windows.h>
#include <oleauto.h>
#include <UIAutomationClient.h>
#include <UIAutomationCore.h>
#include <UIAutomationCoreApi.h>
#include <wrl/client.h>
// clang-format on

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "accessibility_corpus.h"

#include "albor/accessibility/accessibility_adapter.h"
#include "albor/accessibility/accessibility_platform.win32.h"
#include "albor/accessibility/accessibility_session.h"
#include "albor/runtime/binding_engine.h"
#include "albor/semantics/semantic_provider.h"
#include "albor/ui/semantic_tree_builder.h"
#include "tools/alloc-probe/alloc_probe.h"

using namespace albor;

namespace
{
    // a viewport with one child, which is the smallest tree a reader can walk into (§10.1)
    class ViewportProvider final : public SemanticProvider
    {
    public:
        SemanticNode semantic_node() const override {
            // the node carries the role and name this provider publishes, which the bridge maps one for one (§10.1)
            SemanticNode node{m_role};
            // the name is what a reader speaks, so it belongs on the node (§10.1)
            node.set_name(m_name);
            // the description is the hover text a reader announces beside the name (§8.3, §10.1)
            node.set_description(m_description);
            return node;
        }

        std::size_t semantic_child_count() const override {
            // only the viewport holds a child, because a label is a leaf (§10.1)
            return m_role == SemanticRole::ScrollView ? 1U : 0U;
        }

        std::unique_ptr<SemanticProvider> semantic_child(std::size_t index) const override {
            // the single child is a label, so the viewport has a hierarchy to announce (§10.2)
            if (index != 0)
                return nullptr;
            auto label = std::make_unique<ViewportProvider>();
            // the child is static text, which is what a row inside a viewport is (§10.1)
            label->m_role = SemanticRole::Label;
            // the child carries a name, which a reader speaks (§10.1)
            label->m_name = "first row";
            return label;
        }

        // the role this provider publishes, which the child overrides to be something else (§10.1)
        SemanticRole m_role = SemanticRole::ScrollView;

        // the name this provider publishes, which a reader speaks (§10.1)
        std::string m_name = "Log";

        // the description this provider publishes, which a reader announces beside the name (§10.1)
        std::string m_description;
    };

    // a window the bridge publishes into, which the suite owns and releases (§5.2)
    class WindowFixture
    {
    public:
        WindowFixture() {
            // the window class is registered once per process, while a second registration is refused harmlessly (§5.3)
            WNDCLASSEXW window_class{};
            window_class.cbSize = sizeof(window_class);
            window_class.lpfnWndProc = DefWindowProcW;
            window_class.hInstance = GetModuleHandleW(nullptr);
            window_class.lpszClassName = L"AlborAccessibilityTestWindow";
            RegisterClassExW(&window_class);
            // the window is hidden, because the provider is reached through messages rather than the screen (§10.2)
            m_window = CreateWindowExW(0, L"AlborAccessibilityTestWindow", L"Accessibility", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, window_class.hInstance, nullptr);
            // the bridge is built for this platform, which is the one this suite exercises (§10.2)
            m_adapter = accessibility::create_adapter();
            // a bridge that was not built has nothing to attach, which the tests assert first (§10.2)
            if (m_window != nullptr && m_adapter != nullptr)
                m_adapter->attach_window(NativeWindowHandle::from_object(reinterpret_cast<const void*>(m_window)));
        }

        ~WindowFixture() {
            // the bridge lets go before the window dies, so a reader never sees released elements (§10.2)
            if (m_adapter != nullptr)
                m_adapter->detach_window();
            // the window is destroyed last, because the bridge released the subclass above (§5.2)
            if (m_window != nullptr)
                DestroyWindow(m_window);
        }

        // the window under test, which the suite reads the announced tree from (§10.2)
        [[nodiscard]] HWND window() const { return m_window; }

        // the bridge under test, which is what the suite publishes into (§10.2)
        [[nodiscard]] accessibility::AccessibilityAdapter& adapter() const { return *m_adapter; }

        // the fragment root the bridge exposes, which is the element ui automation receives (§10.2)
        [[nodiscard]] Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_fragment() const {
            // the root is the fragment root the bridge owns, which is queried for the fragment interface (§10.2)
            Microsoft::WRL::ComPtr<IRawElementProviderFragmentRoot> root(accessibility::platform::fragment_root_for(*m_adapter));
            Microsoft::WRL::ComPtr<IRawElementProviderFragment> fragment;
            if (root != nullptr)
                root.As(&fragment);
            return fragment;
        }

        // the simple interface of a fragment, which is where properties and patterns are read (§10.2)
        [[nodiscard]] static Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple_of(IRawElementProviderFragment* fragment) {
            // the fragment is queried for its simple interface, because the two interfaces are independent (§10.2)
            Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple;
            if (fragment != nullptr)
                fragment->QueryInterface(IID_PPV_ARGS(simple.GetAddressOf()));
            return simple;
        }

    private:
        // the window the bridge publishes into, which the suite owns (§5.2)
        HWND m_window = nullptr;

        // the bridge under test, which is what the suite publishes into (§10.2)
        std::unique_ptr<accessibility::AccessibilityAdapter> m_adapter;
    };
} // namespace

TEST(Win32AccessibilityRole, TheAnnouncedRootCarriesTheSemanticRole) {
    // arrange a tree whose root is a viewport, which is the node whose role is at issue (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.build_from(ViewportProvider());
    // act
    fixture.adapter().publish(tree);
    // assert the window answers the ui automation request, which is what makes the tree reachable (§10.2)
    EXPECT_NE(SendMessageW(fixture.window(), WM_GETOBJECT, 0, UiaRootObjectId), 0);
    // assert the window announces exactly the published root, because that is what makes it reachable (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    // assert a viewport announces as the pane assistive technology scrolls, which is the win32 control type for it (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_PaneControlTypeId);
    VariantClear(&control_type);
}

TEST(Win32AccessibilityRole, TheAnnouncedRootCarriesItsDescriptionAsHelpText) {
    // arrange a root whose description is the hover text a tooltip supplies (§8.3, §10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    ViewportProvider provider;
    provider.m_name = "Save";
    provider.m_description = "Saves the current document";
    SemanticTree tree;
    tree.build_from(provider);
    // act
    fixture.adapter().publish(tree);
    // assert the root announces the description as its help text, which a reader speaks beside the name (§10.1, §10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT help{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_HelpTextPropertyId, &help));
    ASSERT_EQ(help.vt, VT_BSTR);
    EXPECT_STREQ(help.bstrVal, L"Saves the current document");
    VariantClear(&help);
}

TEST(Win32AccessibilityRole, TheAnnouncedTreeCarriesEveryChild) {
    // arrange
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.build_from(ViewportProvider());
    // act
    fixture.adapter().publish(tree);
    // assert the root's children are announced, which is the hierarchy a reader walks (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> viewport;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, viewport.GetAddressOf()));
    ASSERT_NE(viewport.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> child;
    ASSERT_HRESULT_SUCCEEDED(viewport->Navigate(NavigateDirection_FirstChild, child.GetAddressOf()));
    ASSERT_NE(child.Get(), nullptr);
    // assert the child announces as static text and under its own name, which is what the node carries (§10.1)
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(child.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_TextControlTypeId);
    VariantClear(&control_type);
    VARIANT name{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_NamePropertyId, &name));
    ASSERT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"first row");
    VariantClear(&name);
}

TEST(Win32AccessibilityRole, TheWindowCarriesNothingBeforeAnythingIsPublished) {
    // arrange a bridge attached to a window that has published nothing (§10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    // act
    fixture.adapter().publish(SemanticTree{});
    // assert the window answers the request but announces no child, because there is no tree to reach (§10.2)
    EXPECT_NE(SendMessageW(fixture.window(), WM_GETOBJECT, 0, UiaRootObjectId), 0);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> child;
    EXPECT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, child.GetAddressOf()));
    EXPECT_EQ(child.Get(), nullptr);
}

TEST(Win32AccessibilityRole, ADetachedBridgeTakesItsTreeOutOfTheWindow) {
    // arrange
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.build_from(ViewportProvider());
    fixture.adapter().publish(tree);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    // act
    fixture.adapter().detach_window();
    // assert the window announces nothing, because a reader must not see a dead tree (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> child;
    EXPECT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, child.GetAddressOf()));
    EXPECT_EQ(child.Get(), nullptr);
}

TEST(Win32AccessibilityRole, ATextFieldAnnouncesItsValue) {
    // arrange a tree whose root is an editable field carrying text (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    // the node needs the identity the tree walk keeps, and the text a reader would edit (§10.1)
    SemanticNode* field = tree.mutable_at(0);
    field->set_value("Albor");
    // act
    fixture.adapter().publish(tree);
    // assert the window announces the field, whose value is what assistive technology edits (§10.1, §10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_EditControlTypeId);
    VariantClear(&control_type);
    // assert the value reaches the element rather than only the tree it was published from (§10.2)
    VARIANT value{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ValueValuePropertyId, &value));
    ASSERT_EQ(value.vt, VT_BSTR);
    EXPECT_STREQ(value.bstrVal, L"Albor");
    VariantClear(&value);
}

TEST(Win32AccessibilityRole, ACheckboxStillAnnouncesItsCheckStateAsItsToggleState) {
    // arrange a tree whose root is a checkable node, whose toggle state a reader announces (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Checkbox});
    tree.mutable_at(0)->set_check(CheckState::Checked);
    // act
    fixture.adapter().publish(tree);
    // assert the check state is still announced, which the toggle pattern carries on win32 (§10.1, §10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_TogglePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IToggleProvider> toggle;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&toggle));
    Microsoft::WRL::ComPtr<IToggleProvider> direct;
    ASSERT_HRESULT_SUCCEEDED(simple->QueryInterface(IID_PPV_ARGS(direct.GetAddressOf())));
    EXPECT_NE(direct.Get(), nullptr);
    ToggleState state = ToggleState_Off;
    ASSERT_HRESULT_SUCCEEDED(toggle->get_ToggleState(&state));
    EXPECT_EQ(state, ToggleState_On);
}

TEST(Win32AccessibilityRole, ACheckboxPatternRunsThePortableToggleAction) {
    // arrange a checkable node with the toggle action the portable table declares (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Checkbox});
    std::size_t toggles = 0;
    (void)tree.mutable_at(0)->add_action("toggle", [&toggles] { toggles++; });
    // act
    fixture.adapter().publish(tree);
    // assert the toggle pattern is offered and runs the action the node registered (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_TogglePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IToggleProvider> toggle;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&toggle));
    ASSERT_HRESULT_SUCCEEDED(toggle->Toggle());
    EXPECT_EQ(toggles, 1u);
}

TEST(Win32AccessibilityRole, ASliderExposesTheRangeItsNodePublished) {
    // arrange a slider with a bounded value and a write that records the clamped target (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Slider});
    double written = 0.0;
    tree.mutable_at(0)->set_range(SemanticRange{.value = 2.5, .minimum = 0.0, .maximum = 10.0, .step = 0.5}, [&written](double value) { written = value; });
    // act
    fixture.adapter().publish(tree);
    // assert the range pattern is offered for the role the table names as incrementable (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_RangeValuePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRangeValueProvider> range;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&range));
    // assert the current value, bounds and step reach ui automation unchanged (§10.2)
    double value = 0.0;
    double minimum = 0.0;
    double maximum = 0.0;
    double step = 0.0;
    ASSERT_HRESULT_SUCCEEDED(range->get_Value(&value));
    ASSERT_HRESULT_SUCCEEDED(range->get_Minimum(&minimum));
    ASSERT_HRESULT_SUCCEEDED(range->get_Maximum(&maximum));
    ASSERT_HRESULT_SUCCEEDED(range->get_SmallChange(&step));
    EXPECT_DOUBLE_EQ(value, 2.5);
    EXPECT_DOUBLE_EQ(minimum, 0.0);
    EXPECT_DOUBLE_EQ(maximum, 10.0);
    EXPECT_DOUBLE_EQ(step, 0.5);
    // act a reader writes a new value through the pattern (§10.2)
    ASSERT_HRESULT_SUCCEEDED(range->SetValue(7.5));
    // assert the node's write ran, which is how a screen reader moves a slider (§10.1)
    EXPECT_DOUBLE_EQ(written, 7.5);
}

TEST(Win32AccessibilityRole, ADisabledSliderReportsItsRangeReadOnly) {
    // arrange a disabled slider with a published range and a write that must not run (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Slider});
    double written = 0.0;
    tree.mutable_at(0)->set_range(SemanticRange{.value = 2.5, .minimum = 0.0, .maximum = 10.0, .step = 0.5}, [&written](double value) { written = value; });
    tree.mutable_at(0)->set_disabled(true);
    // act
    fixture.adapter().publish(tree);
    // assert the range pattern is offered and reports the disabled control as read only (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_RangeValuePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRangeValueProvider> range;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&range));
    BOOL read_only = FALSE;
    ASSERT_HRESULT_SUCCEEDED(range->get_IsReadOnly(&read_only));
    EXPECT_EQ(read_only, TRUE);
    // act assert the write is refused and no callback runs (§10.2)
    EXPECT_EQ(range->SetValue(4.0), UIA_E_ELEMENTNOTAVAILABLE);
    EXPECT_DOUBLE_EQ(written, 0.0);
}

TEST(Win32AccessibilityRole, ATextFieldAcceptsAValueWrite) {
    // arrange a field whose published write records the text a reader sets (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    std::string written;
    tree.mutable_at(0)->set_value("before");
    tree.mutable_at(0)->set_value_action([&written](std::string_view text, SemanticValueState& state) {
        written = std::string(text);
        state.value = written;
        return true;
    });
    // act
    fixture.adapter().publish(tree);
    // assert the value pattern is offered and reports the field writable (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_ValuePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IValueProvider> value;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&value));
    BOOL read_only = TRUE;
    ASSERT_HRESULT_SUCCEEDED(value->get_IsReadOnly(&read_only));
    EXPECT_EQ(read_only, FALSE);
    // act
    ASSERT_HRESULT_SUCCEEDED(value->SetValue(L"after"));
    // assert the write reached the control, which is the real edit path (§10.2)
    EXPECT_EQ(written, "after");
}

TEST(Win32AccessibilityRole, AReadOnlyTextFieldRefusesAValueWrite) {
    // arrange a read only field whose write would run if the state allowed it (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::TextField});
    tree.mutable_at(0)->set_value("before");
    tree.mutable_at(0)->set_read_only(true);
    bool ran = false;
    tree.mutable_at(0)->set_value_action([&ran](std::string_view, SemanticValueState&) {
        ran = true;
        return true;
    });
    // act
    fixture.adapter().publish(tree);
    // assert the pattern reports the field read only and refuses the write (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_ValuePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IValueProvider> value;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&value));
    BOOL read_only = FALSE;
    ASSERT_HRESULT_SUCCEEDED(value->get_IsReadOnly(&read_only));
    EXPECT_EQ(read_only, TRUE);
    EXPECT_EQ(value->SetValue(L"after"), UIA_E_ELEMENTNOTAVAILABLE);
    EXPECT_FALSE(ran);
}

TEST(Win32AccessibilityRole, AComboBoxExposesExpandAndCollapse) {
    // arrange a combo box with the two popup actions the portable table names (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::ComboBox});
    bool expanded = false;
    (void)tree.mutable_at(0)->add_action("expand", [&expanded] { expanded = true; });
    (void)tree.mutable_at(0)->add_action("collapse", [&expanded] { expanded = false; });
    // act
    fixture.adapter().publish(tree);
    // assert the expand collapse pattern is offered and drives the actions the node registered (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_ExpandCollapsePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IExpandCollapseProvider> popup;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&popup));
    Microsoft::WRL::ComPtr<IExpandCollapseProvider> direct;
    ASSERT_HRESULT_SUCCEEDED(simple->QueryInterface(IID_PPV_ARGS(direct.GetAddressOf())));
    EXPECT_NE(direct.Get(), nullptr);
    ASSERT_HRESULT_SUCCEEDED(popup->Expand());
    EXPECT_TRUE(expanded);
    ASSERT_HRESULT_SUCCEEDED(popup->Collapse());
    EXPECT_FALSE(expanded);
}

TEST(Win32AccessibilityRole, ASubmenuRowExposesExpandAndCollapse) {
    // arrange an expanded submenu row, which ui automation opens and closes through the pattern (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    const std::size_t row = tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(row)->set_name("More");
    tree.mutable_at(row)->set_expanded(true);
    bool expanded = true;
    (void)tree.mutable_at(row)->add_action("expand", [&expanded] { expanded = true; });
    (void)tree.mutable_at(row)->add_action("collapse", [&expanded] { expanded = false; });
    // act
    fixture.adapter().publish(tree);
    // assert the row offers the pattern and reports the expanded state it published (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_ExpandCollapsePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IExpandCollapseProvider> popup;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&popup));
    Microsoft::WRL::ComPtr<IExpandCollapseProvider> direct;
    ASSERT_HRESULT_SUCCEEDED(simple->QueryInterface(IID_PPV_ARGS(direct.GetAddressOf())));
    EXPECT_NE(direct.Get(), nullptr);
    ExpandCollapseState state = ExpandCollapseState_LeafNode;
    ASSERT_HRESULT_SUCCEEDED(popup->get_ExpandCollapseState(&state));
    EXPECT_EQ(state, ExpandCollapseState_Expanded);
    // act the reader collapses the branch (§10.2)
    ASSERT_HRESULT_SUCCEEDED(popup->Collapse());
    // assert the action the row registered ran (§10.1)
    EXPECT_FALSE(expanded);
}

TEST(Win32AccessibilityRole, AMarkedMenuRowExposesItsToggleState) {
    // arrange a checked menu row, which ui automation announces through the toggle property (§10.1, §10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    const std::size_t row = tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(row)->set_name("Grid");
    tree.mutable_at(row)->set_value("Ctrl+G");
    tree.mutable_at(row)->set_check(CheckState::Checked);
    bool toggled = false;
    (void)tree.mutable_at(row)->add_action("toggle", [&toggled] { toggled = true; });
    // act
    fixture.adapter().publish(tree);
    // assert the row offers the toggle pattern and reports the checked state (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_TogglePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IToggleProvider> toggle;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&toggle));
    Microsoft::WRL::ComPtr<IToggleProvider> direct;
    ASSERT_HRESULT_SUCCEEDED(simple->QueryInterface(IID_PPV_ARGS(direct.GetAddressOf())));
    EXPECT_NE(direct.Get(), nullptr);
    ToggleState state = ToggleState_Indeterminate;
    ASSERT_HRESULT_SUCCEEDED(toggle->get_ToggleState(&state));
    EXPECT_EQ(state, ToggleState_On);
    // assert the accelerator stays the key a reader hears beside the marked state (§10.2, §18.5)
    VARIANT accelerator{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_AcceleratorKeyPropertyId, &accelerator));
    ASSERT_EQ(accelerator.vt, VT_BSTR);
    EXPECT_STREQ(accelerator.bstrVal, L"Ctrl+G");
    VariantClear(&accelerator);
    // act
    ASSERT_HRESULT_SUCCEEDED(toggle->Toggle());
    // assert the action the row registered ran (§10.1)
    EXPECT_TRUE(toggled);
}

TEST(Win32AccessibilityRole, APlainMenuRowAdvertisesNoToggleOrExpansion) {
    // arrange a plain leaf menu row, which has neither a mark nor a branch (§10.1, §18.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(0)->set_name("Copy");
    // act
    fixture.adapter().publish(tree);
    // assert the provider refuses both patterns through the com interface query (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IToggleProvider> toggle;
    EXPECT_EQ(simple->QueryInterface(IID_PPV_ARGS(toggle.GetAddressOf())), E_NOINTERFACE);
    Microsoft::WRL::ComPtr<IExpandCollapseProvider> expand;
    EXPECT_EQ(simple->QueryInterface(IID_PPV_ARGS(expand.GetAddressOf())), E_NOINTERFACE);
}

TEST(Win32AccessibilityRole, AListAnnouncesAsAList) {
    // arrange a tree whose root is a list, which is the role at issue (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::List});
    // act
    fixture.adapter().publish(tree);
    // assert the list announces as the list role, which is the container assistive technology navigates rows in (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_ListControlTypeId);
    VariantClear(&control_type);
}

TEST(Win32AccessibilityRole, ATabViewAnnouncesItsTabsAndTheirSelection) {
    // arrange a tab group with two pages, the second selected (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    std::size_t tabs = tree.add(SemanticNode{SemanticRole::TabView});
    std::size_t first = tree.add(SemanticNode{SemanticRole::TabItem}, tabs);
    std::size_t second = tree.add(SemanticNode{SemanticRole::TabItem}, tabs);
    tree.mutable_at(first)->set_name("One");
    tree.mutable_at(second)->set_name("Two");
    tree.mutable_at(second)->set_selected(true);
    // the first page records the activate action, which the selection pattern presses (§10.1)
    bool activated = false;
    (void)tree.mutable_at(first)->add_action("activate", [&activated] { activated = true; });
    // act
    fixture.adapter().publish(tree);
    // assert the group announces as a tab control, which is the container a reader navigates pages in (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_tabs;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_tabs.GetAddressOf()));
    ASSERT_NE(announced_tabs.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> group = WindowFixture::simple_of(announced_tabs.Get());
    ASSERT_NE(group.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(group->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_TabControlTypeId);
    VariantClear(&control_type);
    // assert the first page announces as a tab item and exposes the selection item pattern (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_first;
    ASSERT_HRESULT_SUCCEEDED(announced_tabs->Navigate(NavigateDirection_FirstChild, announced_first.GetAddressOf()));
    ASSERT_NE(announced_first.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> first_simple = WindowFixture::simple_of(announced_first.Get());
    ASSERT_NE(first_simple.Get(), nullptr);
    ASSERT_HRESULT_SUCCEEDED(first_simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_TabItemControlTypeId);
    VariantClear(&control_type);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(first_simple->GetPatternProvider(UIA_SelectionItemPatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionItemProvider> selection;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&selection));
    BOOL selected = TRUE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_IsSelected(&selected));
    EXPECT_FALSE(selected);
    // act the first page is selected through the pattern (§10.2)
    ASSERT_HRESULT_SUCCEEDED(selection->Select());
    // assert the page's activate action ran, because a tab selection is an activation (§10.1)
    EXPECT_TRUE(activated);
    // assert a tab item cannot be removed from the single selection, which the pattern reports success for (§10.2)
    EXPECT_HRESULT_SUCCEEDED(selection->RemoveFromSelection());
}

TEST(Win32AccessibilityRole, ASelectedRowAnnouncesItsSelectedState) {
    // arrange a list whose single row is the chosen one (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    std::size_t list = tree.add(SemanticNode{SemanticRole::List});
    std::size_t row = tree.add(SemanticNode{SemanticRole::ListItem}, list);
    tree.mutable_at(row)->set_selected(true);
    // act
    fixture.adapter().publish(tree);
    // assert the chosen row announces itself selected, which is the state a reader speaks (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_list;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_list.GetAddressOf()));
    ASSERT_NE(announced_list.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_row;
    ASSERT_HRESULT_SUCCEEDED(announced_list->Navigate(NavigateDirection_FirstChild, announced_row.GetAddressOf()));
    ASSERT_NE(announced_row.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced_row.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_SelectionItemPatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionItemProvider> selection;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&selection));
    BOOL selected = FALSE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_IsSelected(&selected));
    EXPECT_TRUE(selected);
}

TEST(Win32AccessibilityRole, AnUnchosenRowDoesNotAnnounceSelection) {
    // arrange a list whose single row is not the chosen one (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    std::size_t list = tree.add(SemanticNode{SemanticRole::List});
    tree.add(SemanticNode{SemanticRole::ListItem}, list);
    // act
    fixture.adapter().publish(tree);
    // assert an unselected row announces no selection, because the state defaults quiet (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_list;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_list.GetAddressOf()));
    ASSERT_NE(announced_list.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_row;
    ASSERT_HRESULT_SUCCEEDED(announced_list->Navigate(NavigateDirection_FirstChild, announced_row.GetAddressOf()));
    ASSERT_NE(announced_row.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced_row.Get());
    ASSERT_NE(simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_SelectionItemPatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionItemProvider> selection;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&selection));
    BOOL selected = TRUE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_IsSelected(&selected));
    EXPECT_FALSE(selected);
}

TEST(Win32AccessibilityRole, APlainLabelAnnouncesNoValue) {
    // arrange a tree whose root carries no value of any kind (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Label});
    // act
    fixture.adapter().publish(tree);
    // assert a role with nothing to report announces nothing rather than an empty string (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT value{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ValueValuePropertyId, &value));
    EXPECT_EQ(value.vt, VT_EMPTY);
    VariantClear(&value);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_ValuePatternId, pattern.GetAddressOf()));
    EXPECT_EQ(pattern.Get(), nullptr);
}

TEST(Win32AccessibilityRole, AUiaClientSeesThePublishedRoot) {
    // arrange a published viewport, which a ui automation client should reach through the window handle (§10.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.build_from(ViewportProvider());
    fixture.adapter().publish(tree);
    // the window is shown off screen, because the client walks a window the desktop has composed (§10.2)
    ShowWindow(fixture.window(), SW_SHOWNOACTIVATE);
    // the client is initialized on the test thread, because the ui automation client object is a com object (§10.2)
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ASSERT_TRUE(SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE);
    // the client lives in a scope, so its com objects release before the apartment closes (§10.2)
    {
        Microsoft::WRL::ComPtr<IUIAutomation> automation;
        ASSERT_HRESULT_SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)));
        Microsoft::WRL::ComPtr<IUIAutomationElement> window;
        ASSERT_HRESULT_SUCCEEDED(automation->ElementFromHandle(fixture.window(), &window));
        // the client searches for the pane the root announces, which the window frame sits beside (§10.2)
        VARIANT pane{};
        VariantInit(&pane);
        pane.vt = VT_I4;
        pane.lVal = UIA_PaneControlTypeId;
        Microsoft::WRL::ComPtr<IUIAutomationCondition> condition;
        ASSERT_HRESULT_SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, pane, &condition));
        VariantClear(&pane);
        // act the client walks into the window, which is where the published root is announced (§10.2)
        Microsoft::WRL::ComPtr<IUIAutomationElement> child;
        ASSERT_HRESULT_SUCCEEDED(window->FindFirst(TreeScope_Descendants, condition.Get(), &child));
        ASSERT_NE(child.Get(), nullptr);
        CONTROLTYPEID control_type = 0;
        ASSERT_HRESULT_SUCCEEDED(child->get_CurrentControlType(&control_type));
        EXPECT_EQ(control_type, UIA_PaneControlTypeId);
    }
    // the published tree is taken out before the apartment closes, because the provider map is com backed (§10.2)
    fixture.adapter().detach_window();
    if (SUCCEEDED(initialized))
        CoUninitialize();
}

TEST(Win32AccessibilityRole, ARadioGroupAnnouncesItsChoicesAndSelection) {
    // arrange a radio group with two choices, the second selected (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    std::size_t group = tree.add(SemanticNode{SemanticRole::RadioGroup});
    std::size_t first = tree.add(SemanticNode{SemanticRole::RadioButton}, group);
    std::size_t second = tree.add(SemanticNode{SemanticRole::RadioButton}, group);
    tree.mutable_at(first)->set_name("One");
    tree.mutable_at(second)->set_name("Two");
    tree.mutable_at(second)->set_selected(true);
    // the first choice records the activate action, which the selection pattern presses (§10.1)
    bool activated = false;
    (void)tree.mutable_at(first)->add_action("activate", [&activated] { activated = true; });
    // act
    fixture.adapter().publish(tree);
    // assert the group announces as a group, which is the container a reader navigates choices in (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_group;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_group.GetAddressOf()));
    ASSERT_NE(announced_group.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> group_simple = WindowFixture::simple_of(announced_group.Get());
    ASSERT_NE(group_simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(group_simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_GroupControlTypeId);
    VariantClear(&control_type);
    // assert the choices announce as radio buttons and expose the selection item pattern (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_first;
    ASSERT_HRESULT_SUCCEEDED(announced_group->Navigate(NavigateDirection_FirstChild, announced_first.GetAddressOf()));
    ASSERT_NE(announced_first.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> first_simple = WindowFixture::simple_of(announced_first.Get());
    ASSERT_NE(first_simple.Get(), nullptr);
    ASSERT_HRESULT_SUCCEEDED(first_simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_RadioButtonControlTypeId);
    VariantClear(&control_type);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(first_simple->GetPatternProvider(UIA_SelectionItemPatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionItemProvider> selection;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&selection));
    BOOL selected = TRUE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_IsSelected(&selected));
    EXPECT_FALSE(selected);
    // act the first choice is selected through the pattern (§10.2)
    ASSERT_HRESULT_SUCCEEDED(selection->Select());
    // assert the choice's activate action ran, because a radio selection is an activation (§10.1)
    EXPECT_TRUE(activated);
    // assert a radio choice cannot be removed from the single selection, which the pattern reports success for (§10.2)
    EXPECT_HRESULT_SUCCEEDED(selection->RemoveFromSelection());
}

TEST(Win32AccessibilityRole, ANumericStepperAnnouncesItsValue) {
    // arrange a stepper carrying a number and a range, which a reader steps through (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::NumericStepper});
    tree.mutable_at(0)->set_name("Effort");
    tree.mutable_at(0)->set_value("3.5");
    tree.mutable_at(0)->set_range(SemanticRange{.value = 3.5, .minimum = 0.0, .maximum = 10.0, .step = 0.5}, [](double) {});
    // act
    fixture.adapter().publish(tree);
    // assert the stepper announces as a spinner, which is the control type a reader steps in (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_SpinnerControlTypeId);
    VariantClear(&control_type);
    // assert the number reaches the range value property, because the stepper exposes a bounded value (§10.2)
    VARIANT value{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_RangeValueValuePropertyId, &value));
    ASSERT_EQ(value.vt, VT_R8);
    EXPECT_DOUBLE_EQ(value.dblVal, 3.5);
    VariantClear(&value);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(simple->GetPatternProvider(UIA_RangeValuePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRangeValueProvider> provider;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&provider));
    double read_value = 0.0;
    ASSERT_HRESULT_SUCCEEDED(provider->get_Value(&read_value));
    EXPECT_DOUBLE_EQ(read_value, 3.5);
}

TEST(Win32AccessibilityRole, AMenuItemAnnouncesItsControlType) {
    // arrange a menu row with an author id and a name, which is what a reader selects (§10.1, §18.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(0)->set_explicit_id("menu_save");
    tree.mutable_at(0)->set_name("Save");
    // act
    fixture.adapter().publish(tree);
    // assert the row announces the menu item control type rather than a generic custom element (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_MenuItemControlTypeId);
    VariantClear(&control_type);
    // assert the name is the row's label, which a reader announces (§10.1)
    VARIANT name{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_NamePropertyId, &name));
    ASSERT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"Save");
    VariantClear(&name);
}

TEST(Win32AccessibilityRole, AMenuAnnouncesItsControlTypeAndRows) {
    // arrange a menu with one row, which is the hierarchy a reader enters (§10.1, §18.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    const std::size_t menu = tree.add(SemanticNode{SemanticRole::Menu});
    tree.mutable_at(menu)->set_name("File");
    const std::size_t row = tree.add(SemanticNode{SemanticRole::MenuItem}, menu);
    tree.mutable_at(row)->set_name("Save");
    tree.mutable_at(row)->set_value("Ctrl+S");
    bool activated = false;
    (void)tree.mutable_at(row)->add_action("activate", [&activated] { activated = true; });
    // act
    fixture.adapter().publish(tree);
    // assert the menu announces the menu control type, which is what a reader opens (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_menu;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_menu.GetAddressOf()));
    ASSERT_NE(announced_menu.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> menu_simple = WindowFixture::simple_of(announced_menu.Get());
    ASSERT_NE(menu_simple.Get(), nullptr);
    VARIANT menu_type{};
    ASSERT_HRESULT_SUCCEEDED(menu_simple->GetPropertyValue(UIA_ControlTypePropertyId, &menu_type));
    ASSERT_EQ(menu_type.vt, VT_I4);
    EXPECT_EQ(menu_type.lVal, UIA_MenuControlTypeId);
    VariantClear(&menu_type);
    // assert the row is reachable under the menu with its accelerator (§10.2, §18.5)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_row;
    ASSERT_HRESULT_SUCCEEDED(announced_menu->Navigate(NavigateDirection_FirstChild, announced_row.GetAddressOf()));
    ASSERT_NE(announced_row.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> row_simple = WindowFixture::simple_of(announced_row.Get());
    ASSERT_NE(row_simple.Get(), nullptr);
    VARIANT row_type{};
    ASSERT_HRESULT_SUCCEEDED(row_simple->GetPropertyValue(UIA_ControlTypePropertyId, &row_type));
    ASSERT_EQ(row_type.vt, VT_I4);
    EXPECT_EQ(row_type.lVal, UIA_MenuItemControlTypeId);
    VariantClear(&row_type);
    VARIANT name{};
    ASSERT_HRESULT_SUCCEEDED(row_simple->GetPropertyValue(UIA_NamePropertyId, &name));
    ASSERT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"Save");
    VariantClear(&name);
    VARIANT accelerator{};
    ASSERT_HRESULT_SUCCEEDED(row_simple->GetPropertyValue(UIA_AcceleratorKeyPropertyId, &accelerator));
    ASSERT_EQ(accelerator.vt, VT_BSTR);
    EXPECT_STREQ(accelerator.bstrVal, L"Ctrl+S");
    VariantClear(&accelerator);
    // act the row is invoked through the bridge, which is the activation a reader performs (§10.2)
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(row_simple->GetPatternProvider(UIA_InvokePatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<IInvokeProvider> invoke;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&invoke));
    ASSERT_HRESULT_SUCCEEDED(invoke->Invoke());
    // assert the semantic action ran, which is the command a pointer would run (§10.1, §18.3)
    EXPECT_TRUE(activated);
}

TEST(Win32AccessibilityRole, ADisabledMenuRowAnnouncesItsDisabledState) {
    // arrange a disabled menu row, which a reader must announce as unavailable (§10.1, §18.2)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::MenuItem});
    tree.mutable_at(0)->set_name("Save");
    tree.mutable_at(0)->set_disabled(true);
    // act
    fixture.adapter().publish(tree);
    // assert the row is reachable but reports the disabled state (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT enabled{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_IsEnabledPropertyId, &enabled));
    ASSERT_EQ(enabled.vt, VT_BOOL);
    EXPECT_EQ(enabled.boolVal, VARIANT_FALSE);
    VariantClear(&enabled);
}

TEST(Win32AccessibilityRole, AMenuBarAnnouncesItsControlType) {
    // arrange a menu bar, which is the strip a shell puts across the top (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::MenuBar});
    tree.mutable_at(0)->set_name("Main bar");
    // act
    fixture.adapter().publish(tree);
    // assert the strip announces the menu bar control type (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_MenuBarControlTypeId);
    VariantClear(&control_type);
}

TEST(Win32AccessibilityRole, APopupWindowPublishesTheMenuTreeThroughTheSession) {
    // arrange a main window and a non activating popup, which is the pair a menu floats over (§5.1, §10.2)
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"AlborAccessibilityPopupWindow";
    RegisterClassExW(&window_class);
    HWND main_window = CreateWindowExW(0, L"AlborAccessibilityPopupWindow", L"Main", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, window_class.hInstance, nullptr);
    HWND popup_window = CreateWindowExW(WS_EX_NOACTIVATE, L"AlborAccessibilityPopupWindow", L"Popup", WS_POPUP, 0, 0, 160, 80, nullptr, nullptr, window_class.hInstance, nullptr);
    ASSERT_NE(main_window, nullptr);
    ASSERT_NE(popup_window, nullptr);
    accessibility::AccessibilitySession session;
    ASSERT_TRUE(session.available());
    SemanticTree main_tree;
    main_tree.add(SemanticNode{SemanticRole::Window});
    SemanticTree popup_tree;
    const std::size_t menu = popup_tree.add(SemanticNode{SemanticRole::Menu});
    popup_tree.mutable_at(menu)->set_name("File");
    const std::size_t row = popup_tree.add(SemanticNode{SemanticRole::MenuItem}, menu);
    popup_tree.mutable_at(row)->set_name("Save");
    popup_tree.mutable_at(row)->set_value("Ctrl+S");
    // act the main window is published, then the popup becomes the active surface (§10.2)
    session.attach_main(NativeWindowHandle::from_object(reinterpret_cast<const void*>(main_window)), main_tree);
    session.attach_popup(NativeWindowHandle::from_object(reinterpret_cast<const void*>(popup_window)), popup_tree);
    // assert the popup announces the menu and its row, which is what a reader reaches while it is open (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragmentRoot> popup_root(accessibility::platform::fragment_root_for(*session.adapter()));
    ASSERT_NE(popup_root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> popup_fragment;
    ASSERT_HRESULT_SUCCEEDED(popup_root.As(&popup_fragment));
    ASSERT_NE(popup_fragment.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> menu_fragment;
    ASSERT_HRESULT_SUCCEEDED(popup_fragment->Navigate(NavigateDirection_FirstChild, menu_fragment.GetAddressOf()));
    ASSERT_NE(menu_fragment.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> menu_simple = WindowFixture::simple_of(menu_fragment.Get());
    ASSERT_NE(menu_simple.Get(), nullptr);
    VARIANT menu_type{};
    ASSERT_HRESULT_SUCCEEDED(menu_simple->GetPropertyValue(UIA_ControlTypePropertyId, &menu_type));
    ASSERT_EQ(menu_type.vt, VT_I4);
    EXPECT_EQ(menu_type.lVal, UIA_MenuControlTypeId);
    VariantClear(&menu_type);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> row_fragment;
    ASSERT_HRESULT_SUCCEEDED(menu_fragment->Navigate(NavigateDirection_FirstChild, row_fragment.GetAddressOf()));
    ASSERT_NE(row_fragment.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> row_simple = WindowFixture::simple_of(row_fragment.Get());
    ASSERT_NE(row_simple.Get(), nullptr);
    VARIANT row_name{};
    ASSERT_HRESULT_SUCCEEDED(row_simple->GetPropertyValue(UIA_NamePropertyId, &row_name));
    ASSERT_EQ(row_name.vt, VT_BSTR);
    EXPECT_STREQ(row_name.bstrVal, L"Save");
    VariantClear(&row_name);
    // act the popup closes, which returns the publication to the main window (§10.2)
    session.detach_popup(main_tree);
    // assert the main window carries the main tree again, so the popup left no stale publication (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragmentRoot> main_root(accessibility::platform::fragment_root_for(*session.adapter()));
    ASSERT_NE(main_root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> main_fragment_root;
    ASSERT_HRESULT_SUCCEEDED(main_root.As(&main_fragment_root));
    ASSERT_NE(main_fragment_root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> main_fragment;
    ASSERT_HRESULT_SUCCEEDED(main_fragment_root->Navigate(NavigateDirection_FirstChild, main_fragment.GetAddressOf()));
    ASSERT_NE(main_fragment.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> main_simple = WindowFixture::simple_of(main_fragment.Get());
    ASSERT_NE(main_simple.Get(), nullptr);
    VARIANT main_type{};
    ASSERT_HRESULT_SUCCEEDED(main_simple->GetPropertyValue(UIA_ControlTypePropertyId, &main_type));
    ASSERT_EQ(main_type.vt, VT_I4);
    EXPECT_EQ(main_type.lVal, UIA_WindowControlTypeId);
    VariantClear(&main_type);
    // cleanup the bridge lets go before the windows it published into die (§5.2, §10.2)
    session.detach();
    DestroyWindow(popup_window);
    DestroyWindow(main_window);
}

TEST(Win32AccessibilityRole, AnImageAnnouncesItsControlTypeNameAndEnabledState) {
    // arrange an image whose name and disabled state are what a reader announces (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    tree.add(SemanticNode{SemanticRole::Image});
    tree.mutable_at(0)->set_name("Company logo");
    tree.mutable_at(0)->set_disabled(true);
    // act
    fixture.adapter().publish(tree);
    // assert the image control type reaches the announced fragment (§10.2, AD-16)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced.GetAddressOf()));
    ASSERT_NE(announced.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(announced.Get());
    ASSERT_NE(simple.Get(), nullptr);
    VARIANT control_type{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_ControlTypePropertyId, &control_type));
    ASSERT_EQ(control_type.vt, VT_I4);
    EXPECT_EQ(control_type.lVal, UIA_ImageControlTypeId);
    VariantClear(&control_type);
    // assert the name and the disabled flag are what a reader speaks (§10.2)
    VARIANT name{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_NamePropertyId, &name));
    ASSERT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"Company logo");
    VariantClear(&name);
    VARIANT enabled{};
    ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_IsEnabledPropertyId, &enabled));
    ASSERT_EQ(enabled.vt, VT_BOOL);
    EXPECT_EQ(enabled.boolVal, VARIANT_FALSE);
    VariantClear(&enabled);
}

TEST(Win32AccessibilityRole, ARadioGroupExposesItsSelection) {
    // arrange a radio group with two choices, the first selected (§10.1)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    SemanticTree tree;
    std::size_t group = tree.add(SemanticNode{SemanticRole::RadioGroup});
    std::size_t first = tree.add(SemanticNode{SemanticRole::RadioButton}, group);
    std::size_t second = tree.add(SemanticNode{SemanticRole::RadioButton}, group);
    tree.mutable_at(group)->set_name("Mode");
    tree.mutable_at(first)->set_name("One");
    tree.mutable_at(second)->set_name("Two");
    tree.mutable_at(first)->set_selected(true);
    tree.mutable_at(first)->set_check(CheckState::Checked);
    // the second choice records the activate action, which selecting it runs (§10.1)
    bool activated = false;
    (void)tree.mutable_at(second)->add_action("activate", [&activated] { activated = true; });
    // act
    fixture.adapter().publish(tree);
    // assert the group exposes the selection pattern, which is the container a reader reads the choice from (§10.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_group;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_group.GetAddressOf()));
    ASSERT_NE(announced_group.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> group_simple = WindowFixture::simple_of(announced_group.Get());
    ASSERT_NE(group_simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> pattern;
    ASSERT_HRESULT_SUCCEEDED(group_simple->GetPatternProvider(UIA_SelectionPatternId, pattern.GetAddressOf()));
    ASSERT_NE(pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionProvider> selection;
    ASSERT_HRESULT_SUCCEEDED(pattern.As(&selection));
    // assert the group keeps one choice and always keeps one, which the single selection pattern states (§10.2)
    BOOL multiple = TRUE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_CanSelectMultiple(&multiple));
    EXPECT_FALSE(multiple);
    BOOL required = FALSE;
    ASSERT_HRESULT_SUCCEEDED(selection->get_IsSelectionRequired(&required));
    EXPECT_TRUE(required);
    // assert the selection names the chosen choice, which is the one a reader announces (§10.2)
    SAFEARRAY* chosen = nullptr;
    ASSERT_HRESULT_SUCCEEDED(selection->GetSelection(&chosen));
    ASSERT_NE(chosen, nullptr);
    LONG count = -1;
    ASSERT_HRESULT_SUCCEEDED(SafeArrayGetUBound(chosen, 1, &count));
    EXPECT_EQ(count, 0L);
    IRawElementProviderSimple* element = nullptr;
    LONG index = 0;
    ASSERT_HRESULT_SUCCEEDED(SafeArrayGetElement(chosen, &index, &element));
    ASSERT_NE(element, nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> chosen_simple;
    chosen_simple.Attach(element);
    VARIANT name{};
    ASSERT_HRESULT_SUCCEEDED(chosen_simple->GetPropertyValue(UIA_NamePropertyId, &name));
    ASSERT_EQ(name.vt, VT_BSTR);
    EXPECT_STREQ(name.bstrVal, L"One");
    VariantClear(&name);
    SafeArrayDestroy(chosen);
    // assert a repeated read of the selection retains nothing, which a polling reader repeats (§10.2)
    probe::set_counting(true);
    probe::reset();
    SAFEARRAY* repeated = nullptr;
    const HRESULT repeated_result = selection->GetSelection(&repeated);
    if (SUCCEEDED(repeated_result) && repeated != nullptr)
        SafeArrayDestroy(repeated);
    const std::size_t leaked = probe::live();
    probe::set_counting(false);
    EXPECT_HRESULT_SUCCEEDED(repeated_result);
    EXPECT_NE(repeated, nullptr);
    EXPECT_EQ(leaked, 0U);
    // act the second choice is selected through its own item pattern, which is the only portable route (§10.1)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_first;
    ASSERT_HRESULT_SUCCEEDED(announced_group->Navigate(NavigateDirection_FirstChild, announced_first.GetAddressOf()));
    ASSERT_NE(announced_first.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_second;
    ASSERT_HRESULT_SUCCEEDED(announced_first->Navigate(NavigateDirection_NextSibling, announced_second.GetAddressOf()));
    ASSERT_NE(announced_second.Get(), nullptr);
    Microsoft::WRL::ComPtr<IRawElementProviderSimple> second_simple = WindowFixture::simple_of(announced_second.Get());
    ASSERT_NE(second_simple.Get(), nullptr);
    Microsoft::WRL::ComPtr<IUnknown> item_pattern;
    ASSERT_HRESULT_SUCCEEDED(second_simple->GetPatternProvider(UIA_SelectionItemPatternId, item_pattern.GetAddressOf()));
    ASSERT_NE(item_pattern.Get(), nullptr);
    Microsoft::WRL::ComPtr<ISelectionItemProvider> item;
    ASSERT_HRESULT_SUCCEEDED(item_pattern.As(&item));
    ASSERT_HRESULT_SUCCEEDED(item->Select());
    // assert the choice's activate action ran, because a radio selection is an activation (§10.1)
    EXPECT_TRUE(activated);
}

TEST(Win32AccessibilityRole, TheWidgetCorpusAnnouncesEveryNodeEveryAdapterCarries) {
    // arrange the shared corpus, which every platform adapter announces through its own api (§13.2, BDG-10)
    WindowFixture fixture;
    ASSERT_NE(fixture.window(), nullptr);
    BindingEngine engine;
    AccessibilityCorpus corpus(&engine, nullptr);
    const SemanticTree tree = build_semantic_tree(corpus);
    ASSERT_FALSE(tree.empty());
    // act
    fixture.adapter().publish(tree);
    // assert the announced hierarchy is the published tree, which is the conformance the corpus proves (§13.2)
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> root = fixture.announced_fragment();
    ASSERT_NE(root.Get(), nullptr);
    std::vector<Microsoft::WRL::ComPtr<IRawElementProviderFragment>> pending;
    Microsoft::WRL::ComPtr<IRawElementProviderFragment> announced_root;
    ASSERT_HRESULT_SUCCEEDED(root->Navigate(NavigateDirection_FirstChild, announced_root.GetAddressOf()));
    ASSERT_NE(announced_root.Get(), nullptr);
    pending.push_back(announced_root);
    std::size_t position = 0;
    while (!pending.empty()) {
        Microsoft::WRL::ComPtr<IRawElementProviderFragment> fragment = pending.back();
        pending.pop_back();
        Microsoft::WRL::ComPtr<IRawElementProviderSimple> simple = WindowFixture::simple_of(fragment.Get());
        ASSERT_NE(simple.Get(), nullptr);
        // the announced node is the tree node at this position, because both walks are the same depth first order (§10.1)
        ASSERT_LT(position, tree.size());
        const SemanticNode* node = tree.at(position);
        ASSERT_NE(node, nullptr);
        // a named node announces its name, which is what a reader speaks (§10.1, §10.2)
        if (!node->name().empty()) {
            VARIANT name{};
            ASSERT_HRESULT_SUCCEEDED(simple->GetPropertyValue(UIA_NamePropertyId, &name));
            EXPECT_EQ(name.vt, VT_BSTR);
            EXPECT_STREQ(name.bstrVal, std::wstring(node->name().begin(), node->name().end()).c_str());
            VariantClear(&name);
        }
        position++;
        // the children are pushed in reverse, so the walk visits them in tree order (§10.1)
        std::vector<Microsoft::WRL::ComPtr<IRawElementProviderFragment>> children;
        Microsoft::WRL::ComPtr<IRawElementProviderFragment> child;
        HRESULT next = fragment->Navigate(NavigateDirection_FirstChild, child.GetAddressOf());
        while (SUCCEEDED(next) && child.Get() != nullptr) {
            children.push_back(child);
            child.Reset();
            next = children.back()->Navigate(NavigateDirection_NextSibling, child.GetAddressOf());
        }
        for (auto entry = children.rbegin(); entry != children.rend(); ++entry)
            pending.push_back(*entry);
    }
    EXPECT_EQ(position, tree.size());
}
