#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

#include "albor/application/application.h"
#include "albor/application/file_dialog.h"
#include "albor/application/tooltip_controller.h"
#include "albor/application/window_stage.h"
#include "albor/commands/command_registry.h"
#include "albor/core/dev_hook.h"
#include "albor/i18n/locale.h"
#include "albor/layout/column_layout.h"
#include "albor/layout/padding_layout.h"
#include "albor/layout/row_layout.h"
#include "albor/platform/headless/file_dialog.h"
#include "albor/platform/headless/headless_event_loop.h"
#include "albor/render/render-software/software_render_surface.h"
#include "albor/render/render-software/software_renderer_backend.h"
#include "albor/render/renderer_backend.h"
#include "albor/semantics/semantic_provider.h"
#include "albor/style/theme.h"
#include "albor/text/text_engine.h"
#include "albor/ui/popup_key_target.h"
#include "albor/ui/scene_builder.h"
#include "albor/ui/semantic_tree_builder.h"
#include "albor/ui/tooltip_view.h"
#include "albor/widgets/button.h"
#include "albor/widgets/label.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/widgets/text_field.h"
#include "albor/widgets/tool_bar.h"
#include "albor/window/platform_window_factory.h"

namespace
{
    // the engine double that measures to an empty layout, which keeps the window tests off any shaper (§9.1)
    class TestTextEngine final : public albor::TextEngine
    {
    public:
        // override: hand out the empty layout, because the wiring under test never draws (§9.1)
        [[nodiscard]] albor::TextLayout measure(std::string_view, float) const override { return {}; }

        // override: hand out the empty layout at the explicit size, because the wiring under test never draws (§9.1)
        [[nodiscard]] albor::TextLayout measure(std::string_view, float, float) const override { return {}; }

        // override: report the engine usable, because the application checks readiness (§9.1)
        [[nodiscard]] bool ready() const override { return true; }
    };

    // the scope that installs the headless platform, the cpu backend and the engine double, and clears after (§5.3, AD-16)
    class InstalledScope
    {
    public:
        InstalledScope() {
            albor::set_text_engine_factory([] { return std::make_unique<TestTextEngine>(); });
            albor::software::install_software_renderer_backend();
            albor::headless::install_headless_platform();
        }

        ~InstalledScope() {
            albor::set_text_engine_factory(nullptr);
            albor::set_renderer_backend_factory(nullptr);
            albor::set_platform_window_factory(nullptr);
            albor::set_platform_event_loop_factory(nullptr);
        }
    };

    // the platform double that records the popup shadow policy and its recomputes (§5.2)
    class ShadowRecordingPlatformWindow final : public albor::PlatformWindow
    {
    public:
        // the listener the framework attached, which the double raises events into
        albor::PlatformWindowListener* listener = nullptr;

        // the metrics the native window reports, which the stage builds its frames at
        albor::WindowMetrics reported = albor::WindowMetrics::from_logical(albor::Size{640.0f, 480.0f}, 1.0f);

        // whether the window is on screen, which a show and a hide move
        bool is_visible = false;

        // whether the platform models a translucent popup surface (§5.2)
        bool presents_alpha = true;

        // whether the platform models a window server that shadows a popup itself (§5.2)
        bool window_server_shadow = false;

        // the cast inset a popup reserves, which the platform names in logical pixels (§5.2)
        float inset = 0.0f;

        // how many times the popup shadow was recomputed, which the stage test counts (§5.2)
        std::size_t shadow_invalidations = 0;

        // how many times the native extent was replaced, which a granted margin release counts (§5.2)
        std::size_t size_writes = 0;

        void set_listener(albor::PlatformWindowListener* attached) override { listener = attached; }

        void show() override { is_visible = true; }

        void activate() override { is_visible = true; }

        void hide() override { is_visible = false; }

        void set_title(std::string_view) override {}

        void set_size(albor::Size size) override {
            // the new extent keeps the grant and the scale, because a resize does not change either (§5.3)
            const bool translucent = reported.translucent;
            reported = albor::WindowMetrics::from_logical(size, reported.scale_factor);
            reported.translucent = translucent;
            // the write is counted, because a margin release resizes the surface exactly once (§5.2)
            size_writes++;
        }

        [[nodiscard]] albor::WindowMetrics metrics() const override { return reported; }

        [[nodiscard]] albor::NativeWindowHandle native_handle() const override { return albor::NativeWindowHandle{}; }

        void request_frame() override {}

        [[nodiscard]] bool frame_requested() const override { return false; }

        [[nodiscard]] bool visible() const override { return is_visible; }

        void close() override { is_visible = false; }

        [[nodiscard]] float popup_shadow_inset() const override { return inset; }

        [[nodiscard]] bool popup_presents_alpha() const override { return presents_alpha; }

        [[nodiscard]] bool popup_shadow_from_window_server() const override { return window_server_shadow; }

        void invalidate_popup_shadow() override {
            // a recompute is recorded, because the stage test proves it happens once per geometry (§5.2)
            shadow_invalidations++;
        }

        void set_content_inset(float replaced) override {
            // the margin the application replaced is recorded, because a refused grant must clear it (§5.2)
            content_inset = replaced;
        }

        // the margin the application last wrote, which starts at the one the options named (§5.2)
        float content_inset = 0.0f;
    };

    // the builder that hands the application an empty column, which the pipeline owns on the window's behalf (§8.1)
    albor::RootBuilder empty_form() {
        return [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<albor::ColumnLayout>(); };
    }

    // the popup host double that forwards to the live application and records the last handle (§5.1)
    class ForwardingPopupHost final : public albor::PopupHost
    {
    public:
        // the application host every call forwards to, which outlives the double (§5.1)
        explicit ForwardingPopupHost(albor::PopupHost& host) :
            m_host(host) {}

        // the last handle the application opened, which a test reads back (§5.1)
        albor::WindowHandle last{};

        [[nodiscard]] albor::WindowHandle open_popup(const albor::UiNode& anchor, albor::Rect anchor_rect, albor::Size size, albor::PopupRootBuilder builder, albor::Color background, std::function<void()> closed) override {
            // the application owns the native window, so the handle is recorded before it is returned (§5.1)
            last = m_host.open_popup(anchor, anchor_rect, size, std::move(builder), background, std::move(closed));
            return last;
        }

        [[nodiscard]] albor::WindowHandle open_popup_with_inset(const albor::UiNode& anchor, albor::Rect anchor_rect, albor::Size size, albor::PopupRootBuilder builder, albor::Color background, std::function<void()> closed, float inset) override {
            // the card margin reaches the application through the same recorded call (§5.2)
            last = m_host.open_popup_with_inset(anchor, anchor_rect, size, std::move(builder), background, std::move(closed), inset);
            return last;
        }

        void close_popup(albor::WindowHandle popup) override { m_host.close_popup(popup); }

        void show_popup(albor::WindowHandle popup) override { m_host.show_popup(popup); }

        void destroy_popup(albor::WindowHandle popup) override { m_host.destroy_popup(popup); }

    private:
        // the application the wrapper forwards to, which outlives the field (§5.1)
        albor::PopupHost& m_host;
    };

    // the builder that hands the application one button carrying hover text, which the tooltip checks drive (§8.3)
    albor::RootBuilder tooltip_form(albor::Button** out) {
        return [out](albor::BindingEngine& engine, albor::TextEngine& text) {
            // the column owns the button, which is the only node under the pointer (§8.2)
            auto column = std::make_unique<albor::ColumnLayout>();
            // the button carries the label a reader sees and the hover text a bubble presents (§8.3)
            auto button = std::make_unique<albor::Button>(&engine, &text, "Hover");
            // the tooltip is the text the asserted bubble carries (§8.3)
            button->set_tooltip("Shows the hover text");
            // the pointer is kept, because a test may read the node the bubble described (§8.3)
            *out = button.get();
            // the button joins the column, which is the window tree (§8.1)
            column->add_child(std::move(button));
            return column;
        };
    }

    // the dialog form the keyboard checks drive: one field, a default and a cancel button (§8.3)
    albor::RootBuilder dialog_form(int& accepted, int& dismissed) {
        return [&accepted, &dismissed](albor::BindingEngine& engine, albor::TextEngine& text) {
            // the column stacks the field and the two keys, which is the shape of a form dialog (§8.2)
            auto column = std::make_unique<albor::ColumnLayout>();
            // the field is first, so it is where the caret enters when the dialog opens (§8.3)
            auto field = std::make_unique<albor::TextField>(&engine, &text);
            // the identity is what the initial focus check reads back (AD-11)
            field->set_explicit_id("name");
            // the field joins the column, which is the dialog root (§8.1)
            column->add_child(std::move(field));
            // the default button is the one a plain return runs (§8.3)
            auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
            // the identity names the control the key runs (AD-11)
            accept->set_explicit_id("ok");
            // the role is what makes the button the dialog default (§8.3)
            accept->set_default(true);
            // the click is counted, which is how the test observes the key (§8.3)
            accept->set_on_click([&accepted] { accepted++; });
            // the button joins the column (§8.1)
            column->add_child(std::move(accept));
            // the cancel button is the one a plain escape runs (§8.3)
            auto cancel = std::make_unique<albor::Button>(&engine, &text, "Cancel");
            // the identity names the control the key runs (AD-11)
            cancel->set_explicit_id("cancel");
            // the role is what makes the button the dialog cancel (§8.3)
            cancel->set_cancel(true);
            // the click is counted, which is how the test observes the key (§8.3)
            cancel->set_on_click([&dismissed] { dismissed++; });
            // the button joins the column (§8.1)
            column->add_child(std::move(cancel));
            return column;
        };
    }
    // the leaf that closes its own popup on a press, which models a list row committing a choice (§8.3, §5.1)
    class PopupClosingLeaf final : public albor::UiNode
    {
    public:
        // build the leaf over the application and handle it closes, which the test reads back (§5.1)
        PopupClosingLeaf(albor::Application& application, albor::WindowHandle& popup, int& deliveries) :
            m_application(application), m_popup(popup), m_deliveries(deliveries) {}

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the leaf fills the offer, because the extent is not what this suite is about (§8.2)
            out_size = constraints.constrain(albor::Size{10.0f, 10.0f});
            m_measured_size = out_size;
        }

        [[nodiscard]] bool hit_test(albor::Point) const override {
            // every press lands on the leaf, which is the popup row under test (§8.3)
            return true;
        }

        void dispatch_event(albor::Event& event) override {
            // only a press commits, because that is the row callback the list raises (§8.3)
            if (event.kind != albor::EventKind::PointerDown)
                return;
            // the press is counted before the hide, so the test sees it exactly once (§8.3)
            m_deliveries++;
            // the row claims the press, which is what arms the capture before the hide (§8.3)
            event.handled = true;
            // the popup leaves the screen from inside its own dispatch, which is the regression (§5.1)
            m_application.close_popup(m_popup);
        }

    private:
        // the application that owns the transient surface (§5.1)
        albor::Application& m_application;

        // the handles the leaf closes, which the test keeps alive across the dispatch (§5.1)
        albor::WindowHandle& m_popup;

        // how many presses reached the leaf, which proves the next one was not swallowed (§8.3)
        int& m_deliveries;
    };

    // the leaf that owns a drag, which records the cancel that ends it (§8.3)
    class CancelRecordingLeaf final : public albor::UiNode
    {
    public:
        // build the leaf over the counters the test reads back (§8.3)
        CancelRecordingLeaf(int& cancels, albor::PointerCancelReason& reason) :
            m_cancels(cancels), m_reason(reason) {}

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the leaf fills the offer, because the extent is not what this suite is about (§8.2)
            out_size = constraints.constrain(albor::Size{50.0f, 50.0f});
            m_measured_size = out_size;
        }

        [[nodiscard]] bool hit_test(albor::Point) const override {
            // every press lands on the leaf, which is the drag target under test (§8.3)
            return true;
        }

        void dispatch_event(albor::Event& event) override {
            // a press claims the drag, which is what arms the capture (§8.3)
            if (event.kind == albor::EventKind::PointerDown) {
                event.handled = true;
                return;
            }
            // a cancel is counted with its reason, because the test asserts why the drag ended (§8.3)
            if (event.kind == albor::EventKind::PointerCancel) {
                m_cancels++;
                m_reason = event.cancel_reason;
                event.handled = true;
            }
        }

    private:
        // how many cancels reached the leaf, which proves the drag ended (§8.3)
        int& m_cancels;

        // the reason the last cancel named, which the test asserts (§8.3)
        albor::PointerCancelReason& m_reason;
    };

    // the leaf that runs a callback when the pointer leaves it, which is the re-entrancy under test (§8.3)
    class LeaveRecordingLeaf final : public albor::UiNode
    {
    public:
        // build the leaf over the callback a leave runs and the counter the test reads back (§8.3)
        LeaveRecordingLeaf(std::function<void()> on_leave, int& leaves) :
            m_on_leave(std::move(on_leave)), m_leaves(leaves) {}

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the leaf fills the offer, because the extent is not what this suite is about (§8.2)
            out_size = constraints.constrain(albor::Size{50.0f, 50.0f});
            m_measured_size = out_size;
        }

        [[nodiscard]] bool hit_test(albor::Point) const override {
            // every point lands on the leaf, which is the whole hovered surface (§8.3)
            return true;
        }

        void dispatch_event(albor::Event& event) override {
            // only the leave runs the callback, because that is the edge under test (§8.3)
            if (event.kind != albor::EventKind::PointerLeave)
                return;
            // the leave is counted, which proves the chain emptied before the dispatch (§8.3)
            m_leaves++;
            // a second leave is counted but runs nothing, which bounds a re-entrant clear instead of recursing (§4.2)
            if (m_leaves > 1)
                return;
            event.handled = true;
            m_on_leave();
        }

    private:
        // the callback a leave runs, which hides or destroys the window the leaf sits in (§5.1)
        std::function<void()> m_on_leave;

        // how many leaves reached the leaf, which a re-entrant clear would raise twice (§8.3)
        int& m_leaves;
    };

    // the leaf that schedules one repeating animation the first time it is measured (§7.3)
    class AnimatedLeaf final : public albor::UiNode
    {
    public:
        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the leaf fills the offer, because the extent is not what this suite is about (§8.2)
            out_size = constraints.constrain(albor::Size{10.0f, 10.0f});
            m_measured_size = out_size;
            // the animation is scheduled once the wiring handed the engine down the tree (§7.3, AD-04d)
            if (m_handle == 0 && animation_engine() != nullptr)
                m_handle = animation_engine()->schedule_repeating(
                    [this](float) {
                        // a real animation writes a property or invalidates its node, which asks for the frame (§7.3)
                        invalidate();
                        return true;
                    },
                    albor::AnimationDuration{16});
        }

        // the handle the schedule handed out, which zero still means (§7.3)
        albor::AnimationHandle m_handle = 0;
    };

    // the recorder the runtime's entry points write through, because the hook takes raw pointers (§12.1)
    struct BinderRecorder
    {
        // the tree the runtime offered, which is what a reload would patch (§12.1)
        void* bound_root = nullptr;

        // the surface and the executor a capture reads, which every wired window lends (§6.3, §10.3)
        void* bound_surface = nullptr;
        void* bound_executor = nullptr;

        // whether the offered window carried a tree a reload could patch (§6.1, §12.1)
        bool bound_has_tree = false;

        // whether the offered window carried a semantic tree, which automation reads (§10.3)
        bool bound_semantic_tree = false;

        // whether the offered window was on screen when it was bound (§5.1, §10.3)
        bool bound_visible = false;

        // how many releases arrived, because that is what proves the binding was withdrawn (§5.2)
        int releases = 0;

        // the root the last release named, because a release carries the tree it owns (§5.2)
        void* released_root = nullptr;
    };

    // the recorder the static entry points below write to, which one test installs at a time (§12.1)
    BinderRecorder* g_recorder = nullptr;

    // the entry point the runtime calls when a stage is wired, which records the offer (§12.1)
    void record_bind(const albor::dev::WindowBinding& binding) {
        // the offer is recorded whole, because that is the whole contract (§12.1)
        if (g_recorder == nullptr)
            return;
        g_recorder->bound_root = binding.root;
        g_recorder->bound_surface = binding.surface;
        g_recorder->bound_executor = binding.executor;
        g_recorder->bound_has_tree = binding.has_tree;
        g_recorder->bound_semantic_tree = binding.semantic_tree;
        g_recorder->bound_visible = binding.visible;
    }

    // the entry point the runtime calls when a stage dies, which records the withdrawal (§5.2)
    void record_unbind(void* root) {
        // the withdrawal is counted and named, because both are what a caller reads back (§5.2)
        if (g_recorder == nullptr)
            return;
        g_recorder->releases++;
        g_recorder->released_root = root;
        // the capture handles go with the tree, because a closed window's surface is gone (§5.2, §6.3)
        g_recorder->bound_surface = nullptr;
        g_recorder->bound_executor = nullptr;
    }

    // the scope that stands in for a linked dev extension, which is what the runtime hands its tree to (§12.1)
    class InstalledRecorder
    {
    public:
        // arrange the recorder, and install the entry points that feed it (§12.1, AD-02)
        InstalledRecorder(BinderRecorder& recorder) {
            g_recorder = &recorder;
            albor::dev::install_root_binder(&record_bind, &record_unbind);
        }

        // an inert binder is left behind, because the hook is process wide and a later suite asserts it (§12.1)
        ~InstalledRecorder() {
            // the recorder is forgotten first, because it dies with this frame and a bind must not write to it (§12.1)
            g_recorder = nullptr;
            albor::dev::install_root_binder(&record_bind, &record_unbind);
        }
    };

    // the builder that hands the application the animated leaf, which the window owns on its behalf (§8.1)
    albor::RootBuilder animated_form() {
        return [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<AnimatedLeaf>(); };
    }

    // the leaf that answers every event, which is what a host observes the outcome of (§8.3)
    class AnsweringLeaf final : public albor::UiNode
    {
    public:
        void dispatch_event(albor::Event& event) override {
            // the leaf claims the event, which is the outcome a host reads on the routed copy (§8.3)
            event.handled = true;
        }
    };

    // the builder that hands the application the answering leaf, which is what the routed event is observed on (§8.1)
    albor::RootBuilder handled_form() {
        return [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<AnsweringLeaf>(); };
    }

    // the leaf that asks for its own window's teardown the first time it is measured (§4.2, §6.1)
    class SelfClosingLeaf final : public albor::UiNode
    {
    public:
        SelfClosingLeaf(albor::WindowHandle& handle, albor::Application& application) :
            m_handle(handle), m_application(application) {}

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the extent is the offer, because what this leaf does is not a layout question (§8.2)
            out_size = constraints.constrain(albor::Size{10.0f, 10.0f});
            // the teardown is asked once, because the leaf is measured on every frame (§4.2)
            if (m_requested)
                return;
            m_requested = true;
            // the window is still alive here, because the pass that is measuring it has not released it (§4.2)
            m_application.destroy_window(m_handle);
        }

    private:
        // the window this leaf belongs to, which the handle names only once the creation returned (§5.2)
        albor::WindowHandle& m_handle;

        // the application that owns the window and therefore the teardown (§4.1)
        albor::Application& m_application;

        // whether the teardown was already asked, because a leaf is measured on every frame (§4.2)
        bool m_requested = false;
    };

    // the leaf that reports one fixed extent, which the locale mirror test arranges inside a row (§8.2)
    class FixedLeaf final : public albor::UiNode
    {
    public:
        // the extent the leaf reports when it measures itself (§8.2)
        albor::Size intrinsic{10.0f, 10.0f};

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the intrinsic extent is clamped into the offered constraints, which is what a node does (§8.2)
            out_size = constraints.constrain(intrinsic);
            // the measured extent is what the arrange pass reads (§8.2)
            m_measured_size = out_size;
        }
    };
} // namespace

TEST(MainWindow, AMainWindowRefusesWithoutARenderer) {
    // arrange the platform and the engine, and no renderer, which is what linking skips (§6.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::set_renderer_backend_factory(nullptr);
    // act create a main window over a selection that cannot draw (§6.3)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    // assert the handle is invalid, because a window that draws nothing never shows (§6.3)
    EXPECT_FALSE(handle.valid());
}

TEST(MainWindow, AMainWindowRefusesWithoutATextEngine) {
    // arrange the platform and the renderer, and no text engine, which is what linking skips (§9.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::set_text_engine_factory(nullptr);
    // act create a main window over a selection that cannot measure (§9.1)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    // assert the handle is invalid, because a tree that measures nothing is not driven (§9.1)
    EXPECT_FALSE(handle.valid());
}

TEST(MainWindow, AMainWindowIsWiredByTheApplication) {
    // arrange the factories the composition root would have installed by linking (§5.3, §6.3, §9.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    // arrange the options of the window, whose tree the builder builds when the window joins (§5.1, §8.1)
    albor::WindowOptions options;
    options.title = "Main Window";
    // act create the main window, which the application wires for rendering (§6.1, §8.3)
    const albor::WindowHandle handle = application.create_window(options, empty_form());
    // assert the window is valid and its stage is wired but has built nothing yet (§6.1)
    ASSERT_TRUE(handle.valid());
    EXPECT_EQ(application.window_count(), 1u);
    EXPECT_EQ(application.frame_count(handle), 0u);
    // cleanup the application is a singleton, so this test's window is torn down before the next one (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, TwoMainWindowsAreWiredIndependently) {
    // arrange the factories, which the two windows share (§6.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    // arrange two main windows that model one application with several of them (§5.2)
    albor::WindowOptions first;
    first.title = "First";
    albor::WindowOptions second;
    second.title = "Second";
    // act create both (§6.1)
    const albor::WindowHandle first_handle = application.create_window(first, empty_form());
    const albor::WindowHandle second_handle = application.create_window(second, empty_form());
    // assert both are valid and distinct, and the registry counts them (§5.2)
    ASSERT_TRUE(first_handle.valid());
    ASSERT_TRUE(second_handle.valid());
    EXPECT_NE(first_handle.id(), second_handle.id());
    EXPECT_EQ(application.window_count(), 2u);
    // act pump one tick, which drives each window's own frame (§6.1, §4.1)
    application.pump();
    // assert each window built its own frame (§6.1)
    EXPECT_EQ(application.frame_count(first_handle), 1u);
    EXPECT_EQ(application.frame_count(second_handle), 1u);
    // cleanup the application is a singleton, so both windows are torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(first_handle));
    EXPECT_TRUE(application.destroy_window(second_handle));
}

