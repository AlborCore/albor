#include "albor/application/window_stage.h"

#include <atomic>
#include <chrono>

#include "albor/application/tooltip_controller.h"
#include "albor/core/dev_hook.h"
#include "albor/i18n/locale.h"
#include "albor/input/input_controller.h"
#include "albor/layout/padding_layout.h"
#include "albor/render/frame_profile.h"
#include "albor/render/frame_scene.h"
#include "albor/render/render_executor.h"
#include "albor/ui/dialog_control.h"
#include "albor/ui/focus_target.h"
#include "albor/ui/frame_pipeline.h"
#include "albor/ui/ui_node.h"
#include "albor/window/window.h"

namespace albor
{
    namespace
    {
        // the count a locale change increments, which a frame reads instead of the locale itself (§9.2)
        std::atomic<std::uint64_t> g_locale_generation{0};

        // the listener that marks a locale change, which holds no stage and touches no tree (§9.2)
        void note_locale_change() {
            // the count is the only state the listener writes, because a stage may come and go (§9.2)
            g_locale_generation.fetch_add(1, std::memory_order_relaxed);
        }
    } // namespace

    WindowStage::WindowStage(Window& window, RendererBackend& renderer, TextEngine& text, RootBuilder builder, const MainWindowConfig& config) :
        m_renderer(&renderer), m_window(&window), m_text(&text), m_always_render(config.always_render), m_scene_source(std::move(config.scene_source)) {
        // the tree is built once over the engines, because the widgets read them for the whole run (§8.1)
        std::unique_ptr<UiNode> root = builder ? builder(m_engine, text) : nullptr;
        // an application that draws by hand brings no tree, which is what the scene source is for (§6.1)
        m_has_tree = root != nullptr;
        // stage one owns the tree and the record pass, and an empty root is a window that draws by hand (§6.1)
        m_pipeline = std::make_unique<FramePipeline>(m_engine, root ? std::move(root) : std::make_unique<UiNode>());
        // the locale listener is registered once, because i18n keeps it for the process (§9.2)
        static const bool listening = [] {
            i18n::on_locale_changed(&note_locale_change);
            return true;
        }();
        (void)listening;
        // the generation is read before the direction, so a change between the two reaches the next frame (§9.2)
        m_locale_generation = g_locale_generation.load(std::memory_order_relaxed);
        // the locale is the declared input every container reads, which the composition root installs (§8.2, §9.2)
        m_reading_direction = i18n::direction();
        // the tree is mirrored before its first frame when the reader writes right to left (§8.2)
        m_pipeline->root().set_reading_direction(m_reading_direction);
        // the configured colour is kept, because a translucent surface has to clear transparent instead (§6.1)
        m_background = config.background;
        m_clear = m_background;
        m_pipeline->set_background(m_clear);
        // an engine that draws outlines hands the pipeline the resolver its embedded runs need (§6.1, §6.4, AD-34)
        m_pipeline->set_outline_resolver(text.glyph_outline_resolver());
        // stage two runs off the ui thread, so the ui thread is never blocked by drawing (§6.1, AD-18b)
        m_executor = std::make_unique<RenderExecutor>(m_renderer);
        m_pipeline->set_executor(m_executor.get());
        // the surface wraps the window's native layer, which the backend refuses when it cannot attach (§6.3, AD-16)
        m_surface = m_renderer->create_surface(window.native_handle(), window.metrics());
        if (!m_surface)
            return;
        m_pipeline->set_surface(m_surface.get());
        // a translucent surface shows the desktop through the card margin, so the scene clears transparent (§5.2, §6.1)
        apply_background();
        // the frame tick advances the animations, and their writes settle before the scene is recorded (§7.3, AD-04d)
        m_pipeline->set_animation_engine(&m_animations);
        // an animation asks the window for the frame its next pass needs, which is the window's pacing tick (§6.1, §7.3)
        m_animations.set_invalidation_handler([&window] { window.request_frame(); });
        // a settled graph reaches the same tick, because an invalidation is what a frame request means (§6.1, §7.3)
        m_pipeline->set_frame_request([&window] { window.request_frame(); });
        // the first delta is measured from now, because no frame has been built yet (§7.3)
        m_last_frame = std::chrono::steady_clock::now();
        // only a dialog owes the first focus, because an ordinary window does not steal the caret (§8.3)
        m_pending_initial_focus = window.options().role == WindowRole::Dialog;
        // the controller routes the normalized events into the tree (§8.3)
        m_input = std::make_unique<InputController>();
        m_input->attach(m_pipeline->root());
        // a window with a tree owns one hover tooltip, which it presents over that tree (§8.3)
        if (m_has_tree && window.options().role != WindowRole::Popup) {
            // the bubble floats over the root, which the pipeline owns for the run (§8.1, §8.3)
            m_tooltips = std::make_unique<TooltipController>(m_pipeline->root(), text, config.tooltip_style);
            // a subtree that leaves the tree is forgotten before it dies, so no timer names a destroyed node (§8.3)
            m_input->set_subtree_released_handler([this](UiNode* node) { m_tooltips->forget(node); });
        }
        // every window offers what automation observes, because a popup frame is a capture a client can read (§10.3)
        dev::bind_root(automation_binding(window.visible()));
    }

    void WindowStage::sync_reading_direction() {
        // the generation is read first, so a change after it is seen by the next frame (§9.2)
        const std::uint64_t generation = g_locale_generation.load(std::memory_order_relaxed);
        // an unchanged locale leaves the tree alone, because a walk per frame would be wasted work (§8.2)
        if (generation == m_locale_generation)
            return;
        // the generation is recorded first, so a change during the walk reaches the next frame (§9.2)
        m_locale_generation = generation;
        // the locale decides the direction, which the composition root reads for the containers (§9.2)
        const ReadingDirection direction = i18n::direction();
        // an unchanged direction leaves the arranged tree alone, because only a mirror moves children (§8.2)
        if (direction == m_reading_direction)
            return;
        // the direction is stored first, so the invalidation walks a tree that already knows the new one (§8.2)
        m_reading_direction = direction;
        // the whole tree receives the direction, which invalidates layout and relayouts the next build (§8.2)
        m_pipeline->root().set_reading_direction(direction);
    }

    WindowStage::~WindowStage() {
        // the release hook names the tooltip controller, which the member teardown releases before the tree (§8.3)
        if (m_input)
            m_input->set_subtree_released_handler({});
        // the dev extension is told the surface went away, because it must never read a destroyed window (§12.1, §5.2)
        if (m_surface && m_pipeline)
            dev::unbind_root(&m_pipeline->root());
    }

    bool WindowStage::wired() const {
        // every access dereferences this wiring, so the stage answers as one (§6.1)
        return m_surface != nullptr && m_pipeline != nullptr && m_executor != nullptr && m_input != nullptr;
    }