TEST(MainWindow, AnAlwaysRenderWindowIsDrivenByEveryPumpedTick) {
    // arrange a tree that opts into continuous rendering, which is the explicit exception to the retained policy (§6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions options;
    options.title = "Main Window";
    albor::MainWindowConfig config;
    config.always_render = true;
    const albor::WindowHandle handle = application.create_window(options, empty_form(), config);
    ASSERT_TRUE(handle.valid());
    // act pump two ticks, which drive the window twice because every tick renders (§6.1)
    application.pump();
    application.pump();
    // assert the two stage frame ran for each tick (§6.1, AD-18)
    EXPECT_EQ(application.frame_count(handle), 2u);
    // cleanup the application is a singleton, so this test's window is torn down before the next one (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, DestroyingTheLastMainWindowEndsTheRun) {
    // arrange the factories and one main window (§6.1, §4.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions options;
    options.title = "Main Window";
    const albor::WindowHandle handle = application.create_window(options, empty_form());
    ASSERT_TRUE(handle.valid());
    // act destroy the only window, which is the close request the user made (§5.2)
    EXPECT_TRUE(application.destroy_window(handle));
    // assert the window is gone, its stage is gone and the run ended itself (§4.1, §6.1)
    EXPECT_EQ(application.window(handle), nullptr);
    EXPECT_EQ(application.window_count(), 0u);
    EXPECT_EQ(application.frame_count(handle), 0u);
    EXPECT_TRUE(application.quit_requested());
}

TEST(MainWindow, DestroyingOneOfTwoKeepsTheApplicationRunning) {
    // arrange the factories and two main windows (§5.2, §6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions first;
    first.title = "First";
    albor::WindowOptions second;
    second.title = "Second";
    const albor::WindowHandle first_handle = application.create_window(first, empty_form());
    const albor::WindowHandle second_handle = application.create_window(second, empty_form());
    ASSERT_TRUE(first_handle.valid());
    ASSERT_TRUE(second_handle.valid());
    // act destroy one of the two (§5.2)
    EXPECT_TRUE(application.destroy_window(first_handle));
    // assert the first window is gone and the second still runs, because its stage was never dropped (§4.1)
    EXPECT_EQ(application.window(first_handle), nullptr);
    EXPECT_NE(application.window(second_handle), nullptr);
    EXPECT_EQ(application.window_count(), 1u);
    // act invalidate and pump the remaining window, which is the retained path (§6.1)
    const std::uint64_t built_before = application.frame_count(second_handle);
    application.stage(second_handle)->root().invalidate();
    application.pump();
    // assert the survivor is still driven, which is what the run down to nothing means (§4.1, §6.1)
    EXPECT_EQ(application.frame_count(second_handle), built_before + 1u);
    // act destroy the last one, whose run ends now because nothing is left (§4.1)
    EXPECT_TRUE(application.destroy_window(second_handle));
    EXPECT_EQ(application.window(second_handle), nullptr);
    EXPECT_TRUE(application.quit_requested());
}

TEST(MainWindow, AFrameWithARunningAnimationAdvancesIt) {
    // arrange the factories, which the window draws through (§5.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions options;
    options.title = "Animations";
    const albor::WindowHandle handle = application.create_window(options, animated_form());
    ASSERT_TRUE(handle.valid());
    // act pump once, which measures the leaf and starts the animation after the frame it appears in (§7.3)
    application.pump();
    // assert the first frame ran through the idle branch, because the animation was not scheduled yet (§7.3)
    EXPECT_EQ(application.frame_count(handle), 1u);
    // act pump again, which now sees an animation running and takes the advance instead (§7.3)
    application.pump();
    // assert both frames built, because the advance is on the frame the recordings follow (§7.3, AD-04d)
    EXPECT_EQ(application.frame_count(handle), 2u);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AFacadeIsHandedBackSoAHostNeverDowncasts) {
    // arrange the factories and one main window, whose tree is the named component (§8.1, §14.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions options;
    options.title = "Facade";
    albor::ColumnLayout* facade = nullptr;
    // act the typed overload builds the component and keeps the concrete pointer for the host (§7.3, AD-24)
    const albor::WindowHandle handle = application.create_window(options, facade);
    // assert the facade is the tree the stage drives, which is what removes the cast every example wrote (§8.1)
    ASSERT_TRUE(handle.valid());
    ASSERT_NE(facade, nullptr);
    ASSERT_NE(application.stage(handle), nullptr);
    EXPECT_EQ(&application.stage(handle)->root(), facade);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AStageIsReachableForAMainWindowAndAbsentForAPlainOne) {
    // arrange the factories and one main window plus one plain window, which owns no tree (§6.1, §8.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle main_handle = application.create_window(albor::WindowOptions{}, empty_form());
    const albor::WindowHandle plain_handle = application.create_window(albor::WindowOptions{});
    ASSERT_TRUE(main_handle.valid());
    ASSERT_TRUE(plain_handle.valid());
    // act and assert only the main window has a stage, because the escape hatch is per main window (§6.1)
    EXPECT_NE(application.stage(main_handle), nullptr);
    EXPECT_EQ(application.stage(plain_handle), nullptr);
    // cleanup the application is a singleton, so both windows are torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(main_handle));
    EXPECT_TRUE(application.destroy_window(plain_handle));
}

TEST(MainWindow, AMainWindowOffersItsTreeToTheLinkedExtension) {
    // arrange the factories and a recording extension, which is what linking the dev runtime installs (§12.1, AD-02)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    BinderRecorder recorder;
    InstalledRecorder installed(recorder);
    // act create a main window, whose stage offers its tree the moment it is wired (§12.1, §8.1)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // assert the extension received the live tree, which is what a reload patches (§12.1)
    ASSERT_NE(application.stage(handle), nullptr);
    EXPECT_EQ(recorder.bound_root, &application.stage(handle)->root());
    // act close the window, which is what stops a reload reaching a dead tree (§5.2)
    EXPECT_TRUE(application.destroy_window(handle));
    // assert the release arrived and named that tree, because the binding belonged to this window alone (§5.2)
    EXPECT_EQ(recorder.releases, 1);
    EXPECT_EQ(recorder.released_root, recorder.bound_root);
}

TEST(MainWindow, AStageRebindsItsAutomationVisibilityWhenShownOrHidden) {
    // arrange a recorder and an owner window, which is the visible tree automation reads first (§10.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    BinderRecorder recorder;
    InstalledRecorder installed(recorder);
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    // assert the main window offered a visible semantic tree (§10.3)
    EXPECT_TRUE(recorder.bound_semantic_tree);
    EXPECT_TRUE(recorder.bound_visible);
    // act a popup opens, which becomes the newest visible semantic tree (§5.1, §10.3)
    const albor::WindowHandle popup = application.open_popup(*application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 80.0f}, empty_form(), albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(application.stage(popup), nullptr);
    // assert the popup's binding carries its semantic tree and the visible flag (§10.3)
    EXPECT_EQ(recorder.bound_root, &application.stage(popup)->root());
    EXPECT_TRUE(recorder.bound_semantic_tree);
    EXPECT_TRUE(recorder.bound_visible);
    // act the popup is dismissed, which rebinds it invisible while its tree is retained (§5.1, §10.3)
    application.close_popup(popup);
    // assert the hidden popup no longer claims the active semantic tree (§10.3)
    EXPECT_EQ(recorder.bound_root, &application.stage(popup)->root());
    EXPECT_TRUE(recorder.bound_semantic_tree);
    EXPECT_FALSE(recorder.bound_visible);
    // act the retained surface is shown again, which rebinds it visible (§5.1, §10.3)
    application.show_popup(popup);
    // assert the shown popup is the active semantic tree again (§10.3)
    EXPECT_TRUE(recorder.bound_visible);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AStageHandsOutTheEnginesItsTreeWasBuiltOver) {
    // arrange the factories and one main window, whose stage owns the engines for the run (§7.3, §9.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    ASSERT_NE(application.stage(handle), nullptr);
    // act and assert the same objects answer every call, because a caller holds them for the whole run (§7.3)
    EXPECT_EQ(&application.stage(handle)->binding_engine(), &application.stage(handle)->binding_engine());
    EXPECT_EQ(&application.stage(handle)->text_engine(), &application.stage(handle)->text_engine());
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ABackgroundIsTakenFromTheConfig) {
    // arrange a config that names the clear colour, which is what a window presents against (§6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::MainWindowConfig config;
    config.background = albor::Color::rgb(0.2f, 0.3f, 0.4f);
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form(), config);
    ASSERT_TRUE(handle.valid());
    // act pump a tick, which records the scene against that colour (§6.1)
    application.pump();
    // assert the window presented a frame, because the config reached the stage rather than a constant (§6.1)
    EXPECT_EQ(application.frame_count(handle), 1u);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWindowThatDrawsByHandPresentsItsOwnScene) {
    // arrange a config whose source owns the scene, because the window brings no tree at all (§6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    std::uint64_t seen_index = 0;
    albor::MainWindowConfig config;
    config.scene_source = [&seen_index](const albor::WindowMetrics& metrics, std::uint64_t index) {
        // the index is recorded, because the source is what decides what a frame is (§6.1)
        seen_index = index;
        std::vector<albor::Rect> rects;
        return std::make_shared<const albor::FrameScene>(albor::FrameScene::from_primitives(metrics, albor::Color::rgb(0.0f, 0.0f, 0.0f), std::move(rects)));
    };
    // act create the window with no builder, which is the shape an application that draws by hand takes (§6.1)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, albor::RootBuilder{}, config);
    ASSERT_TRUE(handle.valid());
    // assert the window has no tree, because a scene source replaced it (§8.1)
    ASSERT_NE(application.stage(handle), nullptr);
    EXPECT_FALSE(application.stage(handle)->has_tree());
    // arrange a hook, because the slot beside a scene source answers it too (§6.1)
    int hooks = 0;
    EXPECT_TRUE(application.set_frame_hook(handle, [&hooks] { hooks++; }));
    // act pump two ticks, which the source answers twice (§6.1)
    application.pump();
    application.pump();
    // assert each tick presented a frame, the source saw the running index and the slot ran (§6.1)
    EXPECT_EQ(application.frame_count(handle), 2u);
    EXPECT_EQ(seen_index, 1u);
    EXPECT_EQ(hooks, 2);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWindowThatDrawsByHandStillOffersItsRoot) {
    // arrange a scene source with no builder, which is the shape hello-world uses (§6.1, §10.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    BinderRecorder recorder;
    InstalledRecorder installed(recorder);
    albor::MainWindowConfig config;
    config.scene_source = [](const albor::WindowMetrics&, std::uint64_t) { return std::shared_ptr<const albor::FrameScene>{}; };
    // act create the window, which owns a pipeline root even without a tree (§6.1)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, albor::RootBuilder{}, config);
    ASSERT_TRUE(handle.valid());
    // assert the root was offered without a reloadable tree, because the automation host observes every window (§10.3)
    ASSERT_NE(application.stage(handle), nullptr);
    EXPECT_FALSE(application.stage(handle)->has_tree());
    EXPECT_NE(recorder.bound_root, nullptr);
    EXPECT_FALSE(recorder.bound_has_tree);
    // act close the window, which withdraws the same root (§5.2)
    EXPECT_TRUE(application.destroy_window(handle));
    // assert the release named the offered root once (§5.2)
    EXPECT_EQ(recorder.releases, 1);
    EXPECT_EQ(recorder.released_root, recorder.bound_root);
}

TEST(MainWindow, TheClosingHandlerRunsBeforeTheTreeIsReleased) {
    // arrange
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::vector<int> phases;
    int closings = 0;
    bool closing_saw_tree = false;
    bool closed_saw_tree = true;
    application.set_closing_handler([&](albor::WindowHandle closing) {
        closings++;
        closing_saw_tree = application.root(closing) != nullptr;
        phases.push_back(1);
    });
    application.set_closed_handler([&](albor::WindowHandle closed) {
        closed_saw_tree = application.root(closed) != nullptr;
        phases.push_back(2);
    });
    // act
    EXPECT_TRUE(application.destroy_window(handle));
    EXPECT_FALSE(application.destroy_window(handle));
    application.set_closing_handler({});
    application.set_closed_handler({});
    // assert
    EXPECT_EQ(closings, 1);
    EXPECT_TRUE(closing_saw_tree);
    EXPECT_FALSE(closed_saw_tree);
    ASSERT_EQ(phases.size(), 2U);
    EXPECT_EQ(phases.at(0), 1);
    EXPECT_EQ(phases.at(1), 2);
}

TEST(MainWindow, TheClosingHandlerMayCloseTheWindowItIsAnnouncedFor) {
    // arrange
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    int closings = 0;
    bool reentered = false;
    application.set_closing_handler([&](albor::WindowHandle closing) {
        closings++;
        if (reentered)
            return;
        reentered = true;
        // the handler closes the same window, which the once guard must not announce again (§5.2)
        EXPECT_TRUE(application.destroy_window(closing));
    });
    // act
    (void)application.destroy_window(handle);
    application.set_closing_handler({});
    // assert
    EXPECT_EQ(closings, 1);
    EXPECT_EQ(application.window(handle), nullptr);
}