    void WindowStage::run_frame(const Window& window) {
        // an unwired stage has nothing to build, which the window betrayed at creation time (§6.1)
        if (!wired())
            return;
        // a locale change reaches the tree at this frame boundary, because the composition root owns the direction (§9.2)
        sync_reading_direction();
        // the tick interval is recorded before the frame work, because a stalled ui thread shows there first (§6.1)
        profile_ui_tick();
        // both flags are taken every tick, because a short circuit would leave the other to a later tick (§6.1)
        const bool refused = m_executor->consume_damage_refusal();
        const bool dropped = m_executor->consume_stale_drop();
        // a surface that never adopted the window's metrics is repaired here, because the executor may not (§6.1, D9.1)
        if (dropped && m_surface->metrics() != window.metrics()) {
            // the executor finished the dropped frame, so the surface may be resized on this thread (§6.1)
            m_executor->flush();
            // the repair is the stage's, which keeps a surface that refused the resize from building forever (§6.1)
            m_renderer->resize_surface(*m_surface, window.metrics());
            // a surface that still refuses the metrics leaves the repair to the application resize path (§6.1)
            if (m_surface->metrics() != window.metrics())
                return;
        }
        // a refused or stale-dropped frame asks for one rebuilt whole, which stage one answers here (§6.1)
        if (refused || dropped)
            m_pipeline->request_full_frame();
        // an application that owns its scene builds it here, and stage two still executes it off the ui thread (§6.1)
        if (m_scene_source) {
            const FrameProfileScope build_scope;
            const std::shared_ptr<const FrameScene> scene = m_scene_source(window.metrics(), m_frame_index);
            // the build time is read before the scene is checked, because a source may draw for a while and return nothing
            const double build_ms = build_scope.elapsed_ms();
            // a source that produced nothing has no frame to present, which is what an empty tick means (§6.1)
            if (!scene)
                return;
            if (m_frame_hook)
                m_frame_hook();
            const FrameProfileScope submit_scope;
            // the presented count is read before the hand off, because the render thread may finish the frame first (§5.2)
            const std::uint64_t presented = m_executor->executed_count();
            const bool submitted = m_executor->submit(*m_surface, scene);
            // the source path reports the same split as the tree path, so the two runs stay comparable (§6.1)
            profile_ui_frame(build_ms, submit_scope.elapsed_ms());
            m_frame_index++;
            // a popup's first presented frame is the shape the window server shadows (§5.2)
            if (submitted)
                note_frame_submitted(presented);
            return;
        }
        // the instant is read first, because the delta is measured against the frame before this one (§7.3)
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        // the delta is shared by every timer, because one frame is one clock for the tree (§7.3, §8.3)
        const float delta_seconds = std::chrono::duration<float>(now - m_last_frame).count();
        // the frame is dated before the work, because the next delta is measured from it (§7.3)
        m_last_frame = now;
        // a hover tooltip counts its delay on the same clock, so it needs no timer of its own (§8.3)
        if (m_tooltips)
            m_tooltips->advance(delta_seconds);
        // an idle tree skips the advance, which is what keeps a window with no animations cheap (§7.3)
        if (m_animations.active_count() == 0) {
            // the engine is told the gap happened, so an animation scheduled during it starts at the next frame (§7.3)
            m_animations.begin_idle();
        }
        else {
            // the animations run before the scene is recorded, so the frame carries the values they wrote (§7.3, AD-04d)
            m_pipeline->advance_animations(delta_seconds);
        }
        // stage one settles the graph and records the scene, stage two executes it (§6.1, AD-18)
        const FrameProfileScope build_scope;
        const std::shared_ptr<const FrameScene> scene = m_always_render ? m_pipeline->build(window.metrics()) : m_pipeline->build_if_dirty(window.metrics());
        // the build time is read before the scene is checked, because a clean tree still pays the settle and the record
        const double build_ms = build_scope.elapsed_ms();
        // a retained tree that found nothing dirty produces no scene, so the tick presents nothing (§6.1)
        if (!scene)
            return;
        // a dialog takes its first focus after the arrange pass, because focus needs bounds (§8.3)
        apply_initial_focus();
        // whatever an application derived from the settled graph is refreshed before the scene is presented (§6.1, §10.1)
        if (m_frame_hook)
            m_frame_hook();
        const FrameProfileScope submit_scope;
        // the presented count is read before the hand off, because the render thread may finish the frame first (§5.2)
        const std::uint64_t presented = m_executor->executed_count();
        const bool submitted = m_pipeline->submit(scene);
        // the build and the submit are what the ui thread spends on the frame, which the profile reports (§6.1)
        profile_ui_frame(build_ms, submit_scope.elapsed_ms());
        m_frame_index++;
        // a popup's first presented frame is the shape the window server shadows (§5.2)
        if (submitted)
            note_frame_submitted(presented);
    }

    void WindowStage::request_full_frame() {
        // the request marks the whole tree pending, which the next build spends on a full scene (§6.1)
        m_pipeline->request_full_frame();
    }

    void WindowStage::rearm_popup_shadow() {
        // a retained popup returning to screen is shadowed again from the frame it presents (§5.2)
        m_popup_shadow_invalidated = false;
    }

    void WindowStage::resized(RendererBackend& renderer, const Window& window) {
        // a stage that never drew has no surface to resize, which the layout invalidation still answers (§6.3)
        if (!wired())
            return;
        // the executor drains first, because the surface may still be in a frame (§6.1, D9.1)
        m_executor->flush();
        // the surface takes the metrics the window reported, which the next scene is built for (§5.3, D9.1)
        renderer.resize_surface(*m_surface, window.metrics());
        // a resized popup has a new shape, so its window shadow is recomputed from the next frame (§5.2)
        m_popup_shadow_invalidated = false;
        // a grant the resize changed decides the clear again, which a swapchain renews (§5.2, §6.1)
        apply_background();
        // a popup that lost the grant it was created with releases its margin, which a renewed swapchain reports (§5.2)
        reconcile_popup_grant();
        // the tree is remeasured, because the window now presents at other metrics (§8.2)
        m_pipeline->root().invalidate_layout();
    }

    void WindowStage::cancel_pointer_capture(PointerCancelReason reason) {
        // an unwired stage has no input to cancel, which the window betrayed at creation time (§8.3)
        if (!m_input)
            return;
        // the controller drops the drag and tells its node, because the window it belonged to lost the interaction (§8.3)
        m_input->cancel_pointer_capture(reason);
    }

    void WindowStage::clear_hover() {
        // an unwired stage has no hover to end, which the window betrayed at creation time (§8.3)
        if (!m_input)
            return;
        // the controller replays the exits, because the pointer left the surface its tree sits on (§8.3)
        m_input->clear_hover();
        // a bubble the pointer left leaves too, and the warm grace covers the next control (§8.3)
        if (m_tooltips)
            m_tooltips->pointer_left();
    }

    void WindowStage::set_window_active(bool active) {
        // an unwired stage has no focus manager to hide, which the window betrayed at creation time (§8.3)
        if (!m_input)
            return;
        // the manager hides the cue and keeps the owner while the window is inactive (§8.3)
        m_input->focus().set_window_active(active);
        // a window that loses key status dismisses its bubble, because it is no longer the surface in front (§8.3)
        if (!active && m_tooltips)
            m_tooltips->dismiss_transient();
    }

    void WindowStage::set_close_request(std::function<void()> handler) {
        // the callback is borrowed from the application, which owns the window lifetime (§5.2, §8.3)
        m_close_request = std::move(handler);
    }

    void WindowStage::deliver(Event& event) {
        // an unwired stage has no input to deliver, which the window betrayed at creation time (§8.3)
        if (!m_input)
            return;
        // the event routes first, which is what the caret the anchor follows answers (§8.3)
        m_input->deliver(event);
        // a hover tooltip follows the pointer and ends on the gestures that dismiss it (§8.3)
        if (m_tooltips) {
            // a captured drag owns the pointer, so no control under it may arm a tooltip (§8.3)
            if (!m_input->capturing() && (event.kind == EventKind::PointerMove || event.kind == EventKind::PointerDown || event.kind == EventKind::PointerUp))
                m_tooltips->set_target(m_input->hovered());
            // a press, a wheel, a key or a lost capture ends the bubble and suppresses the node it named (§8.3)
            if (event.kind == EventKind::PointerDown || event.kind == EventKind::Wheel || event.kind == EventKind::KeyDown || event.kind == EventKind::PointerCancel || event.kind == EventKind::ContextMenu)
                m_tooltips->dismiss();
        }
        // a dialog applies its keyboard conventions to a key no control claimed (§8.3)
        apply_dialog_key(event);
        // the focused node is where the caret lives, which the anchor is read against (§8.3)
        const UiNode* focused = m_input->focus().focused();
        const CaretTarget* target = dynamic_cast<const CaretTarget*>(focused);
        // a focus with no caret has no anchor to update, which is what keeps the last one (§8.3)
        if (target != nullptr)
            m_window->set_text_anchor(target->caret_rect());
        // a focus that edits a document publishes its selection, which is what an input method replaces by range (§8.3)
        if (const auto* document = dynamic_cast<const TextInputTarget*>(focused); document != nullptr)
            m_window->set_text_selection(document->selection_range());
    }