TEST(MainWindow, TheClosingHandlerCoversADialogAndAPopup) {
    // arrange
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = owner;
    const albor::WindowHandle dialog = application.create_window(dialog_options, empty_form());
    ASSERT_TRUE(dialog.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    std::vector<albor::WindowHandle> closing;
    std::vector<albor::WindowHandle> closed;
    bool every_tree_alive = true;
    bool every_closed_tree_gone = true;
    application.set_closing_handler([&](albor::WindowHandle handle) {
        // every window is announced while its own tree is still alive (§5.2)
        closing.push_back(handle);
        every_tree_alive = every_tree_alive && application.root(handle) != nullptr;
    });
    application.set_closed_handler([&](albor::WindowHandle handle) {
        // a dialog and its owner are announced closed only after their trees are gone (§5.2)
        closed.push_back(handle);
        every_closed_tree_gone = every_closed_tree_gone && application.root(handle) == nullptr;
    });
    // act
    EXPECT_TRUE(application.destroy_window(owner));
    application.set_closing_handler({});
    application.set_closed_handler({});
    // assert
    ASSERT_EQ(closing.size(), 3U);
    EXPECT_EQ(closing.at(0), popup);
    EXPECT_EQ(closing.at(1), dialog);
    EXPECT_EQ(closing.at(2), owner);
    EXPECT_TRUE(every_tree_alive);
    ASSERT_EQ(closed.size(), 2U);
    EXPECT_EQ(closed.at(0), dialog);
    EXPECT_EQ(closed.at(1), owner);
    EXPECT_TRUE(every_closed_tree_gone);
    EXPECT_EQ(application.window_count(), 0u);
}

TEST(MainWindow, TheClosingHandlerRunsBeforeShutdownClearsTheStages) {
    // arrange
    InstalledScope scope;
    albor::WindowHandle handle;
    albor::WindowHandle popup;
    std::vector<albor::WindowHandle> closing;
    bool saw_tree = false;
    {
        albor::Application application;
        handle = application.create_window(albor::WindowOptions{}, empty_form());
        ASSERT_TRUE(handle.valid());
        popup = application.open_popup(*application.root(handle), albor::Rect{}, albor::Size{100.0f, 80.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
        ASSERT_TRUE(popup.valid());
        application.set_closing_handler([&](albor::WindowHandle closing_handle) {
            closing.push_back(closing_handle);
            saw_tree = saw_tree || application.root(closing_handle) != nullptr;
        });
        // act
    }
    // assert
    ASSERT_EQ(closing.size(), 2U);
    EXPECT_EQ(closing.at(0), popup);
    EXPECT_EQ(closing.at(1), handle);
    EXPECT_TRUE(saw_tree);
}

TEST(MainWindow, AWindowOffersTheCaptureHandlesItsSurfaceNeeds) {
    // arrange the factories and a recording extension, which is what linking the dev runtime installs (§12.1, AD-02)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    BinderRecorder recorder;
    InstalledRecorder installed(recorder);
    // act create a main window, whose stage lends its surface the moment it is wired (§6.3, §10.3)
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // assert the capture handles arrived with the tree, because a capture flushes the executor first (§6.3)
    EXPECT_NE(recorder.bound_root, nullptr);
    EXPECT_NE(recorder.bound_surface, nullptr);
    EXPECT_NE(recorder.bound_executor, nullptr);
    EXPECT_TRUE(recorder.bound_has_tree);
    // act close the window, which withdraws the handles with the tree it owned (§5.2)
    EXPECT_TRUE(application.destroy_window(handle));
    // assert no handle outlives the window, which keeps a later capture off a dead surface (§5.2)
    EXPECT_EQ(recorder.releases, 1);
    EXPECT_EQ(recorder.bound_surface, nullptr);
    EXPECT_EQ(recorder.bound_executor, nullptr);
}

TEST(MainWindow, ASceneSourceThatProducesNothingPresentsNothing) {
    // arrange a source that declines every frame, which is what an application with nothing to draw means (§6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::MainWindowConfig config;
    config.scene_source = [](const albor::WindowMetrics&, std::uint64_t) { return std::shared_ptr<const albor::FrameScene>{}; };
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, albor::RootBuilder{}, config);
    ASSERT_TRUE(handle.valid());
    // act pump two ticks, which the source declines (§6.1)
    application.pump();
    application.pump();
    // assert no frame was counted, because a tick with no scene presents nothing (§6.1)
    EXPECT_EQ(application.frame_count(handle), 0u);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ARetainedTreeSkipsATickThatChangedNothing) {
    // arrange a default window, because retained rendering is the normal policy (§6.1, AD-06)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // act pump three ticks against a tree nothing invalidated (§6.1)
    application.pump();
    application.pump();
    application.pump();
    // assert only the first built, because the scene was already current (§6.1, AD-06)
    EXPECT_EQ(application.frame_count(handle), 1u);
    // act invalidate the tree, which is what a settled binding or an animation does (§6.1, §7.3)
    application.stage(handle)->root().invalidate();
    application.pump();
    // assert the invalidated tick built again, because the policy is dirty and not off (§6.1)
    EXPECT_EQ(application.frame_count(handle), 2u);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AFrameHookRunsBetweenTheBuildAndTheSubmit) {
    // arrange a main window and a hook that records what it observed (§6.1, §10.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::MainWindowConfig config;
    config.always_render = true;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form(), config);
    ASSERT_TRUE(handle.valid());
    int runs = 0;
    EXPECT_TRUE(application.set_frame_hook(handle, [&runs] { runs++; }));
    // act pump two ticks, which continuous rendering presents twice (§6.1)
    application.pump();
    application.pump();
    // assert the hook ran once per presented frame, because it sits between build and submit (§6.1)
    EXPECT_EQ(runs, 2);
    EXPECT_EQ(application.frame_count(handle), 2u);
    // assert a window with no stage refuses the hook, because there is nothing to install it into (§6.1)
    const albor::WindowHandle plain = application.create_window(albor::WindowOptions{});
    ASSERT_TRUE(plain.valid());
    EXPECT_FALSE(application.set_frame_hook(plain, [] {}));
    // cleanup the application is a singleton, so both windows are torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
    EXPECT_TRUE(application.destroy_window(plain));
}

TEST(MainWindow, AHostObservesTheEventItsTreeAnswered) {
    // arrange a main window whose tree is a leaf that answers every event, and a host that watches (§8.3, AD-24)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, handled_form());
    ASSERT_TRUE(handle.valid());
    bool observed = false;
    bool saw_handled = false;
    application.set_input_handler([&](albor::WindowHandle source, const albor::Event& event) {
        // the host only answers for its own window, because another window is left alone (§5.2)
        if (source != handle)
            return;
        observed = true;
        // the routed copy carries the outcome, which is what a host reacts to imperatively (§8.3)
        saw_handled = event.handled;
    });
    // act raise a click on the window, which routes into the tree (§8.3)
    albor::Window* window = application.window(handle);
    ASSERT_NE(window, nullptr);
    albor::Event click;
    click.kind = albor::EventKind::PointerDown;
    window->on_platform_event(click);
    // assert the host saw the routed event and the tree's answer, because the stage reports before it returns (§8.3)
    EXPECT_TRUE(observed);
    EXPECT_TRUE(saw_handled);
    // cleanup the application is a singleton, so this window is torn down before the next test (§4.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWindowAddedWhileTheLoopRunsJoinsTheRun) {
    // arrange the factories and one main window (§4.1, §5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle first_handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(first_handle.valid());
    albor::WindowHandle second_handle;
    // act add a second window from a task, which is the on demand path a host drives (§4.1, §4.2)
    application.post([&] { second_handle = application.create_window(albor::WindowOptions{}, empty_form()); });
    application.pump();
    // assert the new window is wired and driven by the same pass that created it (§6.1, §4.1)
    ASSERT_TRUE(second_handle.valid());
    EXPECT_EQ(application.window_count(), 2u);
    EXPECT_EQ(application.frame_count(second_handle), 1u);
    // act close the first, which must leave the second running (§4.1)
    EXPECT_TRUE(application.destroy_window(first_handle));
    EXPECT_NE(application.window(second_handle), nullptr);
    application.stage(second_handle)->root().invalidate();
    application.pump();
    // assert the survivor is still driven, which is the whole claim of running until the last close (§4.1, §6.1)
    EXPECT_EQ(application.frame_count(second_handle), 2u);
    // act close the last one, which is what ends the run (§4.1)
    EXPECT_TRUE(application.destroy_window(second_handle));
    EXPECT_EQ(application.window_count(), 0u);
}

TEST(MainWindow, APointerExitEndsTheHoverTheWindowCanNoLongerFollow) {
    // arrange a main window whose tree owns one button, which is the control a hover names (§8.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    albor::RootBuilder form = [&hovered](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button, which is the only node under the pointer (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Hover");
        // the pointer is kept, because the assertion reads the hover the move sets (§8.3)
        hovered = button.get();
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which is what gives the button bounds to hover (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    ASSERT_NE(hovered, nullptr);
    // act move the pointer onto the button, which synthesizes its enter (§8.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    // assert the button holds the hover, so the exit below has a stale visual to end (§8.3)
    ASSERT_TRUE(hovered->hovered());
    // act the pointer leaves the window, which the platform reports because no move follows it (§5.3, §8.3)
    application.window(handle)->on_platform_pointer_exited();
    // assert the hover ended with the pointer, which is what a status readout was missing (§8.3)
    EXPECT_FALSE(hovered->hovered());
    // cleanup the window, which owns the tree the hover named (§5.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AHiddenWindowEndsTheHoverItCanNoLongerFollow) {
    // arrange a main window whose button is hovered while the window is still on screen (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    albor::RootBuilder form = [&hovered](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button, which is the only node under the pointer (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Hover");
        // the pointer is kept, because the assertion reads the hover the move sets (§8.3)
        hovered = button.get();
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which is what gives the button bounds to hover (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    ASSERT_NE(hovered, nullptr);
    // act move the pointer onto the button, which synthesizes its enter (§8.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    // assert the button holds the hover, so the hide below has a stale visual to end (§8.3)
    ASSERT_TRUE(hovered->hovered());
    // act hide the window, which no pointer can be over afterward (§5.1, §8.3)
    application.window(handle)->hide();
    // assert the hover ended with the surface, which keeps a shown window from painting a stale one (§8.3)
    EXPECT_FALSE(hovered->hovered());
    // cleanup the window, which owns the tree the hover named (§5.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ALeaveHandlerThatHidesItsWindowSettlesOnce) {
    // arrange a window whose only node hides the window when the pointer leaves it (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle handle;
    int leaves = 0;
    albor::RootBuilder form = [&application, &handle, &leaves](albor::BindingEngine&, albor::TextEngine&) {
        // the leaf hides the surface its own leave names, which is the hover popover idiom (§5.1, §8.3)
        return std::make_unique<LeaveRecordingLeaf>([&application, &handle] { application.window(handle)->hide(); }, leaves);
    };
    handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which is what gives the leaf bounds to hover (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    // act hover the leaf, then leave the window, which runs the hide from inside the exit (§8.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    application.window(handle)->on_platform_pointer_exited();
    // assert the hide did not re-enter the clear, because the chain emptied before the leave ran (§8.3)
    EXPECT_EQ(leaves, 1);
    EXPECT_FALSE(application.window(handle)->visible());
    // cleanup the window, which the hide left alive (§5.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ALeaveHandlerThatDestroysItsWindowWaitsForTheWalk) {
    // arrange a window whose only node destroys the window when the pointer leaves it (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle handle;
    int leaves = 0;
    albor::RootBuilder form = [&application, &handle, &leaves](albor::BindingEngine&, albor::TextEngine&) {
        // the leaf destroys the surface its own leave names, which a hover preview does when it commits (§5.1, §8.3)
        return std::make_unique<LeaveRecordingLeaf>([&application, &handle] { (void)application.destroy_window(handle); }, leaves);
    };
    handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which is what gives the leaf bounds to hover (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    // act hover the leaf, then leave the window, which asks for the teardown from inside the exit (§8.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    application.window(handle)->on_platform_pointer_exited();
    // assert the teardown is recorded rather than run, because the window is still on the stack (§4.2)
    EXPECT_EQ(leaves, 1);
    EXPECT_NE(application.window(handle), nullptr);
    // act pump, which applies the teardown the exit deferred (§4.2)
    application.pump();
    // assert the window and the tree it owned are gone (§5.2)
    EXPECT_EQ(application.window(handle), nullptr);
    EXPECT_EQ(application.window_count(), 0U);
}

TEST(MainWindow, ANativelyDismissedPopupReopensWithNoHover) {
    // arrange a main window and a popup whose button the pointer hovers (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::Button* hovered = nullptr;
    albor::RootBuilder form = [&hovered](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button, which is the only node under the pointer (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Pick");
        // the pointer is kept, because the assertion reads the hover the move sets (§8.3)
        hovered = button.get();
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle popup = application.open_popup(*application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, std::move(form), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    // the frame arranges the tree, which is what gives the button bounds to hover (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(popup);
    ASSERT_NE(stage, nullptr);
    ASSERT_NE(hovered, nullptr);
    // act hover the popup's button, which a dismissal must not leave painted (§8.3)
    const albor::Rect button_bounds = hovered->bounds();
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{button_bounds.x + button_bounds.width * 0.5f, button_bounds.y + button_bounds.height * 0.5f}};
    stage->deliver(move);
    ASSERT_TRUE(hovered->hovered());
    // act dismiss the surface natively, which is the path a compositor and the system take (§5.1, §5.2)
    application.window(popup)->on_platform_closed();
    // assert the dismissal ended the hover while the stage the reopen needs survived (§5.1, §8.3)
    EXPECT_FALSE(hovered->hovered());
    application.show_popup(popup);
    // assert the reopened surface paints no hover the pointer never came back to (§8.3)
    EXPECT_FALSE(hovered->hovered());
    // cleanup the popup and its owner (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, APopupPressThatClosesTheSurfaceDoesNotKeepTheNextPress) {
    // arrange a main window and a popup whose own press hides it (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    albor::WindowHandle popup;
    int deliveries = 0;
    albor::RootBuilder builder = [&application, &popup, &deliveries](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<PopupClosingLeaf>(application, popup, deliveries); };
    popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, std::move(builder), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::WindowStage* stage = application.stage(popup);
    ASSERT_NE(stage, nullptr);
    // act press the popup, which commits and hides the surface from inside its dispatch (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the press closed the surface and did not leave a capture behind (§8.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(deliveries, 1);
    EXPECT_FALSE(application.window(popup)->visible());
    // act reopen and press again, which a stale capture would swallow (§8.3)
    application.show_popup(popup);
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(second);
    // assert the reopened surface accepted the second press (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(deliveries, 2);
    // cleanup the popup and the owner (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AModalPressThatOpensADialogDoesNotKeepTheNextPress) {
    // arrange a parent whose tree owns the control that opens a window modal dialog (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    albor::WindowHandle dialog;
    int activations = 0;
    albor::RootBuilder opener = [&application, &parent, &dialog, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns one identifiable button, which is the control the press runs (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the identity is what the close returns the focus to (AD-11)
        button->set_explicit_id("open");
        // the press opens the dialog from inside its own dispatch, which is the regression (§5.1)
        button->set_on_click([&application, &parent, &dialog, &activations] {
            activations++;
            albor::WindowOptions dialog_options;
            dialog_options.role = albor::WindowRole::Dialog;
            dialog_options.modality = albor::Modality::WindowModal;
            dialog_options.title = "Dialog";
            dialog_options.parent = parent;
            dialog = application.create_window(dialog_options, empty_form());
        });
        column->add_child(std::move(button));
        return column;
    };
    parent = application.create_window(albor::WindowOptions{}, opener);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives the button bounds to press (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(parent);
    ASSERT_NE(stage, nullptr);
    // act press the button, which opens the modal dialog and never sees its release (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the press ran the control and the dialog took the interaction (§5.1)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(activations, 1);
    ASSERT_TRUE(dialog.valid());
    // act close the dialog, which returns the interaction to the parent (§5.1)
    EXPECT_TRUE(application.destroy_window(dialog));
    // act press the control again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(second);
    // assert the parent accepted the second press, because the modal ended the first drag (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(activations, 2);
    // cleanup the parent, which owns the dialog the second press opened (§5.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AnApplicationModalWindowThatOpensFromAPressDoesNotKeepTheNextPress) {
    // arrange a parent whose control opens an application modal window with the ordinary role (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    albor::WindowHandle modal;
    int activations = 0;
    albor::RootBuilder opener = [&application, &parent, &modal, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the control whose press opens the modal (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the press opens the modal from inside its own dispatch, which is the regression (§5.1)
        button->set_on_click([&application, &parent, &modal, &activations] {
            activations++;
            albor::WindowOptions modal_options;
            modal_options.modality = albor::Modality::ApplicationModal;
            modal_options.title = "Modal";
            modal_options.parent = parent;
            modal = application.create_window(modal_options, empty_form());
        });
        column->add_child(std::move(button));
        return column;
    };
    parent = application.create_window(albor::WindowOptions{}, opener);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives the button bounds to press (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(parent);
    ASSERT_NE(stage, nullptr);
    // act press the button, which opens the application modal window and never sees its release (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the press ran the control and the modal window was created (§5.1)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(activations, 1);
    ASSERT_TRUE(modal.valid());
    // act close the modal window, which returns the interaction to the parent (§5.1)
    EXPECT_TRUE(application.destroy_window(modal));
    // act press the control again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(second);
    // assert the parent accepted the second press, because the modal ended the first drag (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(activations, 2);
    // cleanup the parent, which owns the modal the second press opened (§5.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AnApplicationModalDialogEndsTheDragOfEveryBlockedWindow) {
    // arrange two windows whose presses each arm a drag before an application modal opens (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle first;
    albor::WindowHandle second;
    albor::WindowHandle modal;
    int first_activations = 0;
    int second_activations = 0;
    albor::RootBuilder first_form = [&first_activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns one control, whose presses the test counts (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "First");
        button->set_on_click([&first_activations] { first_activations++; });
        column->add_child(std::move(button));
        return column;
    };
    albor::RootBuilder second_form = [&application, &second, &modal, &second_activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the control that opens the modal over every window (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Second");
        button->set_on_click([&application, &second, &modal, &second_activations] {
            second_activations++;
            albor::WindowOptions modal_options;
            modal_options.role = albor::WindowRole::Dialog;
            modal_options.modality = albor::Modality::ApplicationModal;
            modal_options.title = "Modal";
            modal_options.parent = second;
            modal = application.create_window(modal_options, empty_form());
        });
        column->add_child(std::move(button));
        return column;
    };
    first = application.create_window(albor::WindowOptions{}, first_form);
    second = application.create_window(albor::WindowOptions{}, second_form);
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    // the frame arranges both trees, which gives each button bounds to press (§8.2, §8.3)
    application.pump();
    albor::WindowStage* first_stage = application.stage(first);
    albor::WindowStage* second_stage = application.stage(second);
    ASSERT_NE(first_stage, nullptr);
    ASSERT_NE(second_stage, nullptr);
    // act press the first control, which arms a drag that no release will end (§8.3)
    albor::Event first_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    first_stage->deliver(first_press);
    EXPECT_TRUE(first_press.handled);
    EXPECT_EQ(first_activations, 1);
    // act press the second control, which opens the modal over both windows (§5.1)
    albor::Event second_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    second_stage->deliver(second_press);
    EXPECT_TRUE(second_press.handled);
    EXPECT_EQ(second_activations, 1);
    ASSERT_TRUE(modal.valid());
    // act close the modal, which returns the interaction to both windows (§5.1)
    EXPECT_TRUE(application.destroy_window(modal));
    // act press each control again, which a stale capture would swallow (§8.3)
    albor::Event first_again{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    first_stage->deliver(first_again);
    albor::Event second_again{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    second_stage->deliver(second_again);
    // assert every blocked window ended its drag, not only the one that opened the modal (§8.3)
    EXPECT_TRUE(first_again.handled);
    EXPECT_EQ(first_activations, 2);
    EXPECT_TRUE(second_again.handled);
    EXPECT_EQ(second_activations, 2);
    // cleanup both windows, which own the modal the second press opened (§5.1)
    EXPECT_TRUE(application.destroy_window(first));
    EXPECT_TRUE(application.destroy_window(second));
}

TEST(MainWindow, AFilePanelPressDoesNotKeepTheNextPress) {
    // arrange a parent whose control opens a native file panel from its press (§5.3, §8.3)
    InstalledScope scope;
    albor::headless::reset_file_dialogs();
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    int activations = 0;
    albor::RootBuilder opener = [&application, &parent, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the control that runs the panel (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the press runs the panel synchronously, which is the regression (§5.3)
        button->set_on_click([&application, &parent, &activations] {
            activations++;
            albor::OpenFileOptions options;
            options.parent = parent;
            options.title = "Open";
            (void)application.open_file(options);
        });
        column->add_child(std::move(button));
        return column;
    };
    parent = application.create_window(albor::WindowOptions{}, opener);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives the button bounds to press (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(parent);
    ASSERT_NE(stage, nullptr);
    // act press the button, which opens the panel and never sees its release (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the press ran the control and the panel opened (§5.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(activations, 1);
    EXPECT_EQ(albor::headless::file_dialog_count(), 1U);
    // act press the control again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(second);
    // assert the parent accepted the second press, because the panel ended the first drag (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(activations, 2);
    // cleanup the parent, which owns nothing after the panel returns (§5.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AFilePanelSavePressDoesNotKeepTheNextPress) {
    // arrange a parent whose control opens a native save panel from its press (§5.3, §8.3)
    InstalledScope scope;
    albor::headless::reset_file_dialogs();
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    int activations = 0;
    albor::RootBuilder opener = [&application, &parent, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the control that runs the panel (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Save");
        // the press runs the panel synchronously, which is the regression (§5.3)
        button->set_on_click([&application, &parent, &activations] {
            activations++;
            albor::SaveFileOptions options;
            options.parent = parent;
            options.title = "Save";
            options.default_name = "untitled.cir";
            (void)application.save_file(options);
        });
        column->add_child(std::move(button));
        return column;
    };
    parent = application.create_window(albor::WindowOptions{}, opener);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives the button bounds to press (§8.2, §8.3)
    application.pump();
    albor::WindowStage* stage = application.stage(parent);
    ASSERT_NE(stage, nullptr);
    // act press the button, which opens the panel and never sees its release (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the press ran the control and the save panel opened (§5.3)
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(activations, 1);
    EXPECT_EQ(albor::headless::file_dialog_count(), 1U);
    EXPECT_TRUE(albor::headless::last_file_dialog_was_save());
    // act press the control again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(second);
    // assert the parent accepted the second press, because the panel ended the first drag (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(activations, 2);
    // cleanup the parent, which owns nothing after the panel returns (§5.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AFocusLossCancelsTheDragWithCaptureLost) {
    // arrange a window whose leaf owns a press, which is the drag focus loss interrupts (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle owner;
    int cancels = 0;
    albor::PointerCancelReason reason = albor::PointerCancelReason::Escape;
    albor::RootBuilder builder = [&cancels, &reason](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<CancelRecordingLeaf>(cancels, reason); };
    owner = application.create_window(albor::WindowOptions{}, builder);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(owner);
    ASSERT_NE(stage, nullptr);
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    ASSERT_TRUE(press.handled);
    // act the platform reports the window lost key status (§5.3)
    application.window(owner)->on_platform_focus_lost();
    // assert the captured leaf was told once with the interaction loss it cannot release (§8.3)
    EXPECT_EQ(cancels, 1);
    EXPECT_EQ(reason, albor::PointerCancelReason::CaptureLost);
    // act press again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{7.0f, 7.0f}};
    stage->deliver(second);
    // assert the next press reached the leaf, so the cancel cleared the drag (§8.3)
    EXPECT_TRUE(second.handled);
    // cleanup the window, which owns the cancelled drag (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AHiddenWindowCancelsTheDragWithWindowHidden) {
    // arrange a window whose leaf owns a press, which hiding takes away (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle owner;
    int cancels = 0;
    albor::PointerCancelReason reason = albor::PointerCancelReason::Escape;
    albor::RootBuilder builder = [&cancels, &reason](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<CancelRecordingLeaf>(cancels, reason); };
    owner = application.create_window(albor::WindowOptions{}, builder);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(owner);
    ASSERT_NE(stage, nullptr);
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    ASSERT_TRUE(press.handled);
    // act the window leaves the screen, which no release can follow (§5.1)
    application.window(owner)->hide();
    // assert the captured leaf was told once with the hidden surface it belonged to (§8.3)
    EXPECT_EQ(cancels, 1);
    EXPECT_EQ(reason, albor::PointerCancelReason::WindowHidden);
    // act press again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{7.0f, 7.0f}};
    stage->deliver(second);
    // assert the next press reached the leaf, so the cancel cleared the drag (§8.3)
    EXPECT_TRUE(second.handled);
    // cleanup the hidden window, which owns the cancelled drag (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AClosedPopupCancelsTheDragWithWindowHidden) {
    // arrange an owner and a popup whose leaf claims a drag (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    application.pump();
    int cancels = 0;
    albor::PointerCancelReason reason = albor::PointerCancelReason::Escape;
    albor::RootBuilder builder = [&cancels, &reason](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<CancelRecordingLeaf>(cancels, reason); };
    const albor::WindowHandle popup = application.open_popup(*application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, std::move(builder), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::WindowStage* stage = application.stage(popup);
    ASSERT_NE(stage, nullptr);
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    ASSERT_TRUE(press.handled);
    // act the popup closes while the drag is live, which hides the surface it belonged to (§5.1)
    application.close_popup(popup);
    // assert the captured leaf was told once with the hidden surface reason (§8.3)
    EXPECT_EQ(cancels, 1);
    EXPECT_EQ(reason, albor::PointerCancelReason::WindowHidden);
    // cleanup the popup and the owner (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AFilePanelOpenedDuringADragCancelsIt) {
    // arrange a leaf that claims a press and opens a native panel on the first move (§5.3, §8.3)
    class PanelOpeningLeaf final : public albor::UiNode
    {
    public:
        PanelOpeningLeaf(albor::Application& application, albor::WindowHandle& owner, int& cancels, int& presses, albor::PointerCancelReason& reason) :
            m_application(application), m_owner(owner), m_cancels(cancels), m_presses(presses), m_reason(reason) {}

        void measure(const albor::SizeConstraints& constraints, albor::Size& out_size) override {
            // the leaf fills the offer, because the extent is not what this suite is about (§8.2)
            out_size = constraints.constrain(albor::Size{50.0f, 50.0f});
            m_measured_size = out_size;
        }

        [[nodiscard]] bool hit_test(albor::Point) const override {
            // every press lands on the leaf, which is the drag target under test (§8.3)
            return true;
        }

        void dispatch_event(albor::Event& event) override {
            // a press claims the drag, which is what puts the capture on this leaf (§8.3)
            if (event.kind == albor::EventKind::PointerDown) {
                m_presses++;
                m_pressed = true;
                event.handled = true;
                return;
            }
            // the first move opens the panel while the capture is alive, which is the regression (§5.3)
            if (event.kind == albor::EventKind::PointerMove && m_pressed && !m_opened) {
                m_opened = true;
                albor::OpenFileOptions options;
                options.parent = m_owner;
                (void)m_application.open_file(options);
                event.handled = true;
                return;
            }
            // the cancel the panel triggers is counted with its reason, because it must arrive exactly once (§8.3)
            if (event.kind == albor::EventKind::PointerCancel) {
                m_cancels++;
                m_reason = event.cancel_reason;
                m_pressed = false;
                event.handled = true;
            }
        }

    private:
        // the application that owns the panel and the window (§5.1)
        albor::Application& m_application;

        // the handle the panel is parented to, which the test assigns after creation (§5.1)
        albor::WindowHandle& m_owner;

        // how many cancels reached the leaf, which proves the drag ended (§8.3)
        int& m_cancels;

        // how many presses reached the leaf, which proves the next one was not swallowed (§8.3)
        int& m_presses;

        // the reason the last cancel named, which the panel path asserts (§8.3)
        albor::PointerCancelReason& m_reason;

        // whether a press holds the drag that opens the panel (§8.3)
        bool m_pressed = false;

        // whether the panel already opened, so it runs once (§5.3)
        bool m_opened = false;
    };
    InstalledScope scope;
    albor::headless::reset_file_dialogs();
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle owner;
    int cancels = 0;
    int presses = 0;
    albor::PointerCancelReason reason = albor::PointerCancelReason::Escape;
    albor::RootBuilder builder = [&application, &owner, &cancels, &presses, &reason](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<PanelOpeningLeaf>(application, owner, cancels, presses, reason); };
    owner = application.create_window(albor::WindowOptions{}, builder);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(owner);
    ASSERT_NE(stage, nullptr);
    // act press the leaf, which arms the capture the panel will take away (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    EXPECT_TRUE(press.handled);
    EXPECT_EQ(presses, 1);
    // act move while captured, which opens the panel and asks the stage to cancel the drag (§5.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{6.0f, 6.0f}};
    stage->deliver(move);
    // assert the captured leaf was told once with the interaction loss and the panel took it (§8.3)
    EXPECT_EQ(cancels, 1);
    EXPECT_EQ(reason, albor::PointerCancelReason::CaptureLost);
    EXPECT_EQ(albor::headless::file_dialog_count(), 1U);
    // act press again, which a stale capture would swallow (§8.3)
    albor::Event second{.kind = albor::EventKind::PointerDown, .position = albor::Point{7.0f, 7.0f}};
    stage->deliver(second);
    // assert the next press reached the leaf, so the cancel cleared the drag (§8.3)
    EXPECT_TRUE(second.handled);
    EXPECT_EQ(presses, 2);
    // cleanup the window, which owns nothing after the panel returns (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AStalePortableParentIsRefusedRatherThanMadeTopLevel) {
    // arrange a window whose owner is destroyed before the child is requested (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    ASSERT_TRUE(application.destroy_window(owner));
    albor::WindowOptions child;
    child.title = "stale-parent-child";
    child.parent = owner;
    // act create the child through the portable parent handle, which now names nothing (§5.1)
    const albor::WindowHandle stale = application.create_window(child, empty_form());
    // assert the orphan was refused instead of being created as a top level window (§5.1)
    EXPECT_FALSE(stale.valid());
    EXPECT_EQ(application.window_count(), 0u);
}

TEST(MainWindow, AWindowClosedDuringAFrameIsTornDownAfterThePass) {
    // arrange the factories and one main window whose tree closes itself on its first measure (§4.2, §6.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle self_closing;
    albor::RootBuilder builder = [&self_closing, &application](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<SelfClosingLeaf>(self_closing, application); };
    bool closing_saw_tree = false;
    application.set_closing_handler([&](albor::WindowHandle closing) { closing_saw_tree = closing_saw_tree || application.root(closing) != nullptr; });
    // act create the window and pump it, which asks for its own teardown from inside the pass (§4.2)
    self_closing = application.create_window(albor::WindowOptions{}, builder);
    ASSERT_TRUE(self_closing.valid());
    application.pump();
    application.set_closing_handler({});
    // assert the window is gone, because the teardown was deferred to the end of the pass (§4.2)
    EXPECT_EQ(application.window(self_closing), nullptr);
    EXPECT_EQ(application.window_count(), 0u);
    EXPECT_EQ(application.stage(self_closing), nullptr);
    EXPECT_TRUE(closing_saw_tree);
}

TEST(MainWindow, ANativePopupOpensOverItsOwnerAndReopens) {
    // arrange a main window whose root anchors a native popup (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    ASSERT_NE(application.root(handle), nullptr);
    int dismissals = 0;
    // act open a transient surface with its own empty tree (§5.1)
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<albor::ColumnLayout>(); }, albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(application.window(popup), nullptr);
    // assert the surface is a popup over the owner, sized for the card plus its cast inset (§5.1, §6.2)
    EXPECT_EQ(application.window(popup)->options().role, albor::WindowRole::Popup);
    EXPECT_EQ(application.window(popup)->options().parent, handle);
    EXPECT_EQ(application.window(popup)->options().native_parent, application.window(handle)->native_window_handle());
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.width, 240.0f + albor::POPUP_CONTENT_INSET * 2.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.height, 120.0f + albor::POPUP_CONTENT_INSET * 2.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().content_inset, albor::POPUP_CONTENT_INSET);
    EXPECT_FLOAT_EQ(application.window(popup)->options().anchor.x, 10.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().anchor.y, 20.0f);
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(application.window_count(), 2u);
    // act hide and show the retained surface, which is the cheap reopen path (§5.1)
    application.close_popup(popup);
    EXPECT_FALSE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 0);
    application.show_popup(popup);
    EXPECT_TRUE(application.window(popup)->visible());
    // act report a native dismissal, which hides the surface but keeps its tree (§5.1)
    application.window(popup)->on_platform_closed();
    EXPECT_EQ(dismissals, 1);
    EXPECT_NE(application.window(popup), nullptr);
    EXPECT_FALSE(application.window(popup)->visible());
    // assert the retained surface is still reopenable after the dismissal (§5.1)
    application.show_popup(popup);
    EXPECT_TRUE(application.window(popup)->visible());
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_EQ(application.window(popup), nullptr);
    EXPECT_TRUE(application.destroy_window(handle));
    EXPECT_EQ(application.window_count(), 0u);
}

TEST(MainWindow, APopupContentIsInsetByTheCastMargin) {
    // arrange a popup opened over a window, whose content the card margin insets (§5.2, §6.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<albor::ColumnLayout>(); }, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    // act the frame arranges the popup tree, which is what places the card inside the surface (§8.2)
    application.pump();
    albor::UiNode* wrapper = application.root(popup);
    ASSERT_NE(wrapper, nullptr);
    ASSERT_EQ(wrapper->children().size(), 1u);
    // assert the wrapper fills the window while the card sits one inset inside it (§6.2)
    EXPECT_FLOAT_EQ(wrapper->bounds().width, 240.0f + albor::POPUP_CONTENT_INSET * 2.0f);
    EXPECT_FLOAT_EQ(wrapper->bounds().height, 120.0f + albor::POPUP_CONTENT_INSET * 2.0f);
    const albor::Rect card = wrapper->children().front()->bounds();
    EXPECT_FLOAT_EQ(card.x, albor::POPUP_CONTENT_INSET);
    EXPECT_FLOAT_EQ(card.y, albor::POPUP_CONTENT_INSET);
    EXPECT_FLOAT_EQ(card.width, 240.0f);
    EXPECT_FLOAT_EQ(card.height, 120.0f);
    // assert the popup reports the translucent surface its clear follows (§5.2, §6.2)
    EXPECT_TRUE(application.window(popup)->metrics().translucent);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupWithNoBuilderBuildsAnEmptyTree) {
    // arrange a popup opened with no builder, which a control that has nothing to show asks for (§8.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{80.0f, 40.0f}, albor::PopupRootBuilder{}, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    // act assert the surface exists with an empty tree rather than no tree (§5.1)
    EXPECT_TRUE(popup.valid());
    EXPECT_NE(application.root(popup), nullptr);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ATranslucentPopupKeepsItsClearAfterABackgroundWrite) {
    // arrange a popup whose surface presents alpha and an ordinary window that owns its pixels (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{240.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::WindowStage* popup_stage = application.stage(popup);
    ASSERT_NE(popup_stage, nullptr);
    // act assert the popup clears transparent, because the scene paints the card and its cast (§5.2, §6.2)
    EXPECT_FLOAT_EQ(popup_stage->background().alpha, 0.0f);
    // act the colour a themed surface writes is applied, which a scheme change does (§6.1, §8.4)
    application.set_window_background(popup, albor::Color::rgb(0.2f, 0.3f, 0.4f));
    // assert the popup still clears transparent, because a plate colour would square its corners (§5.2)
    EXPECT_FLOAT_EQ(popup_stage->background().alpha, 0.0f);
    // assert an ordinary window keeps and replaces its configured clear (§6.1)
    albor::WindowStage* owner_stage = application.stage(handle);
    ASSERT_NE(owner_stage, nullptr);
    EXPECT_FLOAT_EQ(owner_stage->background().alpha, 1.0f);
    application.set_window_background(handle, albor::Color::rgb(0.2f, 0.3f, 0.4f));
    EXPECT_EQ(owner_stage->background(), albor::Color::rgb(0.2f, 0.3f, 0.4f));
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupShadowIsRecomputedOnceAfterItsFirstFrame) {
    // arrange a popup stage over a platform that records the recomputes, which is the window server contract (§5.2)
    InstalledScope scope;
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-shadow";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported.translucent = true;
    native->window_server_shadow = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    const std::unique_ptr<albor::RendererBackend> renderer = albor::create_renderer_backend();
    ASSERT_NE(renderer, nullptr);
    TestTextEngine text;
    albor::WindowStage stage(window, *renderer, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act the first frame lands, which is the shape the window server shadows (§5.2)
    stage.run_frame(window);
    // assert the shadow was recomputed once the frame was presented (§5.2)
    EXPECT_EQ(native->shadow_invalidations, 1u);
    // act a clean tick presents nothing, so the shadow is not recomputed again (§6.1)
    stage.run_frame(window);
    EXPECT_EQ(native->shadow_invalidations, 1u);
    // act a resize changes the shape, which needs a new recompute after the next frame (§5.2)
    stage.resized(*renderer, window);
    stage.request_full_frame();
    for (int tick = 0; tick < 50 && native->shadow_invalidations < 2; tick++) {
        // the next tick submits the rebuilt frame, which the executor may still be executing (§6.1)
        stage.run_frame(window);
        // the loop yields so the render thread can finish the frame (§6.1)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(native->shadow_invalidations, 2u);
    // act a retained surface is re-shown, which needs the shadow recomputed from its next frame (§5.2)
    stage.rearm_popup_shadow();
    stage.request_full_frame();
    for (int tick = 0; tick < 50 && native->shadow_invalidations < 3; tick++) {
        // the next tick submits the re-shown frame, which the executor may still be executing (§6.1)
        stage.run_frame(window);
        // the loop yields so the render thread can finish the frame (§6.1)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(native->shadow_invalidations, 3u);
}

TEST(MainWindow, AStaleSurfaceIsRepairedBeforeTheFrameIsRebuilt) {
    // arrange a surface that never adopted the window extent, which a refused resize leaves behind (§6.1)
    InstalledScope scope;
    class StaleSurface final : public albor::RenderSurface
    {
    public:
        // the surface starts at the stale extent and adopts the resize it is given (§6.1)
        explicit StaleSurface(albor::WindowMetrics metrics) :
            m_metrics(std::move(metrics)), m_recorder(m_metrics) {}

        [[nodiscard]] bool valid() const override { return true; }

        [[nodiscard]] const albor::WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const albor::WindowMetrics& metrics) override { m_metrics = metrics; }

        albor::RenderContext& begin_frame() override { return m_recorder; }

        void end_frame() override {}

        [[nodiscard]] std::vector<std::uint8_t> read_pixels() const override { return {}; }

    private:
        // the extent the surface presents at (§6.1)
        albor::WindowMetrics m_metrics;

        // the recorder the frame opens, which the double backend never draws through (§6.2)
        albor::SceneRecorder m_recorder;
    };
    class StaleBackend final : public albor::RendererBackend
    {
    public:
        // the surface the stage repairs, which the test reads back (§6.1)
        StaleSurface* surface = nullptr;

        // how many resizes and presents the backend saw (§6.1)
        std::size_t resizes = 0;
        std::size_t presented = 0;

        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics&) override {
            // the surface starts at the stale extent, which the first scene cannot present at (§6.1)
            auto created = std::make_unique<StaleSurface>(albor::WindowMetrics::from_logical(albor::Size{100.0f, 100.0f}, 1.0f));
            surface = created.get();
            return created;
        }

        void resize_surface(albor::RenderSurface& resized, const albor::WindowMetrics& metrics) override {
            resizes++;
            resized.resize(metrics);
        }

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override {
            presented++;
            return albor::FrameOutcome::Presented;
        }
    };
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "stale-surface";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
    native->reported.translucent = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    StaleBackend backend;
    TestTextEngine text;
    albor::WindowStage stage(window, backend, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    ASSERT_NE(backend.surface, nullptr);
    // act the first frame is built at the window metrics while the surface reports its old extent (§6.1)
    stage.run_frame(window);
    EXPECT_EQ(backend.presented, 0u);
    // act the drop is reported by the render thread, which the next tick reads and repairs (§6.1, D9.1)
    for (int tick = 0; tick < 200 && backend.presented == 0; tick++) {
        // the tick reads the flag the render thread sets, which a short wait lets it publish (§6.1)
        stage.run_frame(window);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // assert the repair resized the surface once and the frame it rebuilt presented (§6.1)
    EXPECT_EQ(backend.resizes, 1u);
    EXPECT_EQ(backend.presented, 1u);
}

TEST(MainWindow, AStageThatNeverWiredPresentsNoAlpha) {
    // arrange a backend that refuses every surface, which a device that could not come up leaves behind (§6.2)
    class RefusingBackend final : public albor::RendererBackend
    {
    public:
        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics&) override { return nullptr; }

        void resize_surface(albor::RenderSurface&, const albor::WindowMetrics&) override {}

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override { return albor::FrameOutcome::Presented; }
    };
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-unwired";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    RefusingBackend backend;
    TestTextEngine text;
    // act
    albor::WindowStage stage(window, backend, text, empty_form(), albor::MainWindowConfig{});
    // assert a stage with no surface presents nothing, so it carries no alpha and draws no frame (§6.2)
    EXPECT_FALSE(stage.wired());
    EXPECT_FALSE(stage.translucent());
    // act an automation visibility update reaches an unwired stage, which has no surface to publish (§10.3)
    stage.set_automation_visible(true);
    // assert the stage stays unwired, because a refused surface never became a publication target (§6.2)
    EXPECT_FALSE(stage.wired());
}

TEST(MainWindow, ASurfaceThatRefusesTheRepairEndsTheTick) {
    // arrange a surface that keeps its stale extent whatever it is told, which a refused resize leaves behind (§6.1)
    InstalledScope scope;
    class StubbornSurface final : public albor::RenderSurface
    {
    public:
        explicit StubbornSurface(albor::WindowMetrics metrics) :
            m_metrics(std::move(metrics)), m_recorder(m_metrics) {}

        [[nodiscard]] bool valid() const override { return true; }

        [[nodiscard]] const albor::WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const albor::WindowMetrics&) override {}

        albor::RenderContext& begin_frame() override { return m_recorder; }

        void end_frame() override {}

        [[nodiscard]] std::vector<std::uint8_t> read_pixels() const override { return {}; }

    private:
        // the extent the surface keeps, which no resize replaces (§6.1)
        albor::WindowMetrics m_metrics;

        // the recorder the frame opens, which the double backend never draws through (§6.2)
        albor::SceneRecorder m_recorder;
    };
    class StubbornBackend final : public albor::RendererBackend
    {
    public:
        // how many repairs the backend was asked for, which the stage's early return bounds (§6.1)
        std::size_t resizes = 0;

        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics&) override { return std::make_unique<StubbornSurface>(albor::WindowMetrics::from_logical(albor::Size{100.0f, 100.0f}, 1.0f)); }

        void resize_surface(albor::RenderSurface& surface, const albor::WindowMetrics& metrics) override {
            resizes++;
            surface.resize(metrics);
        }

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override { return albor::FrameOutcome::Presented; }
    };
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-stubborn";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
    native->reported.translucent = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    StubbornBackend backend;
    TestTextEngine text;
    albor::WindowStage stage(window, backend, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act the first frame is dropped at stale metrics, and the repair that follows cannot move the surface (§6.1)
    stage.run_frame(window);
    for (int tick = 0; tick < 50 && backend.resizes == 0; tick++) {
        stage.run_frame(window);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // assert the repair was attempted and the tick ended without building a second frame (§6.1)
    EXPECT_GE(backend.resizes, 1U);
    EXPECT_EQ(stage.frame_count(), 1U);
}

TEST(MainWindow, AStageFollowsTheGrantAResizeReports) {
    // arrange a popup surface that starts opaque, which a compositor may grant alpha to later (§5.2)
    InstalledScope scope;
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-grant";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    const std::unique_ptr<albor::RendererBackend> renderer = albor::create_renderer_backend();
    ASSERT_NE(renderer, nullptr);
    TestTextEngine text;
    albor::WindowStage stage(window, *renderer, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act assert the opaque grant keeps the configured clear (§6.1)
    EXPECT_FLOAT_EQ(stage.background().alpha, 1.0f);
    // act the surface reports alpha after the resize, which a renewed swapchain does (§5.2)
    native->reported.translucent = true;
    window.on_platform_resize(native->reported);
    stage.resized(*renderer, window);
    // assert the clear is derived again, so the popup does not keep an opaque plate (§5.2)
    EXPECT_FLOAT_EQ(stage.background().alpha, 0.0f);
}

TEST(MainWindow, APopupShadowWaitsForAPresentedFrame) {
    // arrange a backend that refuses the first frame, which is the surface that keeps no target (§6.1)
    InstalledScope scope;
    class RefusingFirstFrameBackend final : public albor::RendererBackend
    {
    public:
        // the real backend the double forwards every frame to after the refusal (§6.3)
        std::unique_ptr<albor::RendererBackend> inner = albor::create_renderer_backend();

        // whether the first frame was already refused (§6.1)
        bool refused = false;

        [[nodiscard]] bool ready() const override { return inner != nullptr && inner->ready(); }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle handle, const albor::WindowMetrics& metrics) override { return inner->create_surface(handle, metrics); }

        void resize_surface(albor::RenderSurface& surface, const albor::WindowMetrics& metrics) override { inner->resize_surface(surface, metrics); }

        albor::FrameOutcome execute_frame(albor::RenderSurface& surface, const albor::FrameScene& scene) override {
            // the first frame is refused, which the executor reports without presenting it (§6.1)
            if (!refused) {
                refused = true;
                return albor::FrameOutcome::RefusedNoRetention;
            }
            // later frames present, which is what the ui thread's full rebuild asks for (§6.1)
            return inner->execute_frame(surface, scene);
        }
    };
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-shadow-refused";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported.translucent = true;
    native->window_server_shadow = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    RefusingFirstFrameBackend backend;
    ASSERT_NE(backend.inner, nullptr);
    TestTextEngine text;
    albor::WindowStage stage(window, backend, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act the first frame is refused, so nothing presented and no shadow can be read from it (§5.2)
    stage.run_frame(window);
    EXPECT_EQ(native->shadow_invalidations, 0u);
    // act the refusal asks for a full rebuild, which the next tick has to build even while the tree is clean (§6.1)
    stage.request_full_frame();
    for (int tick = 0; tick < 50 && native->shadow_invalidations == 0; tick++) {
        // the next tick submits the rebuilt frame, which the executor may still be executing (§6.1)
        stage.run_frame(window);
        // the loop yields so the render thread can finish the frame (§6.1)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // assert exactly one shadow recompute followed the presented rebuild (§5.2)
    EXPECT_EQ(native->shadow_invalidations, 1u);
}

TEST(MainWindow, AnOrdinaryWindowNeverInvalidatesAPopupShadow) {
    // arrange an ordinary window stage over the same recording platform (§5.2)
    InstalledScope scope;
    albor::WindowOptions options;
    options.title = "normal-shadow";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    const std::unique_ptr<albor::RendererBackend> renderer = albor::create_renderer_backend();
    ASSERT_NE(renderer, nullptr);
    TestTextEngine text;
    albor::WindowStage stage(window, *renderer, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act
    stage.run_frame(window);
    // assert no popup shadow is recomputed, because an ordinary window has none (§5.2)
    EXPECT_EQ(native->shadow_invalidations, 0u);
}

TEST(MainWindow, APopupReservesTheCastMarginItsCardRequests) {
    // arrange a popup whose card asks for more room than the platform reserves (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // act
    const albor::WindowHandle popup = application.open_popup_with_inset(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 100.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {}, 60.0f);
    ASSERT_TRUE(popup.valid());
    // assert the larger of the platform margin and the card margin is the one the surface holds (§5.2)
    EXPECT_FLOAT_EQ(application.window(popup)->options().content_inset, 60.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.width, 160.0f + 120.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.height, 100.0f + 120.0f);
    // act the frame arranges the padded tree, which places the card in the margin (§8.2)
    application.pump();
    albor::UiNode* wrapper = application.root(popup);
    ASSERT_NE(wrapper, nullptr);
    ASSERT_EQ(wrapper->children().size(), 1U);
    // assert the card sits one requested margin inside the surface (§6.2)
    EXPECT_EQ(wrapper->children().front()->bounds(), albor::Rect::from_origin_size(albor::Point{60.0f, 60.0f}, albor::Size{160.0f, 100.0f}));
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupOnAnOpaqueSurfaceReservesNoCastMargin) {
    // arrange a platform whose popup visual cannot present alpha, which is the X11 path until #290 (§5.2)
    InstalledScope scope;
    albor::set_platform_window_factory([](const albor::WindowOptions& options) -> std::unique_ptr<albor::PlatformWindow> {
        auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
        platform->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
        platform->presents_alpha = false;
        platform->inset = 0.0f;
        return platform;
    });
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // act a card asks for a cast margin, which an opaque surface cannot show (§5.2)
    const albor::WindowHandle popup = application.open_popup_with_inset(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 100.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {}, 60.0f);
    // assert the platform margin stands and the card margin is dropped, because the surface is opaque (§5.2)
    ASSERT_TRUE(popup.valid());
    EXPECT_FLOAT_EQ(application.window(popup)->options().content_inset, 0.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.width, 160.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.height, 100.0f);
    // assert the popup clears with the opaque fallback, because its surface reports no alpha (§6.1)
    albor::WindowStage* stage = application.stage(popup);
    ASSERT_NE(stage, nullptr);
    EXPECT_FLOAT_EQ(stage->background().alpha, 1.0f);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupLeavesItsCastToAWindowServerShadow) {
    // arrange a platform whose window server shadows the panel and reserves no inset, which is the appkit contract (§5.2)
    InstalledScope scope;
    std::vector<ShadowRecordingPlatformWindow*> created;
    albor::set_platform_window_factory([&created](const albor::WindowOptions& options) -> std::unique_ptr<albor::PlatformWindow> {
        auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
        platform->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
        platform->reported.translucent = options.role == albor::WindowRole::Popup;
        platform->window_server_shadow = true;
        created.push_back(platform.get());
        return platform;
    });
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // arrange a menu whose derived theme asks for a cast, which the window server already supplies (§5.2)
    albor::Theme theme;
    theme.set_panel_shadow(albor::Shadow{albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.3f), albor::Point{.x = 0.0f, .y = 2.0f}, 6.0f});
    albor::Menu* menu = nullptr;
    const albor::PopupRootBuilder builder = [&theme, &menu](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
        auto content = std::make_unique<albor::Menu>(&engine, &text);
        content->set_theme(&theme);
        menu = content.get();
        return content;
    };
    // act
    const albor::WindowHandle popup = application.open_popup_with_inset(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 100.0f}, builder, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {}, 60.0f);
    // assert no cast inset is reserved and the window keeps the card extent, because the server paints the cast (§5.2)
    ASSERT_TRUE(popup.valid());
    EXPECT_FLOAT_EQ(application.window(popup)->options().content_inset, 0.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.width, 160.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->options().size.height, 100.0f);
    ASSERT_NE(menu, nullptr);
    // assert the card leaves the cast to the window server, so no shadow paints twice (§5.2)
    EXPECT_TRUE(menu->shadow_suppressed());
    // assert the popup root is the card itself, because no cast margin was reserved (§5.2)
    EXPECT_EQ(application.root(popup), menu);
    // act the first frame presents, which is what the window server shadows (§5.2)
    application.pump();
    ASSERT_GE(created.size(), 2U);
    EXPECT_EQ(created.back()->shadow_invalidations, 1u);
    // act the popup is dismissed and reopened through the application, which re-presents the retained surface (§5.1)
    application.close_popup(popup);
    application.show_popup(popup);
    application.pump();
    // assert the reopened surface recomputes its shadow from the frame it presents again (§5.2)
    EXPECT_EQ(created.back()->shadow_invalidations, 2u);
    // act the popup is dismissed and reopened through the raw window, which every host may drive (§5.1)
    application.close_popup(popup);
    application.window(popup)->show();
    application.pump();
    // assert both show paths re-arm the shadow, because the handler owns the re-arm (§5.2)
    EXPECT_EQ(created.back()->shadow_invalidations, 3u);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupRootOpensTheCardTheBuilderBuilt) {
    // arrange a popup whose card the builder hands over, which a consumer drives through the accessor (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    albor::UiNode* built = nullptr;
    const albor::PopupRootBuilder builder = [&built](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> {
        auto card = std::make_unique<albor::ColumnLayout>();
        built = card.get();
        return card;
    };
    // act
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, builder, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(built, nullptr);
    // assert the accessor hands out the card itself, which the popup root may wrap in its margin (§6.2)
    EXPECT_EQ(application.popup_card(popup), built);
    // assert the wrapper stays the root, so the popup surface still carries the margin (§5.2)
    EXPECT_NE(application.root(popup), built);
    // act the frame arranges the padded tree, which places the card inside the margin (§8.2)
    application.pump();
    // assert the card sits one margin inside the surface, which the accessor makes reachable (§5.2)
    EXPECT_FLOAT_EQ(built->bounds().x, albor::POPUP_CONTENT_INSET);
    EXPECT_FLOAT_EQ(built->bounds().y, albor::POPUP_CONTENT_INSET);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupCardIsTheBuilderNodeEvenWhenItPadsItself) {
    // arrange a builder that hands over a padding layout of its own, which the margin wrapper also is (§8.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    albor::UiNode* built = nullptr;
    albor::UiNode* inner = nullptr;
    const albor::PopupRootBuilder builder = [&built, &inner](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> {
        auto card = std::make_unique<albor::PaddingLayout>();
        card->set_padding(8.0f);
        auto content = std::make_unique<albor::ColumnLayout>();
        inner = content.get();
        card->add_child(std::move(content));
        built = card.get();
        return card;
    };
    // act
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, builder, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    // assert the accessor names the node the builder returned, not the child its own padding wraps (§5.2)
    EXPECT_EQ(application.popup_card(popup), built);
    EXPECT_NE(application.popup_card(popup), inner);
    EXPECT_NE(application.root(popup), built);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupCardWithNoCastReservesNoMargin) {
    // arrange a platform that reserves a cast margin of its own (§5.2)
    InstalledScope scope;
    std::vector<ShadowRecordingPlatformWindow*> created;
    albor::set_platform_window_factory([&created](const albor::WindowOptions& options) -> std::unique_ptr<albor::PlatformWindow> {
        auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
        platform->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
        platform->reported.translucent = options.role == albor::WindowRole::Popup;
        platform->inset = albor::POPUP_CONTENT_INSET;
        created.push_back(platform.get());
        return platform;
    });
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    // act the card names the cast it paints, which is none (§5.2)
    const albor::WindowHandle popup = application.open_popup_with_inset(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {}, 0.0f);
    ASSERT_TRUE(popup.valid());
    // assert the platform margin does not stand in for the card's own, because the host measured it (§5.2)
    EXPECT_FLOAT_EQ(application.window(popup)->options().content_inset, 0.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->metrics().logical_size.width, 200.0f);
    EXPECT_FLOAT_EQ(application.window(popup)->metrics().logical_size.height, 120.0f);
    // assert the popup root is the card itself, because no margin was reserved (§6.2)
    EXPECT_EQ(application.popup_card(popup), application.root(popup));
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupWhoseSurfaceRefusesAlphaTakesTheCardExtent) {
    // arrange a popup that reserved a cast margin and a surface that presents no alpha (§5.2)
    InstalledScope scope;
    class OpaqueSurface final : public albor::RenderSurface
    {
    public:
        // the surface adopts the metrics it is given, which the stage reads back (§6.2)
        explicit OpaqueSurface(albor::WindowMetrics metrics) :
            m_metrics(std::move(metrics)), m_recorder(m_metrics) {}

        [[nodiscard]] bool valid() const override { return true; }

        [[nodiscard]] const albor::WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const albor::WindowMetrics& metrics) override { m_metrics = metrics; }

        albor::RenderContext& begin_frame() override { return m_recorder; }

        void end_frame() override {}

        [[nodiscard]] std::vector<std::uint8_t> read_pixels() const override { return {}; }

    private:
        // the extent the surface presents at (§6.1)
        albor::WindowMetrics m_metrics;

        // the recorder the frame opens, which the double backend never draws through (§6.2)
        albor::SceneRecorder m_recorder;
    };
    class OpaqueBackend final : public albor::RendererBackend
    {
    public:
        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics& metrics) override { return std::make_unique<OpaqueSurface>(metrics); }

        void resize_surface(albor::RenderSurface& surface, const albor::WindowMetrics& metrics) override { surface.resize(metrics); }

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override { return albor::FrameOutcome::Presented; }
    };
    const float inset = 60.0f;
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-refused-grant";
    options.size = albor::Size{200.0f + inset * 2.0f, 120.0f + inset * 2.0f};
    options.content_inset = inset;
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
    native->reported.translucent = true;
    native->presents_alpha = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    OpaqueBackend backend;
    TestTextEngine text;
    // the tree the popup root wraps, which the stage releases with the margin it can no longer present (§6.2)
    const albor::RootBuilder builder = [inset](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> {
        auto padded = std::make_unique<albor::PaddingLayout>();
        padded->set_padding(inset);
        padded->add_child(std::make_unique<albor::ColumnLayout>());
        return padded;
    };
    // act the stage is built, which must not resize a window the application has not registered yet (§4.2)
    albor::WindowStage stage(window, backend, text, builder, albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // assert the constructor asked for no native resize, because the window could not route it to a stage (§4.2)
    EXPECT_EQ(native->size_writes, 0U);
    // act the application registers the stage, which reconciles the grant the surface refused (§5.2)
    stage.reconcile_popup_grant();
    // assert the stage reports the grant the surface refused, which decides everything below (§5.2)
    EXPECT_FALSE(stage.translucent());
    // assert the surface shrank to the card, because an opaque margin would only paint a plate band (§5.2)
    EXPECT_FLOAT_EQ(native->reported.logical_size.width, 200.0f);
    EXPECT_FLOAT_EQ(native->reported.logical_size.height, 120.0f);
    // assert the one resize is the card the refused grant left, which the platform placed (§5.2)
    EXPECT_EQ(native->size_writes, 1U);
    // assert the platform stopped reserving the margin it can no longer present (§5.2)
    EXPECT_FLOAT_EQ(native->content_inset, 0.0f);
    // assert the wrapper pads nothing, so the card fills the surface it now owns (§6.2)
    auto* padded = dynamic_cast<albor::PaddingLayout*>(&stage.root());
    ASSERT_NE(padded, nullptr);
    EXPECT_TRUE(padded->padding().empty());
    // assert the popup keeps the opaque plate as its clear, which an alpha-less surface needs (§6.1)
    EXPECT_FLOAT_EQ(stage.background().alpha, 1.0f);
}

TEST(MainWindow, APopupCardThatPadsItselfStaysTheCardWithoutAMargin) {
    // arrange a builder whose card is a padding layout, and a popup that reserves no margin (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    albor::UiNode* built = nullptr;
    const albor::PopupRootBuilder builder = [&built](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> {
        auto card = std::make_unique<albor::PaddingLayout>();
        card->set_padding(6.0f);
        card->add_child(std::make_unique<albor::ColumnLayout>());
        built = card.get();
        return card;
    };
    // act the card names no cast, so no wrapper is inserted around it (§5.2)
    const albor::WindowHandle popup = application.open_popup_with_inset(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, builder, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {}, 0.0f);
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(built, nullptr);
    // assert the accessor still names the card, which no margin wrapper stands in front of (§6.2)
    EXPECT_EQ(application.popup_card(popup), built);
    EXPECT_EQ(application.root(popup), built);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AGrantLostInAResizeTakesTheCardExtent) {
    // arrange a popup that reserved a margin and a surface whose grant a resize withdraws (§5.2)
    InstalledScope scope;
    class LosingSurface final : public albor::RenderSurface
    {
    public:
        // the surface starts translucent and loses the grant when it is resized (§6.2)
        explicit LosingSurface(albor::WindowMetrics metrics) :
            m_metrics(std::move(metrics)), m_recorder(m_metrics) {}

        [[nodiscard]] bool valid() const override { return true; }

        [[nodiscard]] const albor::WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const albor::WindowMetrics& metrics) override {
            // the renewed swapchain came back opaque, which is the grant a driver can refuse (§6.2)
            m_metrics = metrics;
            m_translucent = false;
        }

        albor::RenderContext& begin_frame() override { return m_recorder; }

        void end_frame() override {}

        [[nodiscard]] std::vector<std::uint8_t> read_pixels() const override { return {}; }

        // the grant the surface reports, which starts with the alpha the platform promised (§6.2)
        [[nodiscard]] bool translucent() const override { return m_translucent; }

    private:
        // the extent the surface presents at (§6.1)
        albor::WindowMetrics m_metrics;

        // whether the presentation currently carries alpha (§6.2)
        bool m_translucent = true;

        // the recorder the frame opens, which the double backend never draws through (§6.2)
        albor::SceneRecorder m_recorder;
    };
    class LosingBackend final : public albor::RendererBackend
    {
    public:
        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics& metrics) override { return std::make_unique<LosingSurface>(metrics); }

        void resize_surface(albor::RenderSurface& surface, const albor::WindowMetrics& metrics) override { surface.resize(metrics); }

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override { return albor::FrameOutcome::Presented; }
    };
    const float inset = 60.0f;
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-lost-grant";
    options.size = albor::Size{200.0f + inset * 2.0f, 120.0f + inset * 2.0f};
    options.content_inset = inset;
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported = albor::WindowMetrics::from_logical(options.size, 1.0f);
    native->reported.translucent = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    LosingBackend backend;
    TestTextEngine text;
    const albor::RootBuilder builder = [inset](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> {
        auto padded = std::make_unique<albor::PaddingLayout>();
        padded->set_padding(inset);
        padded->add_child(std::make_unique<albor::ColumnLayout>());
        return padded;
    };
    albor::WindowStage stage(window, backend, text, builder, albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    ASSERT_TRUE(stage.translucent());
    // act the resize withdraws the grant, which a renewed swapchain reports (§5.2)
    stage.resized(backend, window);
    // assert the margin was released, the surface shrank to the card and the clear turned opaque (§5.2, §6.1)
    EXPECT_FALSE(stage.translucent());
    EXPECT_FLOAT_EQ(native->content_inset, 0.0f);
    EXPECT_FLOAT_EQ(native->reported.logical_size.width, 200.0f);
    EXPECT_FLOAT_EQ(native->reported.logical_size.height, 120.0f);
    EXPECT_FLOAT_EQ(stage.background().alpha, 1.0f);
    EXPECT_TRUE(dynamic_cast<albor::PaddingLayout*>(&stage.root())->padding().empty());
    // act a second resize reports the same refusal, which must not shrink the card again (§5.2)
    stage.resized(backend, window);
    EXPECT_FLOAT_EQ(native->reported.logical_size.width, 200.0f);
    EXPECT_FLOAT_EQ(native->reported.logical_size.height, 120.0f);
}

TEST(MainWindow, APopupFrameDoesNotWaitForTheRenderThreadWithoutAWindowServerShadow) {
    // arrange a backend whose frame blocks until the test releases it, which a synchronous flush would hang on (§6.1)
    InstalledScope scope;
    class BlockingBackend final : public albor::RendererBackend
    {
    public:
        // the gate the render thread waits on, which the test opens after it asserted the frame returned (§6.1)
        std::promise<void> release;

        // the flag that says the render thread reached the block, which proves the frame really ran (§6.1)
        std::atomic<bool> reached{false};

        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics& metrics) override { return albor::software::SoftwareRenderSurface::create(metrics); }

        void resize_surface(albor::RenderSurface& surface, const albor::WindowMetrics& metrics) override { surface.resize(metrics); }

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override {
            // the render thread blocks here, which only a synchronous flush would wait for (§6.1)
            reached.store(true);
            m_released.wait();
            return albor::FrameOutcome::Presented;
        }

        // the future the test shares with the render thread, which is created on first use (§6.1)
        std::shared_future<void> m_released = release.get_future().share();
    };
    auto backend = std::make_unique<BlockingBackend>();
    BlockingBackend* blocking = backend.get();
    albor::WindowOptions options;
    options.role = albor::WindowRole::Popup;
    options.title = "popup-no-server-shadow";
    options.size = albor::Size{200.0f, 120.0f};
    auto platform = std::make_unique<ShadowRecordingPlatformWindow>();
    ShadowRecordingPlatformWindow* native = platform.get();
    native->reported.translucent = true;
    albor::Window window(albor::WindowHandle::from_id(1u), options, std::move(platform));
    TestTextEngine text;
    albor::WindowStage stage(window, *backend, text, empty_form(), albor::MainWindowConfig{});
    ASSERT_TRUE(stage.wired());
    // act the frame is built on a worker, so a flush would have to wait for the block (§6.1)
    std::packaged_task<void()> tick([&stage, &window] { stage.run_frame(window); });
    std::future<void> finished = tick.get_future();
    std::thread render(std::move(tick));
    const std::future_status status = finished.wait_for(std::chrono::milliseconds(500));
    // assert the tick returned while the frame was still executing, because no server shadow owes a flush (§5.2)
    EXPECT_EQ(status, std::future_status::ready);
    // act the render thread is given a moment to reach the block, which a real present takes (§6.1)
    for (int attempt = 0; attempt < 2000 && !blocking->reached.load(); attempt++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // assert the frame really ran, so the tick that returned was not a frame that never reached the executor (§6.1)
    EXPECT_TRUE(blocking->reached.load());
    // act the block is released, so the render thread finishes whatever it was doing (§6.1)
    blocking->release.set_value();
    render.join();
}

TEST(MainWindow, APressOutsideThePopupDismissesIt) {
    // arrange a popup anchored to a trigger, which the pointer may leave through the owner window (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t dismissals = 0;
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act a press lands on the owner, well away from the trigger the popup hangs from (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{400.0f, 300.0f}});
    // assert the popup left the screen and its control was told, which is what an outside press means (§5.1, §5.2)
    EXPECT_FALSE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 1U);
    // assert the tree is kept, because the control reopens the same surface (§5.1)
    EXPECT_NE(application.root(popup), nullptr);
    // act the platform is asked to dismiss an already hidden popup, which a stale press may do (§5.2)
    application.window(popup)->dismiss_popup();
    // assert the control is told once, because the surface was already gone (§5.1)
    EXPECT_EQ(dismissals, 1U);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APopupCloserThatClosesItsOwnerIsDeferred) {
    // arrange a popup whose closer closes the owner, which the press that dismissed it raised (§5.2, §4.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&application, handle] { (void)application.destroy_window(handle); });
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act the press lands outside the trigger, which dismisses the popup whose closer closes the owner (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{400.0f, 300.0f}});
    // assert the owner survived the press it raised, because the teardown it asked for is deferred (§4.2)
    EXPECT_NE(application.window(handle), nullptr);
    EXPECT_FALSE(application.window(popup)->visible());
    // act pump, which applies the teardown the closer deferred (§4.2)
    application.pump();
    // assert the owner left with the popup it anchored, so the deferred close was not lost (§5.1)
    EXPECT_EQ(application.window(handle), nullptr);
}

TEST(MainWindow, AKeyboardMenuTraversesAndActivatesThroughTheOwner) {
    // arrange a focused button that opens a menu popup from the keyboard (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* host = nullptr;
    albor::RootBuilder form = [&host](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button, which is the focus the menu anchors to (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the button is the control that opens the menu and keeps key status (§8.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Chart");
        // the pointer is kept for the context request the test raises (§8.3)
        host = button.get();
        // the button joins the column, which is the owner tree (§8.1)
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* owner_stage = application.stage(owner);
    ASSERT_NE(owner_stage, nullptr);
    owner_stage->focus().request_focus(host, albor::FocusReason::Keyboard);
    ASSERT_EQ(owner_stage->focus().focused(), host);
    albor::WindowHandle popup{};
    albor::Menu* menu = nullptr;
    albor::MenuItem* copy = nullptr;
    albor::MenuItem* paste = nullptr;
    albor::MenuItem* select_all = nullptr;
    int copy_activations = 0;
    int paste_activations = 0;
    host->set_on_context_menu([&](albor::Point) {
        // the menu is the popup card the application presents, which is the surface under test (§5.1, §18.2)
        popup = application.open_popup(
            *host, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 40.0f}), albor::Size{160.0f, 80.0f},
            [&](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
                // the menu is the card the popup owns, whose rows the forwarded keys traverse (§18.2)
                auto built = std::make_unique<albor::Menu>(&engine, &text);
                // the rows give the traversal edges and a shared prefix, which the forwarded keys exercise (§8.3)
                copy = &built->add_item("Copy");
                paste = &built->add_item("Paste");
                select_all = &built->add_item("Select All");
                // the handlers are the actions the test observes (§18.3)
                copy->set_on_activate([&copy_activations] { copy_activations++; });
                paste->set_on_activate([&paste_activations] { paste_activations++; });
                // the pointer is kept for the focus assertion after the activation (§8.3)
                menu = built.get();
                return built;
            },
            albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    });
    // act shift f10 opens the menu at the focused host (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::F10, .modifiers = albor::Modifiers{.shift = true}});
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(menu, nullptr);
    ASSERT_TRUE(application.window(popup)->visible());
    // act the down arrow is forwarded into the popup, which focuses its first row (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_NE(copy, nullptr);
    EXPECT_TRUE(copy->focused());
    // act end reaches the last row, which is the edge a forwarded key traverses (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::End});
    ASSERT_NE(select_all, nullptr);
    EXPECT_TRUE(select_all->focused());
    // act home returns to the first row, which is the other edge (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Home});
    EXPECT_TRUE(copy->focused());
    // act a typed prefix is forwarded into the popup, which focuses the matching row (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::P});
    ASSERT_NE(paste, nullptr);
    EXPECT_TRUE(paste->focused());
    // act return runs the matching row and closes the surface (§8.3, §18.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the typed row acted, the first row did not, and the owner kept its focus (§5.1, §8.3)
    EXPECT_EQ(copy_activations, 0);
    EXPECT_EQ(paste_activations, 1);
    EXPECT_FALSE(application.window(popup)->visible());
    EXPECT_EQ(owner_stage->focus().focused(), host);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AKeyboardOpenedMenuTraversesIntoASubmenuAndActivatesItsLeaf) {
    // arrange a focused button that opens a menu with a submenu from the keyboard (§8.3, §18.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* host = nullptr;
    albor::RootBuilder form = [&host](albor::BindingEngine& engine, albor::TextEngine& text) {
        auto column = std::make_unique<albor::ColumnLayout>();
        auto button = std::make_unique<albor::Button>(&engine, &text, "Chart");
        host = button.get();
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* owner_stage = application.stage(owner);
    ASSERT_NE(owner_stage, nullptr);
    owner_stage->focus().request_focus(host, albor::FocusReason::Keyboard);
    ASSERT_EQ(owner_stage->focus().focused(), host);
    albor::WindowHandle popup{};
    albor::MenuItem* more_row = nullptr;
    albor::Menu* submenu = nullptr;
    albor::MenuItem* first_leaf = nullptr;
    albor::MenuItem* second_leaf = nullptr;
    int activations = 0;
    host->set_on_context_menu([&](albor::Point) {
        // the popup carries the branch and leaves the leaf action for the keyboard route to run (§18.2)
        popup = application.open_popup(
            *host, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 40.0f}), albor::Size{300.0f, 200.0f},
            [&](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
                auto built = std::make_unique<albor::Menu>(&engine, &text);
                submenu = &built->add_submenu("More", "more_row");
                first_leaf = &submenu->add_item("Reset View", "reset_row");
                second_leaf = &submenu->add_item("Zoom In", "zoom_row");
                second_leaf->set_on_activate([&activations] { activations++; });
                more_row = dynamic_cast<albor::MenuItem*>(built->child_at(0));
                return built;
            },
            albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    });
    // act shift f10 opens the menu at the focused host (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::F10, .modifiers = albor::Modifiers{.shift = true}});
    ASSERT_TRUE(popup.valid());
    ASSERT_NE(more_row, nullptr);
    ASSERT_NE(submenu, nullptr);
    ASSERT_NE(first_leaf, nullptr);
    ASSERT_NE(second_leaf, nullptr);
    // act down focuses the branch row and right opens its child (§8.3, §18.2)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_TRUE(more_row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowRight});
    ASSERT_TRUE(submenu->visible());
    ASSERT_TRUE(first_leaf->focused());
    // act down moves to the nested leaf and return runs it (§8.3, §18.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_TRUE(second_leaf->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the nested leaf ran once, the surface closed and the owner kept its focus (§5.1, §8.3)
    EXPECT_EQ(activations, 1);
    EXPECT_FALSE(application.window(popup)->visible());
    EXPECT_EQ(owner_stage->focus().focused(), host);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, APointerOpenedMenuTraversesByKeyboard) {
    // arrange a button that opens a menu from a secondary press (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* host = nullptr;
    albor::RootBuilder form = [&host](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button the secondary press lands on (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the button is the surface that raises the request and anchors the menu (§8.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Chart");
        // the pointer is kept for the press position the test raises (§8.3)
        host = button.get();
        // the button joins the column, which is the owner tree (§8.1)
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowHandle popup{};
    albor::MenuItem* row = nullptr;
    int activations = 0;
    host->set_on_context_menu([&](albor::Point) {
        // the menu is the popup card the pointer opening presents (§5.1)
        popup = application.open_popup(
            *host, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 40.0f}), albor::Size{160.0f, 80.0f},
            [&row, &activations](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
                // the menu is the card whose rows the forwarded keys traverse (§18.2)
                auto menu = std::make_unique<albor::Menu>(&engine, &text);
                // the row is what the keyboard activation runs (§18.3)
                row = &menu->add_item("Copy");
                // the handler is the action the test observes (§18.3)
                row->set_on_activate([&activations] { activations++; });
                return menu;
            },
            albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    });
    // act a secondary press lands on the button and opens the menu (§8.3)
    const albor::Rect bounds = host->bounds();
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{.x = bounds.x + bounds.width * 0.5f, .y = bounds.y + bounds.height * 0.5f}, .button = albor::PointerButton::Right});
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act the keyboard traverses the pointer-opened menu and runs the row (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_NE(row, nullptr);
    ASSERT_TRUE(row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the pointer-opened menu is keyboard operable and closes on the chosen row (§8.3, §18.3)
    EXPECT_EQ(activations, 1);
    EXPECT_FALSE(application.window(popup)->visible());
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AFieldMenuTraversesByKeyboardAndClosesWithOneEscape) {
    // arrange a field whose own menu carries one local row, which is what the keyboard must run (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    int activations = 0;
    albor::TextField* field = nullptr;
    albor::RootBuilder form = [&field, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the field the request lands on (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field carries the menu the test opens (§8.3)
        auto editor = std::make_unique<albor::TextField>(&engine, &text, "hello");
        // the pointer is kept for the request position (§8.3)
        field = editor.get();
        // the body is replaced with one row, which is what the test observes (§8.3)
        field->set_context_menu_builder([&activations](albor::Menu& menu) {
            // the row is the local action the menu presents (§8.3)
            albor::MenuItem& row = menu.add_item("Run", "run_row");
            // the handler is the effect the keyboard must reach (§8.3)
            row.set_on_activate([&activations] { activations++; });
        });
        // the field joins the owner tree (§8.1)
        column->add_child(std::move(editor));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    // the first frame arranges the field, which gives the request a hit area (§8.2)
    application.pump();
    ASSERT_NE(field, nullptr);
    const albor::Rect bounds = field->bounds();
    ASSERT_FALSE(bounds.empty());
    // the request lands at the field centre, which is the point the menu anchors to (§8.3)
    const albor::Point centre{.x = bounds.x + bounds.width * 0.5f, .y = bounds.y + bounds.height * 0.5f};
    // the field owns key status before the menu opens, which the popup must not take (§8.3)
    application.stage(owner)->focus().request_focus(field, albor::FocusReason::Keyboard);
    ASSERT_EQ(application.stage(owner)->focus().focused(), field);
    // act the field's own menu is opened and the keyboard traverses it (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::ContextMenu, .position = centre});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the forwarded return ran the row through the field's own surface (§8.3, §18.3)
    EXPECT_EQ(activations, 1);
    // assert the owner kept key status while the menu was open, which is the non activating popup rule (§8.3)
    EXPECT_EQ(application.stage(owner)->focus().focused(), field);
    // act the menu is reopened and one escape is raised before a fresh traversal (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::ContextMenu, .position = centre});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert one escape dismissed the menu, so the fresh traversal could not reach the row again (§8.3)
    EXPECT_EQ(activations, 1);
    // assert the dismissal left the field owning key status, which is the owner it returns to (§8.3)
    EXPECT_EQ(application.stage(owner)->focus().focused(), field);
    // act a third request reopens the menu, which proves the dismissal left the field usable (§5.1)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::ContextMenu, .position = centre});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the reopened menu runs the row again, so the dismissal never doubled (§8.3)
    EXPECT_EQ(activations, 2);
    // cleanup the owner releases its field and its surface (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
    // the deferred surfaces drain on the next pump, so the process application holds no window (§5.1)
    application.pump();
    EXPECT_EQ(application.window_count(), 0U);
}

TEST(MainWindow, AnOutsidePressDismissesAFieldMenu) {
    // arrange a field whose own menu carries one local row, which the outside press must dismiss (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    int activations = 0;
    albor::TextField* field = nullptr;
    albor::RootBuilder form = [&field, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the field the request lands on (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field carries the menu the test opens (§8.3)
        auto editor = std::make_unique<albor::TextField>(&engine, &text, "hello");
        // the pointer is kept for the request position (§8.3)
        field = editor.get();
        // the body is replaced with one row, which is what the test observes (§8.3)
        field->set_context_menu_builder([&activations](albor::Menu& menu) {
            // the row is the local action the menu presents (§8.3)
            albor::MenuItem& row = menu.add_item("Run", "run_row");
            // the handler is the effect the dismissed menu must not reach (§8.3)
            row.set_on_activate([&activations] { activations++; });
        });
        // the field joins the owner tree (§8.1)
        column->add_child(std::move(editor));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    // the first frame arranges the field, which gives the request a hit area (§8.2)
    application.pump();
    ASSERT_NE(field, nullptr);
    const albor::Rect bounds = field->bounds();
    ASSERT_FALSE(bounds.empty());
    // the request lands at the field centre, which is the point the menu anchors to (§8.3)
    const albor::Point centre{.x = bounds.x + bounds.width * 0.5f, .y = bounds.y + bounds.height * 0.5f};
    // the host double records every surface the field asks the application for (§5.1)
    albor::PopupHost* const previous = albor::window_popup_host();
    ASSERT_NE(previous, nullptr);
    ForwardingPopupHost recorder(*previous);
    // act the first request opens the menu, whose row is reached by the keyboard (§8.3)
    albor::set_window_popup_host(&recorder);
    const bool first_opened = field->request_context_menu(centre);
    albor::set_window_popup_host(previous);
    ASSERT_TRUE(first_opened);
    ASSERT_NE(application.window(recorder.last), nullptr);
    auto* first_menu = dynamic_cast<albor::Menu*>(application.popup_card(recorder.last));
    ASSERT_NE(first_menu, nullptr);
    auto* first_row = dynamic_cast<albor::MenuItem*>(first_menu->child_at(0));
    ASSERT_NE(first_row, nullptr);
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_TRUE(first_row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the chosen row ran and the surface stayed hidden after the keyboard action (§5.1, §8.3)
    EXPECT_EQ(activations, 1);
    EXPECT_FALSE(application.window(recorder.last)->visible());
    // act the second request opens a fresh menu, which a press below the field dismisses (§5.2)
    albor::set_window_popup_host(&recorder);
    const bool second_opened = field->request_context_menu(centre);
    albor::set_window_popup_host(previous);
    ASSERT_TRUE(second_opened);
    ASSERT_NE(application.window(recorder.last), nullptr);
    auto* second_menu = dynamic_cast<albor::Menu*>(application.popup_card(recorder.last));
    ASSERT_NE(second_menu, nullptr);
    auto* second_row = dynamic_cast<albor::MenuItem*>(second_menu->child_at(0));
    ASSERT_NE(second_row, nullptr);
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_TRUE(second_row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{.x = bounds.x + 10.0f, .y = bounds.y + bounds.height + 20.0f}, .button = albor::PointerButton::Left});
    // assert the press dismissed the surface and dropped the row ring (§5.2, §8.3)
    EXPECT_FALSE(application.window(recorder.last)->visible());
    EXPECT_FALSE(second_row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the dismissed menu never reached its row a second time (§5.2, §8.3)
    EXPECT_EQ(activations, 1);
    // act a third request opens a fresh surface, which the dismissal must not block (§5.1)
    albor::set_window_popup_host(&recorder);
    const bool third_opened = field->request_context_menu(centre);
    albor::set_window_popup_host(previous);
    ASSERT_TRUE(third_opened);
    ASSERT_NE(application.window(recorder.last), nullptr);
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the reopened menu runs the row, so an outside press leaves the field usable (§5.1)
    EXPECT_EQ(activations, 2);
    // cleanup the owner releases its field and its surface (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
    // the deferred surfaces drain on the next pump, so the process application holds no window (§5.1)
    application.pump();
    EXPECT_EQ(application.window_count(), 0U);
}

TEST(MainWindow, DestroyingAnOwnerReleasesItsFieldMenu) {
    // arrange a field whose own menu is live when the owner closes (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::TextField* field = nullptr;
    albor::RootBuilder form = [&field](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the field the request lands on (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field carries the menu whose surface the teardown releases (§8.3)
        auto editor = std::make_unique<albor::TextField>(&engine, &text, "hello");
        // the pointer is kept for the request position (§8.3)
        field = editor.get();
        // the body gives the menu one row, which keeps the surface presentable (§8.3)
        field->set_context_menu_builder([](albor::Menu& menu) { (void)menu.add_item("Run", "run_row"); });
        // the field joins the owner tree (§8.1)
        column->add_child(std::move(editor));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    // the first frame arranges the field, which gives the request a hit area (§8.2)
    application.pump();
    ASSERT_NE(field, nullptr);
    const albor::Rect bounds = field->bounds();
    ASSERT_FALSE(bounds.empty());
    // the host double records the surface the field asks the application to open (§5.1)
    albor::PopupHost* const previous = albor::window_popup_host();
    ASSERT_NE(previous, nullptr);
    // the host is wrapped, so the popup handle the field asks the application for is observable (§5.1)
    ForwardingPopupHost recorder(*previous);
    albor::set_window_popup_host(&recorder);
    const bool opened = field->request_context_menu(albor::Point{.x = bounds.x + bounds.width * 0.5f, .y = bounds.y + bounds.height * 0.5f});
    albor::set_window_popup_host(previous);
    ASSERT_TRUE(opened);
    // assert the application actually presented the surface the field asked for (§5.1)
    ASSERT_TRUE(recorder.last.valid());
    ASSERT_NE(application.window(recorder.last), nullptr);
    // act the owner closes while the field menu is live, which must take the surface with it (§5.1)
    const bool destroyed = application.destroy_window(owner);
    // the deferred surfaces drain on the next pump, so a leaked menu would stay visible here (§5.1)
    application.pump();
    // assert the owner and its popup are both gone, because no window survives the teardown (§5.1)
    EXPECT_TRUE(destroyed);
    EXPECT_EQ(application.window(owner), nullptr);
    EXPECT_EQ(application.window(recorder.last), nullptr);
    EXPECT_EQ(application.window_count(), 0U);
}

TEST(MainWindow, OneEscapeDismissesAForwardedMenu) {
    // arrange an open menu popup whose owner keeps key status (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::MenuItem* row = nullptr;
    const albor::WindowHandle popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 80.0f},
        [&row](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            // the menu card is the popup target, which the forwarded escape reaches (§18.2)
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            // the row gives the menu a focusable stop, which escape clears before the dismissal (§8.3)
            row = &menu->add_item("Copy");
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act the down arrow focuses the row before the escape is raised (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_NE(row, nullptr);
    ASSERT_TRUE(row->focused());
    // act one escape is raised on the owner, which never gave the popup key status (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert one press cleared the ring and dismissed the popup in the same event (§8.3)
    EXPECT_FALSE(row->focused());
    EXPECT_FALSE(application.window(popup)->visible());
    // act a key arrives while the popup is hidden, which must not reach its retained tree (§5.1)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    // assert the hidden row stayed unfocused, because only a shown popup receives forwarded keys (§5.1)
    EXPECT_FALSE(row->focused());
    // act the retained surface is shown again and one escape is raised again (§5.1)
    application.show_popup(popup);
    ASSERT_TRUE(application.window(popup)->visible());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_TRUE(row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert the second opening also needs one press, so the dismissal never became two (§8.3)
    EXPECT_FALSE(row->focused());
    EXPECT_FALSE(application.window(popup)->visible());
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AnActivationMayDestroyItsPopup) {
    // arrange a menu row whose action destroys the popup it is dispatching from (§18.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::WindowHandle popup{};
    int activations = 0;
    popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 80.0f},
        [&](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            // the menu is the card whose row the forwarding path activates (§18.2)
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            // the row destroys the popup while its own dispatch is still on the stack (§4.2)
            albor::MenuItem& row = menu->add_item("Remove");
            // the action records the activation before it tears the surface down (§18.3)
            row.set_on_activate([&application, &popup, &activations] {
                activations++;
                application.destroy_popup(popup);
            });
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    // act the forwarded keys focus the row and run its destroying action (§8.3, §18.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the action ran and the owner survived the teardown the action requested (§4.2)
    EXPECT_EQ(activations, 1);
    EXPECT_NE(application.window(owner), nullptr);
    // act pump applies the teardown the action deferred (§4.2)
    application.pump();
    // assert the popup left without taking the owner with it (§5.1)
    EXPECT_EQ(application.window(popup), nullptr);
    // act a key arrives after the popup card is gone, which must not be forwarded (§5.1)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    // assert the late key left the owner alive, because the popup entry left with its tree (§4.2)
    EXPECT_NE(application.window(owner), nullptr);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, ARefusedFocusedRowDoesNotActivateTheOwner) {
    // arrange a focused button with a menu popup whose row can become disabled (§8.3, §18.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* host = nullptr;
    int clicks = 0;
    albor::RootBuilder form = [&host, &clicks](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the button, which is the control behind the popup (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the button is the focus owner that must not activate while the menu is open (§8.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Chart");
        // the click count is the owner activation the test observes (§8.3)
        button->set_on_click([&clicks] { clicks++; });
        // the pointer is kept for the request the test raises (§8.3)
        host = button.get();
        // the button joins the column, which is the owner tree (§8.1)
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(owner.valid());
    application.pump();
    albor::WindowStage* owner_stage = application.stage(owner);
    ASSERT_NE(owner_stage, nullptr);
    owner_stage->focus().request_focus(host, albor::FocusReason::Keyboard);
    ASSERT_EQ(owner_stage->focus().focused(), host);
    albor::CommandRegistry registry;
    std::unique_ptr<albor::Command> command = registry.declare("edit.copy", "Copy");
    albor::MenuItem* row = nullptr;
    const albor::WindowHandle popup = application.open_popup(
        *host, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 40.0f}), albor::Size{160.0f, 80.0f},
        [&row, &command](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            // the menu is the popup card whose command row the owner keys reach (§18.2)
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            // the command row is the stop that becomes disabled while it is focused (§18.2)
            row = &menu->add_item(*command);
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    // act the down arrow focuses the command row (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_NE(row, nullptr);
    ASSERT_TRUE(row->focused());
    // act the command publishes disabled while its row holds the ring (§18.2)
    command->set_enabled(false);
    // assert the row left the focus stops at once (§18.2)
    EXPECT_FALSE(row->focused());
    // act return is raised on the owner while the menu is still open (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the owner button never activated behind the menu and the menu claimed the key (§8.3)
    EXPECT_EQ(clicks, 0);
    EXPECT_FALSE(application.window(popup)->visible());
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, APressOnTheTriggerKeepsThePopupOpen) {
    // arrange a popup anchored to a trigger, which a click on the trigger toggles itself (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t dismissals = 0;
    const albor::Rect anchor = albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f});
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), anchor, albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act a press lands on the trigger inside its own rectangle (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{40.0f, 30.0f}});
    // assert the popup stayed, because the trigger owns the toggle rather than the dismissal (§5.2)
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 0U);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AReleaseOutsideThePopupDoesNotDismissIt) {
    // arrange a shown popup over its trigger, which a release alone must not close (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t dismissals = 0;
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    // act a release arrives on the owner, which is the wrong half of a press (§8.3)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerUp, .position = albor::Point{400.0f, 300.0f}});
    // assert the popup is still open, because only a press dismisses it (§5.2)
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 0U);
    // cleanup the popup and owner are both released (§5.1)
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AHiddenPopupIsSkippedByAnOutsidePress) {
    // arrange two popups over the same owner, one of which is already hidden (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t hidden_dismissals = 0;
    std::size_t shown_dismissals = 0;
    const albor::WindowHandle first = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&hidden_dismissals] { hidden_dismissals++; });
    ASSERT_TRUE(first.valid());
    const albor::WindowHandle second = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 200.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&shown_dismissals] { shown_dismissals++; });
    ASSERT_TRUE(second.valid());
    // act the first surface is closed by its own control, which leaves it hidden rather than destroyed (§5.1)
    application.close_popup(first);
    // act a press lands on the owner away from both triggers (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::PointerDown, .position = albor::Point{400.0f, 300.0f}});
    // assert only the shown popup was dismissed, because a hidden one was already gone (§5.1)
    EXPECT_EQ(hidden_dismissals, 0U);
    EXPECT_EQ(shown_dismissals, 1U);
    EXPECT_FALSE(application.window(second)->visible());
    // cleanup the popups and the owner are released (§5.1)
    application.destroy_popup(second);
    application.destroy_popup(first);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, DestroyingAWindowDestroysThePopupsItOwns) {
    // arrange a main window and a native popup anchored inside it (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect{}, albor::Size{100.0f, 80.0f}, [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<albor::ColumnLayout>(); }, albor::Color::rgb(0.1f, 0.1f, 0.1f), [] {});
    ASSERT_TRUE(popup.valid());
    ASSERT_EQ(application.window_count(), 2u);
    // act destroy the owner, which must not leave the transient surface behind (§5.1)
    EXPECT_TRUE(application.destroy_window(handle));
    // assert the popup is gone with its owner, because a transient surface has no life of its own (§5.1)
    EXPECT_EQ(application.window(popup), nullptr);
    EXPECT_EQ(application.window_count(), 0u);
}

TEST(MainWindow, ShutdownClosesAnOpenPopupBeforeTheMainTree) {
    // arrange a local application with a popup still open, and a dismissal observer (§5.1)
    InstalledScope scope;
    int dismissals = 0;
    {
        albor::Application application;
        const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
        ASSERT_TRUE(handle.valid());
        const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect{}, albor::Size{100.0f, 80.0f}, [](albor::BindingEngine&, albor::TextEngine&) { return std::make_unique<albor::ColumnLayout>(); }, albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
        ASSERT_TRUE(popup.valid());
        // act the local application is destroyed with the popup still open (§5.1)
    }
    // assert the shutdown was quiet, because its own teardown is not an outside dismissal (§5.1)
    EXPECT_EQ(dismissals, 0);
}

TEST(MainWindow, ClosingADialogGivesFocusBackToTheControlThatOpenedIt) {
    // arrange the factories and a parent whose tree owns the control that opens the dialog (§5.3, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::RootBuilder opener = [](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns one identifiable button, which is the invoking control of §8.3
        auto column = std::make_unique<albor::ColumnLayout>();
        // the button measures through the engine, because it carries a caption (§9.1)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the identity is what survives a rebuild, so it is what the dialog remembers (AD-11)
        button->set_explicit_id("open_button");
        // the button hangs under the column, which is the window tree (§8.1)
        column->add_child(std::move(button));
        return column;
    };
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, opener);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives the button bounds to focus (§8.2, §8.3)
    application.pump();
    // the invoking control is located by identity, which is how the framework finds it again (AD-11)
    albor::UiNode* button = nullptr;
    application.root(parent)->visit([&button](albor::UiNode& node) {
        if (button == nullptr && node.identity().explicit_id == "open_button")
            button = &node;
    });
    ASSERT_NE(button, nullptr);
    application.stage(parent)->focus().request_focus(button);
    ASSERT_EQ(application.stage(parent)->focus().focused(), button);
    // act a window modal dialog opens, which remembers the control that opened it (§5.1)
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, empty_form());
    ASSERT_TRUE(dialog.valid());
    // the parent loses its focus while the dialog owns the interaction, which deactivation models (§5.1)
    application.stage(parent)->focus().clear_focus();
    EXPECT_EQ(application.stage(parent)->focus().focused(), nullptr);
    // act the dialog closes, which is what returns the focus to the invoking control (§8.3)
    EXPECT_TRUE(application.destroy_window(dialog));
    // assert the parent is still open and its focus returned to the control that opened the dialog (§5.1)
    EXPECT_NE(application.window(parent), nullptr);
    EXPECT_EQ(application.stage(parent)->focus().focused(), button);
    // cleanup
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ADialogOpensWithFocusOnItsFirstField) {
    // arrange a parent and a form dialog, which is the shape the conventions describe (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    // act the first frame arranges the tree, which is when focus has bounds to accept (§8.2, §8.3)
    application.pump();
    // assert the first field holds the focus, not the default or the cancel key (§8.3)
    albor::UiNode* focused = application.stage(dialog)->focus().focused();
    ASSERT_NE(focused, nullptr);
    EXPECT_EQ(focused->identity().explicit_id, "name");
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ReturnRunsTheDialogDefault) {
    // arrange a form dialog whose field holds the focus (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act the field commits and leaves return, so the dialog default runs (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return};
    application.window(dialog)->on_platform_event(event);
    // assert the default ran once and the cancel did not (§8.3)
    EXPECT_EQ(accepted, 1);
    EXPECT_EQ(dismissed, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, EscapeRunsTheDialogCancel) {
    // arrange a form dialog whose field holds the focus (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act escape reaches the dialog, because the field declines it (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog)->on_platform_event(event);
    // assert the cancel key ran once and the default did not (§8.3)
    EXPECT_EQ(dismissed, 1);
    EXPECT_EQ(accepted, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ADialogCanOptOutOfItsKeyConventions) {
    // arrange a dialog that declines both conventions (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    dialog_options.dialog.return_invokes_default = false;
    dialog_options.dialog.escape_dismisses = false;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act both keys reach the dialog and nothing consumes them (§8.3)
    albor::Event accept{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return};
    application.window(dialog)->on_platform_event(accept);
    albor::Event dismiss{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog)->on_platform_event(dismiss);
    // assert neither key ran a control, which is what opting out means (§8.3)
    EXPECT_EQ(accepted, 0);
    EXPECT_EQ(dismissed, 0);
    EXPECT_NE(application.window(dialog), nullptr);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ADialogWithoutACancelAsksToCloseOnEscape) {
    // arrange a dialog whose only key is the default, so escape has no control to run (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    albor::RootBuilder accept_only = [&accepted](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the field and one default key (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field is the control the dialog opens on (§8.3)
        auto field = std::make_unique<albor::TextField>(&engine, &text);
        // the identity is what the focus check reads back (AD-11)
        field->set_explicit_id("name");
        // the field joins the column (§8.1)
        column->add_child(std::move(field));
        // the default key is the only control the dialog names (§8.3)
        auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
        // the identity names the control (AD-11)
        accept->set_explicit_id("ok");
        // the role makes return run it (§8.3)
        accept->set_default(true);
        // the click is counted (§8.3)
        accept->set_on_click([&accepted] { accepted++; });
        // the key joins the column (§8.1)
        column->add_child(std::move(accept));
        return column;
    };
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, accept_only);
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act escape reaches the dialog, which asks the application to close it (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog)->on_platform_event(event);
    // assert the close is posted, because the stage that asked is still on the stack (§4.2)
    EXPECT_NE(application.window(dialog), nullptr);
    application.pump();
    // assert the dialog closed and no default ran (§8.3)
    EXPECT_EQ(application.window(dialog), nullptr);
    EXPECT_EQ(accepted, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AVetoedEscapeLeavesTheDialogOpen) {
    // arrange a dialog with no cancel key and a close handler that vetoes it (§5.2, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, empty_form());
    ASSERT_TRUE(dialog.valid());
    application.set_close_handler([dialog](albor::WindowHandle handle) { return handle != dialog; });
    application.pump();
    // act escape asks to close, and the handler vetoes it (§5.2)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog)->on_platform_event(event);
    application.pump();
    // assert the dialog is still open, because the veto is what a dirty form relies on (§5.2)
    EXPECT_NE(application.window(dialog), nullptr);
    // cleanup
    application.set_close_handler({});
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ADialogWhoseFirstFocusableIsCancelFocusesTheDefault) {
    // arrange a dialog whose cancel key is authored before its default, which is the conventional macOS order (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::RootBuilder keys = [&accepted, &dismissed](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column holds the two keys, with cancel first (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the cancel key is authored first, so a naive walk would focus it (§8.3)
        auto cancel = std::make_unique<albor::Button>(&engine, &text, "Cancel");
        // the identity names the control (AD-11)
        cancel->set_explicit_id("cancel");
        // the role makes escape run it (§8.3)
        cancel->set_cancel(true);
        // the click is counted (§8.3)
        cancel->set_on_click([&dismissed] { dismissed++; });
        // the key joins the column (§8.1)
        column->add_child(std::move(cancel));
        // the default key follows it (§8.3)
        auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
        // the identity names the control (AD-11)
        accept->set_explicit_id("ok");
        // the role makes return run it (§8.3)
        accept->set_default(true);
        // the click is counted (§8.3)
        accept->set_on_click([&accepted] { accepted++; });
        // the key joins the column (§8.1)
        column->add_child(std::move(accept));
        return column;
    };
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, keys);
    ASSERT_TRUE(dialog.valid());
    // act the first frame arranges the tree and places the focus (§8.3)
    application.pump();
    // assert the default holds the focus, because focusing cancel would make return cancel (§8.3)
    albor::UiNode* focused = application.stage(dialog)->focus().focused();
    ASSERT_NE(focused, nullptr);
    EXPECT_EQ(focused->identity().explicit_id, "ok");
    // assert return runs the default and not the cancel (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return};
    application.window(dialog)->on_platform_event(event);
    EXPECT_EQ(accepted, 1);
    EXPECT_EQ(dismissed, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, EscapeDoesNotCloseWhenTheCancelControlIsDisabled) {
    // arrange a dialog whose cancel key exists but refuses the press (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int dismissed = 0;
    albor::RootBuilder keys = [&dismissed](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column holds the disabled cancel and a default (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the cancel key refuses the press while a save is in flight (§8.3)
        auto cancel = std::make_unique<albor::Button>(&engine, &text, "Cancel");
        // the identity names the control (AD-11)
        cancel->set_explicit_id("cancel");
        // the role makes escape run it, even while disabled (§8.3)
        cancel->set_cancel(true);
        // the click is counted, which must stay zero (§8.3)
        cancel->set_on_click([&dismissed] { dismissed++; });
        // the key refuses input (§8.3)
        cancel->set_disabled(true);
        // the key joins the column (§8.1)
        column->add_child(std::move(cancel));
        // the default key follows it (§8.3)
        auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
        // the identity names the control (AD-11)
        accept->set_explicit_id("ok");
        // the role makes return run it (§8.3)
        accept->set_default(true);
        // the key joins the column (§8.1)
        column->add_child(std::move(accept));
        return column;
    };
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, keys);
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act escape reaches the dialog, whose cancel is disabled (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog)->on_platform_event(event);
    // assert the dialog stays open, because the authored cancel owns the key even while it refuses (§8.3)
    EXPECT_NE(application.window(dialog), nullptr);
    EXPECT_EQ(dismissed, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, ClosingTheDialogFromItsControlHandlerDoesNotUseTheStage) {
    // arrange a dialog whose cancel handler closes the dialog, which is the normal application pattern (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    albor::WindowHandle dialog_handle;
    albor::RootBuilder keys = [&application, &dialog_handle](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column holds the cancel and a default (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the cancel key closes the dialog through the one veto path (§5.2)
        auto cancel = std::make_unique<albor::Button>(&engine, &text, "Cancel");
        // the identity names the control (AD-11)
        cancel->set_explicit_id("cancel");
        // the role makes escape run it (§8.3)
        cancel->set_cancel(true);
        // the handler closes the window it belongs to, which must not free the stage mid dispatch (§4.2)
        cancel->set_on_click([&application, &dialog_handle] { (void)application.request_close(dialog_handle); });
        // the key joins the column (§8.1)
        column->add_child(std::move(cancel));
        // the default key follows it (§8.3)
        auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
        // the identity names the control (AD-11)
        accept->set_explicit_id("ok");
        // the role makes return run it (§8.3)
        accept->set_default(true);
        // the key joins the column (§8.1)
        column->add_child(std::move(accept));
        return column;
    };
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    dialog_handle = application.create_window(dialog_options, keys);
    ASSERT_TRUE(dialog_handle.valid());
    application.pump();
    // act escape presses cancel, whose handler asks to close the dialog (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    application.window(dialog_handle)->on_platform_event(event);
    // assert the teardown was posted, because the window is still on its own dispatch stack (§4.2)
    EXPECT_NE(application.window(dialog_handle), nullptr);
    application.pump();
    // assert the posted teardown ran on the next pass, so the stage was never read after release (§4.2)
    EXPECT_EQ(application.window(dialog_handle), nullptr);
    // cleanup
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, MultilineReturnDoesNotRunTheDialogDefault) {
    // arrange a dialog whose focused field edits a document (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    albor::TextField* notes = nullptr;
    albor::RootBuilder form = [&accepted, &notes](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column holds the multi line field and the default key (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field edits a document, so return inserts a break (§8)
        auto field = std::make_unique<albor::TextField>(&engine, &text, "line");
        // the identity names the control (AD-11)
        field->set_explicit_id("notes");
        // the field edits more than one line (§8)
        field->set_multiline(true);
        // the caret stands past the seeded text, which is where a seeded field continues (§8.3)
        field->set_caret(4);
        // the test reads the value back through the control (§8.3)
        notes = field.get();
        // the field joins the column (§8.1)
        column->add_child(std::move(field));
        // the default key follows it (§8.3)
        auto accept = std::make_unique<albor::Button>(&engine, &text, "OK");
        // the identity names the control (AD-11)
        accept->set_explicit_id("ok");
        // the role makes return run it when nothing claimed the key (§8.3)
        accept->set_default(true);
        // the click is counted, which must stay zero (§8.3)
        accept->set_on_click([&accepted] { accepted++; });
        // the key joins the column (§8.1)
        column->add_child(std::move(accept));
        return column;
    };
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, form);
    ASSERT_TRUE(dialog.valid());
    application.pump();
    // act return reaches the focused field, which inserts a break (§8.3)
    albor::Event event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return};
    application.window(dialog)->on_platform_event(event);
    // assert the break is the edit and the default did not run (§8.3)
    ASSERT_NE(notes, nullptr);
    EXPECT_EQ(notes->value(), "line\n");
    EXPECT_EQ(accepted, 0);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, InitialFocusIsNotPlacedBeforeTheFirstFrame) {
    // arrange a dialog whose tree has not been arranged yet (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    // assert focus needs bounds, so it is not placed before the arrange pass (§8.2, §8.3)
    EXPECT_EQ(application.stage(dialog)->focus().focused(), nullptr);
    // act
    application.pump();
    // assert the first frame placed it (§8.3)
    EXPECT_NE(application.stage(dialog)->focus().focused(), nullptr);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, FocusFirstControlOffLeavesTheFocusWhereItWas) {
    // arrange a dialog that declines the initial focus convention (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowOptions parent_options;
    parent_options.title = "Parent";
    const albor::WindowHandle parent = application.create_window(parent_options, empty_form());
    ASSERT_TRUE(parent.valid());
    int accepted = 0;
    int dismissed = 0;
    albor::WindowOptions dialog_options;
    dialog_options.role = albor::WindowRole::Dialog;
    dialog_options.modality = albor::Modality::WindowModal;
    dialog_options.title = "Dialog";
    dialog_options.parent = parent;
    dialog_options.dialog.focus_first_control = false;
    const albor::WindowHandle dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
    ASSERT_TRUE(dialog.valid());
    // act
    application.pump();
    // assert nothing took the focus, which is what the convention flag controls (§8.3)
    EXPECT_EQ(application.stage(dialog)->focus().focused(), nullptr);
    // cleanup
    EXPECT_TRUE(application.destroy_window(dialog));
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AnUnclaimedEscapeDismissesThePopupTheWindowOwns) {
    // arrange the composition root and a main window whose tree claims nothing (§5.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::UiNode* root = application.root(owner);
    ASSERT_NE(root, nullptr);
    const albor::WindowHandle popup = application.open_popup(*root, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{}), albor::Size{80.0f, 40.0f}, empty_form(), albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::Window* popup_window = application.window(popup);
    ASSERT_NE(popup_window, nullptr);
    ASSERT_TRUE(popup_window->visible());
    // act an escape the owner tree left unclaimed reaches the application (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert the owned popup hid, while its stage and tree survived for a reopen (§5.1)
    EXPECT_FALSE(popup_window->visible());
    EXPECT_NE(application.root(popup), nullptr);
    // cleanup
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AClaimedEscapeLeavesThePopupOpen) {
    // arrange a main window whose root claims every key, which is what a focused control does (§8.3)
    class ClaimingNode final : public albor::UiNode
    {
    public:
        void dispatch_event(albor::Event& event) override { event.handled = true; }
    };
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, [](albor::BindingEngine&, albor::TextEngine&) -> std::unique_ptr<albor::UiNode> { return std::make_unique<ClaimingNode>(); });
    ASSERT_TRUE(owner.valid());
    albor::UiNode* root = application.root(owner);
    ASSERT_NE(root, nullptr);
    // the caller arranges the tree before the first frame, which is what gives the caret somewhere to point (§8.2)
    root->arrange(albor::Rect::from_origin_size(albor::Point{0.0f, 0.0f}, albor::Size{200.0f, 200.0f}));
    // the claiming control takes the caret, which is what puts the escape on its path (§8.3)
    application.stage(owner)->focus().request_focus(root);
    ASSERT_EQ(application.stage(owner)->focus().focused(), root);
    const albor::WindowHandle popup = application.open_popup(*root, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{}), albor::Size{80.0f, 40.0f}, empty_form(), albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::Window* popup_window = application.window(popup);
    ASSERT_NE(popup_window, nullptr);
    // act an escape the tree claimed belongs to the control, not the dismissal (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert the popup stays open, because the control owns the key (§8.3)
    EXPECT_TRUE(popup_window->visible());
    // cleanup
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AToolBarButtonPressKeepsTheEditorFocus) {
    // arrange a parent whose strip holds an editor and an action button (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::TextField* editor = nullptr;
    albor::Button* action = nullptr;
    albor::RootBuilder toolbar_form = [&editor, &action](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the strip under nothing, which is the shell shape the bug reported (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the strip hosts the editor and the action, which is where the pointer lands (§8.2)
        auto bar = std::make_unique<albor::ToolBar>(&engine);
        // the editor is the control whose caret the press must keep (§8.3)
        auto field = std::make_unique<albor::TextField>(&engine, &text, "text");
        // the identity is how the test finds the editor after the frame (§18.1)
        field->set_explicit_id("editor");
        // the pointer is kept for the bounds the test presses (§8.2)
        editor = field.get();
        // the field joins the strip, which places it first (§8.2)
        bar->add_child(std::move(field));
        // the action is the control that must not steal the caret (§8.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the identity is how the test finds the action after the frame (§18.1)
        button->set_explicit_id("open");
        // the pointer is kept for the bounds the test presses (§8.2)
        action = button.get();
        // the button joins the strip, which gives it the preserve policy (§8.3)
        bar->add_child(std::move(button));
        // the strip joins the column, which is the window tree (§8.1)
        column->add_child(std::move(bar));
        return column;
    };
    albor::WindowOptions options;
    options.size = albor::Size{600.0f, 400.0f};
    const albor::WindowHandle handle = application.create_window(options, toolbar_form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which is what gives both controls bounds (§8.2)
    application.pump();
    ASSERT_NE(editor, nullptr);
    ASSERT_NE(action, nullptr);
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    const albor::Rect button = action->bounds();
    // act the editor takes the caret from the keyboard, which is the editing state the bug was reported in (§8.3)
    stage->focus().request_focus(editor, albor::FocusReason::Keyboard);
    ASSERT_EQ(stage->focus().focused(), editor);
    ASSERT_TRUE(editor->focus_visible());
    // act the pointer clicks the toolbar action
    albor::Event action_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{button.x + button.width * 0.5f, button.y + button.height * 0.5f}};
    stage->deliver(action_press);
    // assert the action claimed the press, while the editor kept the keys and lost only the cue (§8.3)
    EXPECT_TRUE(action_press.handled);
    EXPECT_EQ(stage->focus().focused(), editor);
    EXPECT_FALSE(editor->focus_visible());
    // act the release ends the action's drag
    albor::Event action_release{.kind = albor::EventKind::PointerUp, .position = action_press.position};
    stage->deliver(action_release);
    // assert the editor still owns the caret after the whole press and release (§8.3)
    EXPECT_EQ(stage->focus().focused(), editor);
    // cleanup the window, which owns the tree the controls live in (§8.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AToolBarActionDialogRestoresTheEditor) {
    // arrange a parent whose toolbar action opens a window modal dialog (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    albor::WindowHandle dialog;
    albor::TextField* editor = nullptr;
    albor::Button* action = nullptr;
    int accepted = 0;
    int dismissed = 0;
    albor::RootBuilder toolbar_form = [&application, &parent, &dialog, &editor, &action, &accepted, &dismissed](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the strip, which is the shell the action sits in (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the strip hosts the editor and the action (§8.2)
        auto bar = std::make_unique<albor::ToolBar>(&engine);
        // the editor is the invoking focus the dialog must remember (§8.3)
        auto field = std::make_unique<albor::TextField>(&engine, &text, "text");
        // the identity is how the close finds the editor again (§18.1)
        field->set_explicit_id("editor");
        // the pointer is kept for the bounds the test presses (§8.2)
        editor = field.get();
        // the field joins the strip, which places it first (§8.2)
        bar->add_child(std::move(field));
        // the action opens the dialog from inside its own press (§5.1)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the identity names the action the test presses (§18.1)
        button->set_explicit_id("open");
        // the pointer is kept for the bounds the test presses (§8.2)
        action = button.get();
        // the press runs the dialog open, which is the transient surface under test (§5.1)
        button->set_on_click([&application, &parent, &dialog, &accepted, &dismissed] {
            // the dialog is window modal, which is the shape an Open action opens (§5.1)
            albor::WindowOptions dialog_options;
            dialog_options.role = albor::WindowRole::Dialog;
            dialog_options.modality = albor::Modality::WindowModal;
            dialog_options.title = "Dialog";
            dialog_options.parent = parent;
            // the dialog form carries a field, a default and a cancel key (§8.3)
            dialog = application.create_window(dialog_options, dialog_form(accepted, dismissed));
        });
        // the button joins the strip, which gives it the preserve policy (§8.3)
        bar->add_child(std::move(button));
        // the strip joins the column, which is the window tree (§8.1)
        column->add_child(std::move(bar));
        return column;
    };
    albor::WindowOptions parent_options;
    parent_options.size = albor::Size{600.0f, 400.0f};
    parent = application.create_window(parent_options, toolbar_form);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives both controls bounds (§8.2)
    application.pump();
    albor::WindowStage* parent_stage = application.stage(parent);
    ASSERT_NE(parent_stage, nullptr);
    // act the pointer focuses the editor, which is the control the dialog must return to (§8.3)
    const albor::Rect field = editor->bounds();
    albor::Event focus_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{field.x + field.width * 0.5f, field.y + field.height * 0.5f}};
    parent_stage->deliver(focus_press);
    albor::Event focus_release{.kind = albor::EventKind::PointerUp, .position = focus_press.position};
    parent_stage->deliver(focus_release);
    ASSERT_EQ(parent_stage->focus().focused(), editor);
    // act the pointer runs the toolbar action, which opens the dialog
    const albor::Rect button = action->bounds();
    albor::Event action_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{button.x + button.width * 0.5f, button.y + button.height * 0.5f}};
    parent_stage->deliver(action_press);
    // assert the toolbar action never owned the parent focus, which is what makes the restore correct (§8.3)
    EXPECT_TRUE(action_press.handled);
    EXPECT_EQ(parent_stage->focus().focused(), editor);
    ASSERT_TRUE(dialog.valid());
    // act the dialog's first frame places its own initial focus (§8.3)
    application.pump();
    albor::UiNode* dialog_focus = application.stage(dialog)->focus().focused();
    ASSERT_NE(dialog_focus, nullptr);
    // assert the dialog owns the interaction while it is open (§5.1, §8.3)
    EXPECT_EQ(dialog_focus->identity().explicit_id, "name");
    // act the dialog closes, which returns the focus to the control that opened it (§8.3)
    EXPECT_TRUE(application.destroy_window(dialog));
    // assert the editor is the owner again, because the toolbar button never took it (§8.3)
    EXPECT_EQ(parent_stage->focus().focused(), editor);
    // cleanup the parent, which owns the tree the editor lives in (§8.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AToolBarFilePanelKeepsTheEditorFocus) {
    // arrange a parent whose toolbar action opens the synchronous native file panel (§5.3, §8.3)
    InstalledScope scope;
    albor::headless::reset_file_dialogs();
    albor::Application& application = albor::Application::instance();
    albor::WindowHandle parent;
    albor::TextField* editor = nullptr;
    albor::Button* action = nullptr;
    int activations = 0;
    albor::RootBuilder toolbar_form = [&application, &parent, &editor, &action, &activations](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the strip, which is the shell the action sits in (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the strip hosts the editor and the action (§8.2)
        auto bar = std::make_unique<albor::ToolBar>(&engine);
        // the editor is the control the panel must not take the keys from (§8.3)
        auto field = std::make_unique<albor::TextField>(&engine, &text, "text");
        // the identity is how the test finds the editor after the frame (§18.1)
        field->set_explicit_id("editor");
        // the pointer is kept for the bounds the test presses (§8.2)
        editor = field.get();
        // the field joins the strip, which places it first (§8.2)
        bar->add_child(std::move(field));
        // the action opens the panel from inside its own press (§5.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Open");
        // the identity names the action the test presses (§18.1)
        button->set_explicit_id("open");
        // the pointer is kept for the bounds the test presses (§8.2)
        action = button.get();
        // the press runs the panel synchronously, which is the native transient under test (§5.3)
        button->set_on_click([&application, &parent, &activations] {
            // the run is counted, which is how the test sees the panel path (§8.3)
            activations++;
            // the file options name the window the panel is parented to (§5.3)
            albor::OpenFileOptions options;
            options.parent = parent;
            options.title = "Open";
            // the panel returns before the press dispatch unwinds (§5.3)
            (void)application.open_file(options);
        });
        // the button joins the strip, which gives it the preserve policy (§8.3)
        bar->add_child(std::move(button));
        // the strip joins the column, which is the window tree (§8.1)
        column->add_child(std::move(bar));
        return column;
    };
    albor::WindowOptions parent_options;
    parent_options.size = albor::Size{600.0f, 400.0f};
    parent = application.create_window(parent_options, toolbar_form);
    ASSERT_TRUE(parent.valid());
    // the frame arranges the tree, which is what gives both controls bounds (§8.2)
    application.pump();
    albor::WindowStage* stage = application.stage(parent);
    ASSERT_NE(stage, nullptr);
    // act the pointer focuses the editor, which is the control the panel must leave alone (§8.3)
    const albor::Rect field = editor->bounds();
    albor::Event focus_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{field.x + field.width * 0.5f, field.y + field.height * 0.5f}};
    stage->deliver(focus_press);
    albor::Event focus_release{.kind = albor::EventKind::PointerUp, .position = focus_press.position};
    stage->deliver(focus_release);
    ASSERT_EQ(stage->focus().focused(), editor);
    // act the pointer runs the toolbar action, which opens and closes the panel inside the dispatch
    const albor::Rect button = action->bounds();
    albor::Event action_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{button.x + button.width * 0.5f, button.y + button.height * 0.5f}};
    stage->deliver(action_press);
    // assert the panel ran and the editor kept the keys, because the action never took them (§8.3)
    EXPECT_TRUE(action_press.handled);
    EXPECT_EQ(activations, 1);
    EXPECT_EQ(albor::headless::file_dialog_count(), 1U);
    EXPECT_EQ(stage->focus().focused(), editor);
    // cleanup the parent, which owns nothing after the panel returns (§5.1)
    EXPECT_TRUE(application.destroy_window(parent));
}

TEST(MainWindow, AnOpenPopupKeepsTheOwnerEditorFocus) {
    // arrange an owner whose editor holds the caret, with a popup that hosts its own row (§5.1, §8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::TextField* editor = nullptr;
    albor::Button* row = nullptr;
    albor::RootBuilder owner_form = [&editor](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the editor, which is the focus the popup must not take (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the editor is the owner control the popup floats over (§8.3)
        auto field = std::make_unique<albor::TextField>(&engine, &text, "text");
        // the identity is how the test finds the editor after the frame (§18.1)
        field->set_explicit_id("editor");
        // the pointer is kept for the bounds the test presses (§8.2)
        editor = field.get();
        // the field joins the column, which is the window tree (§8.1)
        column->add_child(std::move(field));
        return column;
    };
    albor::WindowOptions owner_options;
    owner_options.size = albor::Size{600.0f, 400.0f};
    const albor::WindowHandle owner = application.create_window(owner_options, owner_form);
    ASSERT_TRUE(owner.valid());
    // the frame arranges the tree, which gives the editor bounds to take the caret (§8.2)
    application.pump();
    albor::WindowStage* owner_stage = application.stage(owner);
    ASSERT_NE(owner_stage, nullptr);
    const albor::Rect field = editor->bounds();
    // act the pointer focuses the editor, which is the owner focus the popup must leave alone (§8.3)
    albor::Event focus_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{field.x + field.width * 0.5f, field.y + field.height * 0.5f}};
    owner_stage->deliver(focus_press);
    albor::Event focus_release{.kind = albor::EventKind::PointerUp, .position = focus_press.position};
    owner_stage->deliver(focus_release);
    ASSERT_EQ(owner_stage->focus().focused(), editor);
    // act the popup opens with its own row, which has a stage and a focus manager of its own (§5.1)
    albor::RootBuilder popup_form = [&row](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the row, which is the transient content (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the row is a button the pointer presses inside the popup (§8.3)
        auto button = std::make_unique<albor::Button>(&engine, &text, "Row");
        // the identity is how the test finds the row after the frame (§18.1)
        button->set_explicit_id("row");
        // the pointer is kept for the bounds the test presses (§8.2)
        row = button.get();
        // the row joins the column, which is the popup tree (§8.1)
        column->add_child(std::move(button));
        return column;
    };
    const albor::WindowHandle popup = application.open_popup(*editor, albor::Rect::from_origin_size(albor::Point{10.0f, 10.0f}, albor::Size{120.0f, 40.0f}), albor::Size{240.0f, 120.0f}, popup_form, albor::Color::rgba(0.1f, 0.1f, 0.1f, 1.0f), [] {});
    ASSERT_TRUE(popup.valid());
    application.pump();
    ASSERT_NE(row, nullptr);
    albor::WindowStage* popup_stage = application.stage(popup);
    ASSERT_NE(popup_stage, nullptr);
    // act the pointer presses the popup row, which is a normal take control inside the transient
    const albor::Rect row_bounds = row->bounds();
    albor::Event row_press{.kind = albor::EventKind::PointerDown, .position = albor::Point{row_bounds.x + row_bounds.width * 0.5f, row_bounds.y + row_bounds.height * 0.5f}};
    popup_stage->deliver(row_press);
    // assert the row owns the transient focus while the owner editor keeps its own (§5.1, §8.3)
    EXPECT_EQ(popup_stage->focus().focused(), row);
    EXPECT_EQ(owner_stage->focus().focused(), editor);
    // act the popup closes, which leaves the owner where it was
    application.destroy_popup(popup);
    // assert the owner editor never lost the caret to the transient surface (§8.3)
    EXPECT_EQ(owner_stage->focus().focused(), editor);
    // cleanup the owner window (§5.1)
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AKeyStatusLossHidesTheCueWithoutDroppingTheFocus) {
    // arrange a window whose button is focused by the keyboard (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* button = nullptr;
    albor::RootBuilder form = [&button](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns one identifiable button, which is the focus owner under test (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the button is the control whose cue the key status changes (§8.3)
        auto control = std::make_unique<albor::Button>(&engine, &text, "Press");
        // the identity is how the test finds the button after the frame (§18.1)
        control->set_explicit_id("press");
        // the pointer is kept for the assertions the test makes (§8.3)
        button = control.get();
        // the button joins the column, which is the window tree (§8.1)
        column->add_child(std::move(control));
        return column;
    };
    albor::WindowOptions options;
    options.size = albor::Size{600.0f, 400.0f};
    const albor::WindowHandle handle = application.create_window(options, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which gives the button bounds to accept the caret (§8.2)
    application.pump();
    ASSERT_NE(button, nullptr);
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    stage->focus().request_focus(button, albor::FocusReason::Keyboard);
    ASSERT_TRUE(button->focus_visible());
    // act the platform reports the window lost key status
    application.window(handle)->on_platform_focus_lost();
    // assert the owner survived while the cue went away, which is the inactive window rule (§8.3)
    EXPECT_EQ(stage->focus().focused(), button);
    EXPECT_TRUE(button->focused());
    EXPECT_FALSE(button->focus_visible());
    // act the platform reports the window regained key status
    application.window(handle)->on_platform_focus_gained();
    // assert the cue returned without a new focus change (§8.3)
    EXPECT_EQ(stage->focus().focused(), button);
    EXPECT_TRUE(button->focus_visible());
    // cleanup the window, which owns the tree the button lives in (§8.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AKeyStatusLossSuspendsTheTextFieldCaret) {
    // arrange a window whose text field is focused by the keyboard (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::TextField* field = nullptr;
    albor::RootBuilder form = [&field](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns one identifiable field, which is the caret owner under test (§8.1)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the field is the control whose caret the key status changes (§8.3)
        auto control = std::make_unique<albor::TextField>(&engine, &text, "Albor");
        // the identity is how the test finds the field after the frame (§18.1)
        control->set_explicit_id("name");
        // the pointer is kept for the assertions the test makes (§8.3)
        field = control.get();
        // the field joins the column, which is the window tree (§8.1)
        column->add_child(std::move(control));
        return column;
    };
    albor::WindowOptions options;
    options.size = albor::Size{600.0f, 400.0f};
    const albor::WindowHandle handle = application.create_window(options, form);
    ASSERT_TRUE(handle.valid());
    // the frame arranges the tree, which gives the field bounds to accept the caret (§8.2)
    application.pump();
    ASSERT_NE(field, nullptr);
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    stage->focus().request_focus(field, albor::FocusReason::Keyboard);
    ASSERT_TRUE(field->focused());
    ASSERT_TRUE(field->shows_caret());
    ASSERT_EQ(stage->animations().active_count(), 1u);
    // act the platform reports the window lost key status
    application.window(handle)->on_platform_focus_lost();
    // assert the owner survived while the caret and its blink were suspended (§8.3)
    EXPECT_EQ(stage->focus().focused(), field);
    EXPECT_TRUE(field->focused());
    EXPECT_FALSE(field->shows_caret());
    EXPECT_EQ(stage->animations().active_count(), 0u);
    // act the platform reports the window regained key status
    application.window(handle)->on_platform_focus_gained();
    // assert the caret and its blink returned without a new focus change (§8.3)
    EXPECT_EQ(stage->focus().focused(), field);
    EXPECT_TRUE(field->shows_caret());
    EXPECT_EQ(stage->animations().active_count(), 1u);
    // cleanup the window, which owns the tree the field lives in (§8.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AHoveredControlShowsItsTooltipAsAnOverlay) {
    // arrange a window whose button carries hover text, which the stage presents as a bubble (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    // act hover the button and run the arm delay, which the frame clock would otherwise drive (§8.3)
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    // assert the bubble is an overlay of the root and carries the hover text (§8.3)
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    const auto* view = dynamic_cast<const albor::TooltipView*>(stage->root().overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Shows the hover text");
    // cleanup the window, which owns the tree the hover named (§5.1)
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APointerExitDismissesTheTooltip) {
    // arrange a shown bubble over a control the pointer is about to leave (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act the pointer leaves the window, which the platform reports because no move follows it (§5.3, §8.3)
    application.window(handle)->on_platform_pointer_exited();
    // assert the bubble left with the pointer, because the target is no longer under it (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Warmup);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWindowBlurDismissesTheTooltip) {
    // arrange a shown bubble, which a window that loses key status may not keep in front (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    stage->set_window_active(false);
    // assert the bubble left and every timer stopped, because a blur is not a grace (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AClickDismissesTheTooltip) {
    // arrange a shown bubble, which a press on the control dismisses (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act press the control, which is the gesture a tooltip must never cover (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // assert the bubble left even though the pointer is still on the control (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AEscapeDismissesTheTooltip) {
    // arrange a shown bubble, which a key press dismisses (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    albor::Event key{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape};
    stage->deliver(key);
    // assert the bubble left, because a key means the user moved on (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWheelDismissesTheTooltip) {
    // arrange a shown bubble, which a wheel dismisses because the content under it moved (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    albor::Event wheel{.kind = albor::EventKind::Wheel, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(wheel);
    // assert the bubble left, because what it described scrolled away (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ATooltipOverlayIsNotPartOfTheSemanticTree) {
    // arrange a shown bubble over a labelled button, which already announces a name (§8.3, §10.1)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    const albor::SemanticTree tree = albor::build_semantic_tree(stage->root());
    // assert the bubble paints no semantics of its own and the button carries the text as a description (§10.1)
    EXPECT_EQ(tree.find("Shows the hover text"), nullptr);
    const albor::SemanticNode* button = tree.find("Hover");
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->description(), "Shows the hover text");
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ABlurredWindowReArmsTheSameTooltip) {
    // arrange a shown bubble that the window hid when it lost key status (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    stage->set_window_active(false);
    ASSERT_TRUE(stage->root().overlays().empty());
    // act move over the same control after the window returns, which a blur must not suppress (§8.3)
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    // assert the same target arms again, because the pointer never moved off it (§8.3)
    EXPECT_EQ(stage->root().overlays().size(), 1U);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APointerCancelDismissesTheTooltip) {
    // arrange a shown bubble, which a cancelled gesture dismisses because the pointer may not return (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    albor::Event cancel{.kind = albor::EventKind::PointerCancel, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(cancel);
    // assert the bubble left with the cancelled interaction (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AContextMenuDismissesTheTooltip) {
    // arrange a shown bubble, which a context-menu request dismisses before the menu opens (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* hovered = nullptr;
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, tooltip_form(&hovered));
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    // act
    albor::Event menu{.kind = albor::EventKind::ContextMenu, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(menu);
    // assert the bubble left, because the menu is the surface the user asked for (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, APressDoesNotArmTheTooltipWhileHeld) {
    // arrange a window whose label carries hover text, which a label claims no drag for (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Label* hovered = nullptr;
    albor::RootBuilder form = [&hovered](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column owns the label, which is the only node under the pointer (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the label carries the hover text a held press must not present (§8.3)
        auto label = std::make_unique<albor::Label>(&engine, &text, "Hover");
        // the tooltip is the text the held press would otherwise arm (§8.3)
        label->set_tooltip("Shows the hover text");
        // the pointer is kept, because the assertion reads the node the press named (§8.3)
        hovered = label.get();
        // the label joins the column, which is the window tree (§8.1)
        column->add_child(std::move(label));
        return column;
    };
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    // act press and hold the label, which claims no capture, so the controller must suppress it itself (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    tips->advance(albor::TooltipController::ARM_DELAY);
    // assert nothing arms while the button is held, because a press is not a hover (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    EXPECT_EQ(tips->phase(), albor::TooltipPhase::Hidden);
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, ADragDoesNotArmTooltipsUnderThePointer) {
    // arrange two tooltipped buttons, where the first captures a press and the pointer drags onto the second (§8.3)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    albor::Button* first = nullptr;
    albor::Button* second = nullptr;
    albor::RootBuilder form = [&first, &second](albor::BindingEngine& engine, albor::TextEngine& text) {
        // the column stacks the two controls, which is the toolbar shape a drag crosses (§8.2)
        auto column = std::make_unique<albor::ColumnLayout>();
        // the first control captures the press, which makes it the drag owner (§8.3)
        auto drag = std::make_unique<albor::Button>(&engine, &text, "Drag");
        // the drag carries its own hover text, which must not appear with the button held (§8.3)
        drag->set_tooltip("Drags the row");
        // the pointer is kept, because the press lands on it (§8.3)
        first = drag.get();
        // the second control is the target the pointer crosses, which must stay quiet during the drag (§8.3)
        auto copy = std::make_unique<albor::Button>(&engine, &text, "Copy");
        // the second control carries hover text, which the release may arm (§8.3)
        copy->set_tooltip("Copies the row");
        // the pointer is kept, because the move reads its bounds (§8.3)
        second = copy.get();
        // the controls join the column, which is the window tree (§8.1)
        column->add_child(std::move(drag));
        column->add_child(std::move(copy));
        return column;
    };
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, form);
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::WindowStage* stage = application.stage(handle);
    ASSERT_NE(stage, nullptr);
    albor::TooltipController* tips = stage->tooltips();
    ASSERT_NE(tips, nullptr);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    // act press the first, then drag onto the second, which keeps the capture on the first (§8.3)
    albor::Event press{.kind = albor::EventKind::PointerDown, .position = albor::Point{5.0f, 5.0f}};
    stage->deliver(press);
    // the move lands inside the second control, which the capture routes to the first (§8.3)
    const albor::Point over_second{.x = second->bounds().x + 2.0f, .y = second->bounds().y + 2.0f};
    albor::Event move{.kind = albor::EventKind::PointerMove, .position = over_second};
    stage->deliver(move);
    tips->advance(albor::TooltipController::ARM_DELAY);
    // assert the drag owns the pointer, so the control under it does not arm a bubble (§8.3)
    EXPECT_TRUE(stage->root().overlays().empty());
    // act release over the second, which ends the capture and makes the hover current again (§8.3)
    albor::Event release{.kind = albor::EventKind::PointerUp, .position = over_second};
    stage->deliver(release);
    tips->advance(albor::TooltipController::ARM_DELAY);
    // assert the released control arms normally, because the drag is over (§8.3)
    ASSERT_EQ(stage->root().overlays().size(), 1U);
    const auto* view = dynamic_cast<const albor::TooltipView*>(stage->root().overlays().front().get());
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->text(), "Copies the row");
    // cleanup
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWheelOutsideThePopupDismissesItOnce) {
    // arrange a shown popup anchored to a trigger, which a wheel away from it dismisses (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t dismissals = 0;
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act a wheel turns outside the trigger, which dismisses the floating surface (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::Wheel, .position = albor::Point{400.0f, 300.0f}, .scroll = -1.0f});
    // assert the surface closed once and its control was told (§5.2)
    EXPECT_FALSE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 1U);
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AWheelOverTheTriggerKeepsThePopupOpen) {
    // arrange a shown popup anchored to a trigger, which owns the wheel in its own rectangle (§5.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(handle.valid());
    std::size_t dismissals = 0;
    const albor::WindowHandle popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{200.0f, 120.0f}, empty_form(), albor::Color::rgb(0.1f, 0.1f, 0.1f), [&dismissals] { dismissals++; });
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act a wheel turns on the trigger, which is not an outside dismissal (§5.2)
    application.window(handle)->on_platform_event(albor::Event{.kind = albor::EventKind::Wheel, .position = albor::Point{40.0f, 30.0f}, .scroll = -1.0f});
    // assert the popup stayed and its control was not told (§5.2)
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 0U);
    // act a wheel turns on the popup surface itself, which belongs to the menu (§5.1)
    application.window(popup)->on_platform_event(albor::Event{.kind = albor::EventKind::Wheel, .position = albor::Point{5.0f, 5.0f}, .scroll = -1.0f});
    // assert the popup still stayed, because the wheel did not leave its anchor (§5.2)
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(dismissals, 0U);
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(handle));
}

TEST(MainWindow, AForwardedRightOpensASubmenuAndEscapeClosesItFirst) {
    // arrange an open menu whose first row opens a submenu (§18.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::MenuItem* row = nullptr;
    albor::Menu* submenu = nullptr;
    const albor::WindowHandle popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{300.0f, 200.0f},
        [&row, &submenu](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            submenu = &menu->add_submenu("More", "more_row");
            submenu->add_item("Zoom In", "zoom_row");
            row = dynamic_cast<albor::MenuItem*>(menu->child_at(0));
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    ASSERT_TRUE(application.window(popup)->visible());
    // act the first row takes the focus and the right arrow opens its branch (§8.3, §18.2)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    ASSERT_NE(row, nullptr);
    ASSERT_TRUE(row->focused());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowRight});
    // assert the child opened while the popup stayed on screen (§18.2)
    ASSERT_NE(submenu, nullptr);
    EXPECT_TRUE(submenu->visible());
    EXPECT_TRUE(application.window(popup)->visible());
    // act the first escape closes only the child (§18.2)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert the parent menu stayed open with the row focus restored (§18.2)
    EXPECT_FALSE(submenu->visible());
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_TRUE(row->focused());
    // act the second escape reaches the root menu and dismisses it (§8.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Escape});
    // assert the whole surface left, because the cascade was already closed (§8.3)
    EXPECT_FALSE(application.window(popup)->visible());
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, ReturnOnASubmenuRowKeepsThePopupOpen) {
    // arrange a menu whose submenu row carries a child with one action (§18.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::Menu* submenu = nullptr;
    int activations = 0;
    const albor::WindowHandle popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{300.0f, 200.0f},
        [&submenu, &activations](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            submenu = &menu->add_submenu("More", "more_row");
            albor::MenuItem& zoom = submenu->add_item("Zoom In", "zoom_row");
            zoom.set_on_activate([&activations] { activations++; });
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    // act the submenu row is focused and return opens its child (§8.3, §18.2)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the branch opened without the popup closing, and the first child row took the focus (§18.2)
    ASSERT_NE(submenu, nullptr);
    EXPECT_TRUE(submenu->visible());
    EXPECT_TRUE(application.window(popup)->visible());
    EXPECT_EQ(activations, 0);
    // act return on the focused child row runs the leaf and closes the whole surface (§18.3)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::Return});
    // assert the leaf ran once and the popup left, because the cascade was spent (§18.3)
    EXPECT_EQ(activations, 1);
    EXPECT_FALSE(application.window(popup)->visible());
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AClosingPopupResetsAnOpenSubmenu) {
    // arrange an open menu with its submenu branch shown (§18.2)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::Menu* submenu = nullptr;
    albor::MenuItem* row = nullptr;
    const albor::WindowHandle popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{300.0f, 200.0f},
        [&submenu, &row](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            submenu = &menu->add_submenu("More", "more_row");
            submenu->add_item("Zoom In", "zoom_row");
            row = dynamic_cast<albor::MenuItem*>(menu->child_at(0));
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowRight});
    ASSERT_NE(submenu, nullptr);
    ASSERT_TRUE(submenu->visible());
    // act the popup is dismissed and shown again, which is the retained surface path (§5.1)
    application.close_popup(popup);
    application.show_popup(popup);
    // assert the tree reopened with no stale branch or focus (§18.2)
    EXPECT_FALSE(submenu->visible());
    ASSERT_NE(row, nullptr);
    EXPECT_FALSE(row->focused());
    // act the branch is opened again and the platform dismisses the surface natively (§5.1)
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowDown});
    application.window(owner)->on_platform_event(albor::Event{.kind = albor::EventKind::KeyDown, .key = albor::Key::ArrowRight});
    ASSERT_TRUE(submenu->visible());
    application.window(popup)->dismiss_popup();
    application.show_popup(popup);
    // assert the native dismissal also reset the branch, which is the platform close path (§5.1, §18.2)
    EXPECT_FALSE(submenu->visible());
    EXPECT_FALSE(row->focused());
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, APopupKeyTargetWithoutOverridesUsesTheDismissalDefaults) {
    // arrange a popup target that only implements the key offer (§5.1)
    struct Target final : albor::PopupKeyTarget
    {
        bool dispatch_popup_key(albor::Event&) override { return false; }
    };
    Target target;
    // act assert the defaults keep the ordinary popup rules and the close hook is callable (§5.1)
    EXPECT_TRUE(target.popup_escape_dismisses());
    EXPECT_TRUE(target.popup_activation_dismisses());
    target.popup_did_close();
}

TEST(MainWindow, APopupRoutesAcceleratorsThroughItsOwnersRegistry) {
    // arrange an owner whose stage borrows a window registry instead of the application one (§18.5)
    InstalledScope scope;
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle owner = application.create_window(albor::WindowOptions{}, empty_form());
    ASSERT_TRUE(owner.valid());
    albor::WindowStage* owner_stage = application.stage(owner);
    ASSERT_NE(owner_stage, nullptr);
    albor::CommandRegistry registry;
    owner_stage->set_command_registry(&registry);
    // act a menu popup opens over the owner, which never takes key status (§5.1)
    const albor::WindowHandle popup = application.open_popup(
        *application.root(owner), albor::Rect::from_origin_size(albor::Point{10.0f, 20.0f}, albor::Size{120.0f, 30.0f}), albor::Size{160.0f, 80.0f},
        [](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
            auto menu = std::make_unique<albor::Menu>(&engine, &text);
            menu->add_item("Row", "popup_row");
            return menu;
        },
        albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    ASSERT_TRUE(popup.valid());
    albor::WindowStage* popup_stage = application.stage(popup);
    ASSERT_NE(popup_stage, nullptr);
    // assert the popup routes accelerators through the owner's registry, so a key it receives reaches the owner's commands
    EXPECT_EQ(popup_stage->command_registry(), &registry);
    // cleanup
    application.destroy_popup(popup);
    EXPECT_TRUE(application.destroy_window(owner));
}

TEST(MainWindow, AWindowSourcesTheReadingDirectionFromTheLocale) {
    // arrange
    InstalledScope scope;
    albor::i18n::set_locale("en");
    albor::Application& application = albor::Application::instance();
    const albor::WindowHandle handle = application.create_window(albor::WindowOptions{}, [](albor::BindingEngine&, albor::TextEngine&) {
        auto row = std::make_unique<albor::RowLayout>();
        row->set_gap(5.0f);
        auto first = std::make_unique<FixedLeaf>();
        auto second = std::make_unique<FixedLeaf>();
        auto third = std::make_unique<FixedLeaf>();
        first->intrinsic = albor::Size{10.0f, 10.0f};
        second->intrinsic = albor::Size{20.0f, 10.0f};
        third->intrinsic = albor::Size{30.0f, 10.0f};
        row->add_child(std::move(first));
        row->add_child(std::move(second));
        row->add_child(std::move(third));
        return row;
    });
    ASSERT_TRUE(handle.valid());
    application.pump();
    albor::UiNode* root = application.root(handle);
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->child_count(), 3U);
    const float width = root->bounds().width;
    const float first_width = root->child_at(0)->bounds().width;
    const float second_width = root->child_at(1)->bounds().width;
    const float third_width = root->child_at(2)->bounds().width;
    // assert
    EXPECT_FLOAT_EQ(root->child_at(0)->bounds().x, 0.0f);
    EXPECT_FLOAT_EQ(root->child_at(1)->bounds().x, first_width + 5.0f);
    EXPECT_FLOAT_EQ(root->child_at(2)->bounds().x, first_width + second_width + 10.0f);
    // act
    albor::i18n::set_locale("fr");
    application.pump();
    // assert
    EXPECT_FLOAT_EQ(root->child_at(0)->bounds().x, 0.0f);
    // act
    albor::i18n::set_locale("ar");
    application.pump();
    // assert
    EXPECT_FLOAT_EQ(root->child_at(0)->bounds().x, width - first_width);
    EXPECT_FLOAT_EQ(root->child_at(1)->bounds().x, width - first_width - 5.0f - second_width);
    EXPECT_FLOAT_EQ(root->child_at(2)->bounds().x, width - first_width - second_width - third_width - 10.0f);
    // act
    albor::i18n::set_locale("en");
    application.pump();
    // assert
    EXPECT_FLOAT_EQ(root->child_at(0)->bounds().x, 0.0f);
    EXPECT_TRUE(application.destroy_window(handle));
}