    void WindowStage::set_command_registry(CommandRegistry* registry) {
        // a stage that never wired has no input to route a key through, which the window betrayed at creation (§18.5)
        if (!m_input)
            return;
        // the registry is borrowed by the controller, which routes accelerators through it (§18.5)
        m_input->set_command_registry(registry);
    }

    CommandRegistry* WindowStage::command_registry() const {
        // a stage that never wired routes no accelerator (§18.5)
        if (!m_input)
            return nullptr;
        // the controller hands out the registry it borrowed, which a popup inherits from its owner (§18.5)
        return m_input->command_registry();
    }

    UiNode& WindowStage::root() const {
        // the tree is the one the pipeline drives, because the two stages are its two halves (§6.1, AD-18)
        return m_pipeline->root();
    }

    bool WindowStage::has_tree() const {
        // an application that draws by hand brought no tree, which is what the scene source is for (§6.1, §8.1)
        return m_has_tree;
    }

    void WindowStage::set_automation_visible(bool visible) {
        // an unwired stage has no surface or tree to offer, which the constructor already recorded (§6.1)
        if (!m_surface || !m_pipeline)
            return;
        // the rebinding carries the same handles and the new visibility, which the host replaces by root (§10.3)
        dev::bind_root(automation_binding(visible));
    }

    dev::WindowBinding WindowStage::automation_binding(bool visible) {
        // a popup offers its semantic tree without a patchable root, which the reload extension skips (§10.3)
        const bool popup = m_window != nullptr && m_window->options().role == WindowRole::Popup;
        // the binding carries every handle the extensions borrow and the facts a host reads (§10.3)
        return dev::WindowBinding{.root = &m_pipeline->root(), .engine = &m_engine, .text = m_text, .surface = m_surface.get(), .executor = m_executor.get(), .has_tree = m_has_tree && !popup, .popup = popup, .semantic_tree = m_has_tree, .visible = visible};
    }

    void WindowStage::set_background(Color background) {
        // an unwired stage clears nothing, which is the state it was refused in (§6.1)
        if (!wired())
            return;
        // the write replaces the configured colour, which a later frame reads through the grant (§6.1, §8.4)
        m_background = background;
        // the clear is derived again, because a translucent surface never clears with a plate (§5.2, §6.1)
        apply_background();
    }

    void WindowStage::reconcile_popup_grant() {
        // only a popup that reserved a margin has one to release, which every other window answers at once (§5.2)
        if (m_window == nullptr || m_window->options().role != WindowRole::Popup || m_window->options().content_inset <= 0.0f || m_popup_margin_released)
            return;
        // a surface that presents the alpha keeps its margin, because the card needs the room for its cast (§5.2)
        if (translucent())
            return;
        // the release is recorded first, because the writes below are not repeatable (§5.2)
        m_popup_margin_released = true;
        // the margin is read before it is cleared, because the card extent derives from it (§5.2)
        const float inset = m_window->options().content_inset;
        // the wrapper hands the card the surface it was sized for, which an opaque margin would only pad (§6.2)
        if (auto* padded = dynamic_cast<PaddingLayout*>(&m_pipeline->root()); padded != nullptr)
            padded->set_padding(0.0f);
        // the surface shrinks to the card first, because the placement reads the extent it applies (§5.2)
        const Size card{.width = m_window->options().size.width - inset * 2.0f, .height = m_window->options().size.height - inset * 2.0f};
        m_window->set_size(card);
        // the platform stops reserving a margin it can no longer present, which places the shrunken card (§5.2)
        m_window->set_content_inset(0.0f);
    }

    Color WindowStage::background() const {
        // the pipeline clears with the colour the last write derived, which a test reads back (§6.1)
        return m_clear;
    }

    bool WindowStage::translucent() const {
        // a stage without a surface presents nothing, so it carries no alpha (§6.2)
        if (m_surface == nullptr)
            return false;
        // the surface is the authority on the alpha its presentation carries (§6.2)
        return m_surface->translucent();
    }

    void WindowStage::apply_background() {
        // a translucent surface shows the desktop through the card margin, so the scene clears transparent (§5.2, §6.1)
        m_clear = m_surface != nullptr && m_surface->translucent() ? Color::rgba(0.0f, 0.0f, 0.0f, 0.0f) : m_background;
        // the pipeline is told the colour the surface actually clears with (§6.1)
        m_pipeline->set_background(m_clear);
    }

    void WindowStage::note_frame_submitted(std::uint64_t presented_before) {
        // only a popup the window server shadows has a shadow to recompute, which skips every other frame (§5.2)
        if (m_window == nullptr || m_window->options().role != WindowRole::Popup || m_popup_shadow_invalidated)
            return;
        // a platform that draws no window shadow has nothing to read from the frame, so no flush is owed (§5.2)
        if (!m_window->popup_shadow_from_window_server())
            return;
        // the frame must land before the shadow shape is read, which the server reads from it (§5.2)
        m_executor->flush();
        // a scene that did not present leaves the latch open, so a later frame retries the recompute (§5.2)
        if (m_executor->executed_count() == presented_before)
            return;
        // the platform recomputes the shadow from the frame it just presented (§5.2)
        m_window->invalidate_popup_shadow();
        // one invalidation per geometry is enough, because the card does not change shape per frame (§5.2)
        m_popup_shadow_invalidated = true;
    }

    void WindowStage::set_frame_hook(std::function<void()> hook) {
        // the hook is owned here, because it runs on every frame of this window and nowhere else (§6.1)
        m_frame_hook = std::move(hook);
    }

    std::uint64_t WindowStage::frame_count() const {
        // a tick that produced no scene counted no frame, which is what this reports (§6.1)
        return m_frame_index;
    }

    BindingEngine& WindowStage::binding_engine() {
        // the engine is a member, so a caller holding this reference never sees it replaced (§7.3)
        return m_engine;
    }

    TextEngine& WindowStage::text_engine() {
        // the engine is owned by the application and outlives the stage, so the borrow stays valid (§9.1)
        return *m_text;
    }

    AnimationEngine& WindowStage::animations() {
        // the engine is a member, so a widget holding this reference never sees it replaced (§7.3)
        return m_animations;
    }

    TooltipController* WindowStage::tooltips() const {
        // a stage without a tree presents no bubble, because a hand drawn window has nothing to hover (§8.3)
        return m_tooltips.get();
    }

    FocusManager& WindowStage::focus() {
        // the ring belongs to the input controller, which is the one path the keyboard walks (§8.3)
        return m_input->focus();
    }

    void WindowStage::apply_dialog_key(Event& event) {
        // a claimed key belongs to the control, which is what keeps a field's return out of the default (§8.3)
        if (event.handled || event.kind != EventKind::KeyDown || m_window == nullptr)
            return;
        // the conventions describe a dialog, so no other role carries them (§8.3)
        const WindowOptions& options = m_window->options();
        if (options.role != WindowRole::Dialog)
            return;
        // return runs the control the author marked as the dialog default (§8.3)
        if (event.key == Key::Return && options.dialog.return_invokes_default) {
            event.handled = press_dialog_control(true);
            return;
        }
        // escape runs the cancel control, or asks the application to close when none is named (§8.3)
        if (event.key == Key::Escape && options.dialog.escape_dismisses) {
            // a named cancel owns the key even while it refuses, so a disabled cancel blocks dismissal (§8.3)
            if (press_dialog_control(false)) {
                event.handled = true;
                return;
            }
            // a dialog that names no cancel asks the application to close it (§8.3)
            if (m_close_request) {
                m_close_request();
                event.handled = true;
            }
        }
    }

    bool WindowStage::press_dialog_control(bool wants_default) {
        // the control is found in the tree, because the author marks it in the source (§8.3)
        UiNode* target = nullptr;
        m_pipeline->root().visit([&target, wants_default](UiNode& node) {
            // a control already found is not replaced, because the first one in tree order is the authored one (§8.3)
            if (target != nullptr)
                return;
            // only a control declares the two roles, which a container never does (§8.3)
            auto* control = dynamic_cast<DialogControl*>(&node);
            if (control == nullptr)
                return;
            // the key selects one role, and a control may hold either (§8.3)
            if (wants_default ? !control->is_default() : !control->is_cancel())
                return;
            // the control is the authored one even while it refuses, which is what a disabled cancel means (§8.3)
            target = &node;
        });
        // a dialog that names no such control leaves the key to the application (§8.3)
        if (target == nullptr)
            return false;
        // a hidden or disabled control performs nothing, but the dialog still owns the key (§8.3)
        if (!target->visible_in_tree() || target->disabled())
            return true;
        // the press runs the same activation a click runs (§8.3)
        dynamic_cast<DialogControl*>(target)->press();
        return true;
    }

    void WindowStage::apply_initial_focus() {
        // the focus is placed once, because moving it later would undo what the user chose (§8.3)
        if (!m_pending_initial_focus || m_window == nullptr)
            return;
        // only a dialog carries the convention, and only when it asked for it (§8.3)
        const WindowOptions& options = m_window->options();
        if (options.role != WindowRole::Dialog || !options.dialog.focus_first_control)
            return;
        // the tree is arranged by the frame that just built, so focus has bounds to accept (§8.2, §8.3)
        m_pending_initial_focus = false;
        // an application that focused a control itself is not overridden (§8.3)
        if (m_input->focus().focused() != nullptr)
            return;
        // the first ordinary control wins, and the default is the fallback when every control is a dialog key (§8.3)
        UiNode* first = nullptr;
        UiNode* default_control = nullptr;
        UiNode* cancel_control = nullptr;
        m_pipeline->root().visit([&first, &default_control, &cancel_control](UiNode& node) {
            // a control already found is not replaced, because tree order is the focus order (§8.3)
            if (first != nullptr)
                return;
            // only a focus target is a control, because a container is not a caret stop (§8.3)
            if (dynamic_cast<const FocusTarget*>(&node) == nullptr)
                return;
            // the default is the first fallback, because return must reach it from an empty dialog (§8.3)
            auto* control = dynamic_cast<DialogControl*>(&node);
            if (control != nullptr && control->is_default()) {
                if (default_control == nullptr && FocusManager::focusable(node))
                    default_control = &node;
                return;
            }
            // the cancel key is the last fallback, because focusing it would make return cancel (§8.3)
            if (control != nullptr && control->is_cancel()) {
                if (cancel_control == nullptr && FocusManager::focusable(node))
                    cancel_control = &node;
                return;
            }
            // the first focusable ordinary control is where the caret enters (§8.3)
            if (FocusManager::focusable(node))
                first = &node;
        });
        // an ordinary control wins, then the default, and only then the cancel key (§8.3)
        UiNode* target = first != nullptr ? first : default_control;
        if (target == nullptr)
            target = cancel_control;
        // a tree with nothing focusable leaves the focus where it was (§8.3)
        if (target != nullptr)
            m_input->focus().request_focus(target);
    }
} // namespace albor
