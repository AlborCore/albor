#include "albor/ui/ui_node.h"

#include "albor/animation/animation_engine.h"

#include <algorithm>
#include <utility>

namespace albor
{
    bool NodeIdentity::identified() const {
        // an author assigned id is the only identity automation may select on (AD-11)
        return !explicit_id.empty();
    }

    bool Modifiers::none() const {
        // a plain press carries no modifier, which is what a focus traversal expects (§8.3)
        return !shift && !control && !option && !command;
    }

    UiNode::UiNode() = default;

    UiNode::~UiNode() {
        // the children are owned, so detaching them here keeps a partially destroyed subtree consistent (§8.1)
        for (auto& child : m_children)
            child->m_parent = nullptr;
        // the overlays are owned too, so their parent link is cleared before the vectors unwind (§8.3)
        for (auto& overlay : m_overlays)
            overlay->m_parent = nullptr;
    }

    UiNode* UiNode::parent() const {
        // a root node has no parent (§8.1)
        return m_parent;
    }

    const std::vector<std::unique_ptr<UiNode>>& UiNode::children() const {
        // the children are handed out in insertion order (§8.1)
        return m_children;
    }

    std::size_t UiNode::child_count() const { return m_children.size(); }

    UiNode* UiNode::child_at(std::size_t index) const {
        // an index past the end names no child (§8.1)
        if (index >= m_children.size())
            return nullptr;
        return m_children[index].get();
    }

    UiNode& UiNode::add_child(std::unique_ptr<UiNode> child) {
        // a null child is refused rather than stored, so a failed allocation cannot become a dangling entry (§8.1)
        if (!child)
            return *this;
        // the child learns its parent before it is stored, so a handler that walks up finds one (§8.1)
        child->m_parent = this;
        // the child learns the engine this subtree already holds, because it joined after the tree was wired (§7.3)
        child->set_animation_engine(m_animations);
        // the child adopts the reading direction this subtree arranges in, because it joined late (§8.2)
        child->set_reading_direction(m_reading_direction);
        // a child joining a subtree takes its parent's window server cast rule (§5.2)
        child->set_shadow_suppressed(m_shadow_suppressed);
        // a fresh child has never drawn, so it starts dirty (§6.1)
        child->m_render_dirty = true;
        child->m_measure_dirty = true;
        child->m_arrange_dirty = true;
        m_children.push_back(std::move(child));
        // the observer sees the subtree after it is in the tree, which is when a late theme applies (§8.4)
        notify_attached(m_children.back().get());
        // adding a subtree changes what the parent draws, so the parent asks for a frame (§6.1)
        invalidate_layout();
        return *this;
    }

    UiNode& UiNode::insert_child(std::size_t index, std::unique_ptr<UiNode> child) {
        // a null child is refused rather than stored (§8.1)
        if (!child)
            return *this;
        // an index past the end appends, which is what a caller that computed an index from a stale tree wants (§8.1)
        const std::size_t position = std::min(index, m_children.size());
        child->m_parent = this;
        // the child learns the engine this subtree already holds, because it joined after the tree was wired (§7.3)
        child->set_animation_engine(m_animations);
        // the child adopts the reading direction this subtree arranges in, because it joined late (§8.2)
        child->set_reading_direction(m_reading_direction);
        // a child joining a subtree takes its parent's window server cast rule (§5.2)
        child->set_shadow_suppressed(m_shadow_suppressed);
        child->m_render_dirty = true;
        child->m_measure_dirty = true;
        child->m_arrange_dirty = true;
        m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(position), std::move(child));
        // the observer sees the subtree after it is in the tree, which is when a late theme applies (§8.4)
        notify_attached(m_children[position].get());
        // reordering a subtree changes what the parent draws (§6.1)
        invalidate_layout();
        return *this;
    }

    std::unique_ptr<UiNode> UiNode::remove_child(UiNode* child) {
        // the child is located by identity, because the tree owns the pointers (§8.1)
        const auto found = std::find_if(m_children.begin(), m_children.end(), [child](const std::unique_ptr<UiNode>& candidate) { return candidate.get() == child; });
        // a node that is not a child is not removed (§8.1)
        if (found == m_children.end())
            return nullptr;
        // the observer is told first, while the child is still alive and still in the tree (§8.3)
        notify_detaching(child);
        std::unique_ptr<UiNode> removed = std::move(*found);
        m_children.erase(found);
        // the detached node is a root again, so a later walk up does not reach a dying parent (§8.1)
        removed->m_parent = nullptr;
        // a detached subtree is no longer driven by a stage, so its animations are released (§7.3)
        removed->set_animation_engine(nullptr);
        // a detached subtree no longer lives in the shadowed surface, so its cast is restored (§5.2)
        removed->set_shadow_suppressed(false);
        // the subtree left the tree, so the parent asks for a frame (§6.1)
        invalidate_layout();
        return removed;
    }

    UiNode& UiNode::move_child(UiNode* child, std::size_t index) {
        // the child is located by identity, because the tree owns the pointers (§8.1)
        const auto found = std::find_if(m_children.begin(), m_children.end(), [child](const std::unique_ptr<UiNode>& candidate) { return candidate.get() == child; });
        // a node that is not a child has nowhere to move, so the call changes nothing (§8.1)
        if (found == m_children.end())
            return *this;
        // a position past the last child clamps to the last, because the list keeps one slot per child (§8.1)
        const std::size_t position = std::min(index, m_children.size() - 1);
        // a child already at the position keeps its place without a move (§8.1)
        if (static_cast<std::size_t>(found - m_children.begin()) == position)
            return *this;
        // the child is taken out before it is placed again, because the list holds it once (§8.1)
        std::unique_ptr<UiNode> moved = std::move(*found);
        m_children.erase(found);
        m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(position), std::move(moved));
        // the subtree never leaves, so no observer is told, and the new order asks for a frame (§6.1, §8.1)
        invalidate_layout();
        return *this;
    }

    const std::vector<std::unique_ptr<UiNode>>& UiNode::overlays() const {
        // the overlays are handed out in addition order, which is the paint and hit order (§8.3)
        return m_overlays;
    }

    UiNode& UiNode::add_overlay(std::unique_ptr<UiNode> overlay) {
        // a null overlay is refused rather than stored, so a failed allocation cannot become a dangling entry (§8.3)
        if (!overlay)
            return *this;
        // the overlay learns its parent before it is stored, so an event walk finds the tree it joined (§8.3)
        overlay->m_parent = this;
        // the overlay borrows the engine of the subtree it joined, because it may animate a dismissal (§7.3)
        overlay->set_animation_engine(m_animations);
        // the overlay adopts the reading direction too, because a popup faces the same reader (§8.2, §8.3)
        overlay->set_reading_direction(m_reading_direction);
        // an overlay joining a subtree takes its parent's window server cast rule (§5.2)
        overlay->set_shadow_suppressed(m_shadow_suppressed);
        // a fresh overlay has never drawn, so it starts dirty (§6.1)
        overlay->m_render_dirty = true;
        overlay->m_measure_dirty = true;
        overlay->m_arrange_dirty = true;
        // the overlay is stored above the ordinary children, which is what makes it a layer (§8.3)
        m_overlays.push_back(std::move(overlay));
        // the observer sees the overlay after it is in the tree, which is when a late theme applies (§8.4)
        notify_attached(m_overlays.back().get());
        // an overlay changes what the root draws, so the frame is requested (§6.1)
        invalidate_layout();
        return *this;
    }

    std::unique_ptr<UiNode> UiNode::remove_overlay(UiNode* overlay) {
        // the overlay is located by identity, because the tree owns the pointers (§8.3)
        const auto found = std::find_if(m_overlays.begin(), m_overlays.end(), [overlay](const std::unique_ptr<UiNode>& candidate) { return candidate.get() == overlay; });
        // a node that is not an overlay is not removed (§8.3)
        if (found == m_overlays.end())
            return nullptr;
        // the observer is told first, while the overlay is still alive and still in the tree (§8.3)
        notify_detaching(overlay);
        // the pointer is moved out of the owning vector (§8.3)
        std::unique_ptr<UiNode> removed = std::move(*found);
        // the entry leaves the overlay list (§8.3)
        m_overlays.erase(found);
        // the detached overlay is a root again, so a later walk up does not reach a dying parent (§8.3)
        removed->m_parent = nullptr;
        // a detached overlay is no longer driven by a stage, so its animations are released (§7.3)
        removed->set_animation_engine(nullptr);
        // a detached overlay no longer lives in the shadowed surface, so its cast is restored (§5.2)
        removed->set_shadow_suppressed(false);
        // the overlay left the tree, so the root asks for a frame (§6.1)
        invalidate_layout();
        return removed;
    }

    void UiNode::measure(const SizeConstraints& constraints, Size& out_size) {
        // a container measures itself as the largest of its children, which is the measure phase of §8.2
        Size total{};
        // the offered ceiling travels down, because a parent knows the space the child has to fit in (§8.2)
        const SizeConstraints child_constraints = SizeConstraints::at_most(constraints.maximum);
        for (const auto& child : m_children) {
            // each child measures against that ceiling, so content wraps in the space the parent gives (§8.2, §9.1)
            Size child_size{};
            child->measure(child_constraints, child_size);
            // the container is at least as wide and as tall as its largest child (§8.2)
            total.width = std::max(total.width, child_size.width);
            total.height = std::max(total.height, child_size.height);
        }
        // the result is clamped into the offered constraints, because a parent decision is final (§8.2)
        m_measured_size = constraints.constrain(total);
        out_size = m_measured_size;
    }

    void UiNode::arrange(const Rect& bounds) {
        // the assigned bounds replace the previous ones, while the measured size stands as the measure settled it (§8.2)
        m_bounds = bounds;
        // the arrange phase pushes the same bounds into every child, which a container overrides (§8.2)
        for (const auto& child : m_children)
            arrange_if_changed(*child, bounds);
    }

    void UiNode::render(RenderContext& context) {
        // the node opacity goes on first, because every child below draws inside it (§6.1)
        push_opacity(context);
        // a plain container still records its common border and cast here (§6.1, §8.4)
        if (!m_bounds.empty()) {
            // the cast goes down first, because a shadow sits behind the shape that throws it (§6.2)
            if (!m_drop_shadow.empty())
                context.draw_shadow(m_bounds, 0.0f, m_drop_shadow);
            // the border is an outline with no fill, because a layout container has no face of its own (§6.1)
            const Paint border{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), .stroke = m_border_color, .stroke_width = m_border_width};
            // a zero width or transparent stroke records nothing, which keeps an unstyled container free (§6.2)
            if (border.strokes())
                context.draw_rect(m_bounds, border);
        }
        // the children are recorded under that opacity, which is the whole of what this node draws (§6.1)
        render_children(context);
        // the opacity comes off last, so a sibling draws at the state this node found (§6.1)
        pop_opacity(context);
    }

    void UiNode::render_children(RenderContext& context) {
        // a partial build culls the subtrees that cannot reach the damaged region (§6.1)
        const bool culling = context.has_damage_filter();
        // the damage is in scene coordinates, which the current transform maps a subtree bound into (§6.2)
        const Rect damage = culling ? context.damage_filter() : Rect{};
        // a container draws nothing itself, but still records its children (§6.1)
        for (const auto& child : m_children) {
            // an invisible child is not visited, so the scene carries only what is on screen (§6.1)
            if (!child->visible())
                continue;
            // a subtree that cannot reach the damage paints nothing this frame, so it is skipped whole (§6.1)
            if (culling && context.transform().map(child->visual_bounds()).intersect(damage).empty())
                continue;
            child->render(context);
        }
        // overlays draw after the ordinary children, which is what puts a popup above its siblings (§8.3)
        for (const auto& overlay : m_overlays) {
            // a hidden overlay is not visited, so a dismissed popup leaves no commands (§6.1)
            if (!overlay->visible())
                continue;
            // an overlay that misses the damage is skipped like a child, because it paints nothing inside it (§6.1)
            if (culling && context.transform().map(overlay->visual_bounds()).intersect(damage).empty())
                continue;
            overlay->render(context);
        }
    }

    void UiNode::push_opacity(RenderContext& context) const {
        // a fully opaque node leaves the context alone, because pushing is what costs (§6.1)
        if (m_opacity >= 1.0f)
            return;
        // the state is pushed first, because a node dims only its own subtree (§6.1)
        context.save();
        // the node composes its own opacity onto whatever a parent already dimmed by (§6.1)
        context.set_opacity(context.opacity() * m_opacity);
    }

    void UiNode::pop_opacity(RenderContext& context) const {
        // a fully opaque node pushed nothing, so there is nothing to pop (§6.1)
        if (m_opacity >= 1.0f)
            return;
        // the state the save pushed comes back, so a sibling draws at the parent's own opacity (§6.1)
        context.restore();
    }

    bool UiNode::hit_test(Point logical_point) const {
        // a hidden node and every descendant below it are out of reach, which keeps a hidden page inert (§8.3)
        if (!visible_in_tree())
            return false;
        // the overlays are hit tested first, because a popup is the topmost thing on screen (§8.3)
        for (auto position = m_overlays.size(); position > 0; position--)
            if (m_overlays[position - 1]->hit_test(logical_point))
                return true;
        // the children are hit tested last added first, because the topmost one wins (§8.3)
        for (auto position = m_children.size(); position > 0; position--)
            if (m_children[position - 1]->hit_test(logical_point))
                return true;
        // a container with no visible content under the point is not a hit (§8.3)
        return false;
    }

    bool UiNode::visible_in_tree() const {
        // every ancestor decides as well, because hiding a page must hide everything it holds (§8.3)
        for (const UiNode* current = this; current != nullptr; current = current->parent()) {
            // one hidden ancestor makes the whole subtree unreachable (§8.3)
            if (!current->visible())
                return false;
        }
        // every node on the climb is visible, which is what input and focus read (§8.3)
        return true;
    }

    bool UiNode::accepts_focus() const {
        // an ordinary node is a focus stop, which a decorative container may override (§8.3)
        return true;
    }

    bool UiNode::focusable_children() const {
        // an ordinary node lets the walk enter its children, which a decorative subtree may decline (§8.3)
        return true;
    }

    PointerFocusPolicy UiNode::pointer_focus_policy() const {
        // the stored policy answers, because it is what the author wrote or the default take (§8.3)
        return m_pointer_focus_policy;
    }

    void UiNode::set_pointer_focus_policy(PointerFocusPolicy policy) {
        // the policy is stored first, so the next press decides with it (§8.3)
        m_pointer_focus_policy = policy;
        // the write is recorded, because an explicit policy outranks the context default (§8.3)
        m_pointer_focus_policy_set = true;
    }

    void UiNode::dispatch_event(Event&) {
        // the offer is the node, the dispatcher already walked the children and a second walk delivers twice (§8.3)
    }

    void UiNode::set_on_context_menu(std::function<void(Point)> handler) {
        // the handler belongs to this node, because a menu anchored at a child is not the parent's menu (§8.3)
        m_on_context_menu = std::move(handler);
    }

    bool UiNode::has_on_context_menu() const {
        // an installed callback is the whole of the answer, because a handler never runs without one (§8.3)
        return m_on_context_menu != nullptr;
    }

    bool UiNode::request_context_menu(Point logical_point) {
        // a node without a handler leaves the request to its ancestors, which is the bubble of §8.3
        if (!m_on_context_menu)
            return false;
        // a hidden or disabled node refuses the request, because it also refuses a hit test (§8.3)
        if (disabled() || !hit_test(logical_point))
            return false;
        // the handler reads the point against its own corner, which is the space a canvas draws in (§6.4, §8.3)
        m_on_context_menu(Point{logical_point.x - m_bounds.x, logical_point.y - m_bounds.y});
        return true;
    }

    const std::string& UiNode::tooltip() const {
        // the text is handed out as written, because the controller resolves the presentation (§8.3)
        return m_tooltip;
    }

    void UiNode::set_tooltip(std::string tooltip) {
        // an unchanged text shows the same bubble, so no frame is requested (§8.3)
        if (m_tooltip == tooltip)
            return;
        // the text is stored first, so a rebuild reads the value it was given (§8.3)
        m_tooltip = std::move(tooltip);
        // a visible tip is rebuilt on the next frame, which the invalidation requests (§8.3)
        invalidate();
    }

    bool UiNode::has_tooltip() const {
        // either source is enough, because a builder supplies content without a string (§8.3)
        return !m_tooltip.empty() || m_tooltip_builder != nullptr;
    }

    void UiNode::set_tooltip_builder(TooltipBuilder builder) {
        // the builder is stored as written, because a closure cannot be compared (§8.3)
        m_tooltip_builder = std::move(builder);
        // the content may change with the builder, so the next frame reads it (§8.3)
        invalidate();
    }

    bool UiNode::has_tooltip_builder() const {
        // an installed builder is the whole of the answer (§8.3)
        return m_tooltip_builder != nullptr;
    }

    std::unique_ptr<UiNode> UiNode::build_tooltip() const {
        // a node with no builder supplies no rich content, so the controller falls back to the text (§8.3)
        if (!m_tooltip_builder)
            return nullptr;
        // the builder owns the subtree it returns, which the controller adopts as an overlay (§8.3)
        return m_tooltip_builder();
    }

    const Rect& UiNode::bounds() const {
        // the bounds are the ones a parent assigned (§8.2)
        return m_bounds;
    }

    Rect UiNode::own_bounds() const {
        // a hidden node paints nothing, so it contributes no damage (§6.1)
        if (!m_visible)
            return Rect{};
        // the node starts with its own area, which a control's plate fills (§6.1)
        Rect visual = m_bounds;
        // a border strokes outside the plate by half its width, so the damage has to include that fringe (§6.1)
        if (m_bounds.empty() == false && border_width() > 0.0f)
            visual = visual.unioned(m_bounds.inflated(border_width()));
        // a drop shadow paints outside the shape by its offset and its blur reach (§6.2)
        if (m_bounds.empty() == false && m_drop_shadow.casts() && !m_shadow_suppressed) {
            // the blur reach is the fringe the cast adds around its offset rectangle (§6.1)
            const float reach = m_drop_shadow.blur_reach();
            // the cast's own rectangle moves with the offset before the reach grows it (§6.2)
            const Rect cast = Rect{.x = m_bounds.x + m_drop_shadow.offset.x - reach, .y = m_bounds.y + m_drop_shadow.offset.y - reach, .width = m_bounds.width + reach * 2.0f, .height = m_bounds.height + reach * 2.0f};
            // the cast joins the node's own area, because both are painted by this node (§6.1)
            visual = visual.unioned(cast);
        }
        // the node's own paint is what it contributes before its subtree draws (§6.1)
        return visual;
    }

    Rect UiNode::visual_bounds() const {
        // a hidden node paints nothing, so it contributes no damage and its subtree does not draw either (§6.1)
        if (!m_visible)
            return Rect{};
        // the node starts with its own area, which a control's plate fills (§6.1)
        Rect visual = own_bounds();
        // a child may paint outside the parent's bounds, so its visible area joins the subtree (§6.1)
        for (const auto& child : m_children) {
            // a hidden child paints nothing, and its own visual bounds already answers empty (§6.1)
            visual = visual.unioned(child->visual_bounds());
        }
        // an overlay is painted above the children and may leave the parent's bounds too (§8.3)
        for (const auto& overlay : m_overlays) {
            // the overlay's visible area is part of what this subtree can paint (§8.3)
            visual = visual.unioned(overlay->visual_bounds());
        }
        // the subtree's visible area is the whole damage a change in it can touch (§6.1)
        return visual;
    }

    const Size& UiNode::measured_size() const {
        // the measured size is what the measure phase produced (§8.2)
        return m_measured_size;
    }

    void UiNode::set_horizontal_align(Align align) {
        // an unchanged alignment relayouts nothing, because the arrangement did not change (§8.2)
        if (m_horizontal_align == align)
            return;
        // the alignment is stored first, so the invalidation walks a tree that already knows the new one (§8.2)
        m_horizontal_align = align;
        // a parent arranges from this, so the measure and arrange passes run again (§8.2)
        invalidate_layout();
    }

    Align UiNode::horizontal_align() const { return m_horizontal_align; }

    void UiNode::set_vertical_align(Align align) {
        // an unchanged alignment relayouts nothing, because the arrangement did not change (§8.2)
        if (m_vertical_align == align)
            return;
        // the alignment is stored first, so the invalidation walks a tree that already knows the new one (§8.2)
        m_vertical_align = align;
        // a parent arranges from this, so the measure and arrange passes run again (§8.2)
        invalidate_layout();
    }

    Align UiNode::vertical_align() const { return m_vertical_align; }

    void UiNode::set_reading_direction(ReadingDirection direction) {
        // the change is recorded before the walk, because only a move asks for a new pass (§8.2)
        const bool changed = m_reading_direction != direction;
        // the direction is stored first, so a child that reads it during the walk sees the adopted value (§8.2)
        m_reading_direction = direction;
        // a changed direction moves children, so the measure and arrange passes run again (§8.2)
        if (changed)
            invalidate_layout();
        // every child adopts the direction, so a detached subtree cannot keep a stale one (§8.2)
        for (const std::unique_ptr<UiNode>& child : m_children)
            child->set_reading_direction(direction);
        // every overlay adopts it too, because a popup is placed against the same reading direction (§8.3)
        for (const std::unique_ptr<UiNode>& overlay : m_overlays)
            overlay->set_reading_direction(direction);
    }

    ReadingDirection UiNode::reading_direction() const { return m_reading_direction; }

    void UiNode::invalidate() {
        // the node asks for its own visual area, which is what a focus ring, a hover state or a caret changes (§6.1)
        invalidate(visual_bounds());
    }

    void UiNode::invalidate(const Rect& damage) {
        // the node itself asks for a redraw (§6.1)
        m_render_dirty = true;
        // the redraw must reach the surface, so the request walks up to the root (§6.1)
        if (m_parent != nullptr) {
            // the parent narrows the area to what it shows, so a clipped away child damages nothing (§6.1)
            m_parent->invalidate(m_parent->clip_child_damage(damage));
            return;
        }
        // only the root accumulates the region, because it is the one the scene builder reads (§6.1)
        if (!damage.empty())
            m_damage_region = m_damage_region ? m_damage_region->unioned(damage) : damage;
        // only the root carries the handler, so exactly one frame is requested per invalidation (§6.1)
        if (m_invalidation_handler)
            m_invalidation_handler();
    }

    const std::optional<Rect>& UiNode::damage_region() const {
        // the root hands out what its subtree asked to redraw since the last frame (§6.1)
        return m_damage_region;
    }

    void UiNode::clear_damage_region() {
        // the frame consumed the region, so the next invalidation starts a fresh one (§6.1)
        m_damage_region = std::nullopt;
    }

    void UiNode::note_damage(const Rect& damage) {
        // an ancestor forwards the area to the root, which is where the scene builder reads it (§6.1)
        if (m_parent != nullptr) {
            m_parent->note_damage(damage);
            return;
        }
        // the root only stores a real area, because an empty one cannot leave anything untouched (§6.1)
        if (!damage.empty())
            m_damage_region = m_damage_region ? m_damage_region->unioned(damage) : damage;
    }

    void UiNode::invalidate_layout() {
        // a layout change also changes what the node draws (§8.2)
        m_render_dirty = true;
        // the measure and arrange passes both run, because a changed extent moves the node (§8.2)
        m_measure_dirty = true;
        // the arrange runs as well, because the measure may settle on new bounds (§8.2)
        m_arrange_dirty = true;
        // the request walks up to the root, which owns the frame scheduling (§8.2)
        if (m_parent != nullptr)
            m_parent->invalidate_layout();
        // only the root schedules a frame, so a deep change requests exactly one (§6.1)
        if (m_invalidation_handler && m_parent == nullptr)
            m_invalidation_handler();
    }

    void UiNode::invalidate_arrange() {
        // a change of position also changes what the node draws (§8.2)
        m_render_dirty = true;
        // only the arrange is marked, because the extent the last measure settled on is unchanged (§8.2)
        m_arrange_dirty = true;
        // the request walks up to the root, which owns the frame scheduling (§8.2)
        if (m_parent != nullptr)
            m_parent->invalidate_arrange();
        // only the root schedules a frame, so a deep change requests exactly one (§6.1)
        if (m_invalidation_handler && m_parent == nullptr)
            m_invalidation_handler();
    }

    void UiNode::invalidate_arrange_subtree() {
        // the subtree repaints, because the placement that follows can move it (§6.1)
        m_render_dirty = true;
        // the arrange runs even when the bounds this node is handed do not move (§8.2)
        m_arrange_dirty = true;
        // every child is stale for the same reason, because the passes skipped the whole subtree (§8.2)
        for (const auto& child : m_children)
            child->invalidate_arrange_subtree();
        // an overlay is placed by the same pass, so it carries the same stale placement (§8.3)
        for (const auto& overlay : m_overlays)
            overlay->invalidate_arrange_subtree();
    }

    bool UiNode::pointer_focus_policy_authored() const {
        // only a written policy outranks the context, because a default is not a decision (§8.3)
        return m_pointer_focus_policy_set;
    }

    void UiNode::arrange_if_changed(UiNode& child, const Rect& bounds) {
        // a child that asked for no pass and would not move keeps the placement it already has (§8.2)
        if (!child.m_measure_dirty && !child.m_arrange_dirty && child.m_bounds == bounds)
            return;
        // the old extent is read first, because a move leaves pixels where the child used to draw (§8.2)
        const Rect old_visual = child.visual_bounds();
        // anything else is arranged, because the pass or the move is what the child is owed (§8.2)
        child.arrange(bounds);
        // both extents are damaged, clipped to what this node shows, which makes an arrange only frame partial (§6.1)
        child.note_damage(clip_child_damage(old_visual.unioned(child.visual_bounds())));
    }

    Rect UiNode::clip_child_damage(const Rect& damage) const {
        // a node that paints every child whole narrows nothing, which is the ordinary container (§6.1)
        return damage;
    }

    bool UiNode::render_dirty() const { return m_render_dirty; }

    bool UiNode::layout_dirty() const { return m_measure_dirty || m_arrange_dirty; }

    bool UiNode::measure_dirty() const { return m_measure_dirty; }

    bool UiNode::arrange_dirty() const { return m_arrange_dirty; }

    void UiNode::clear_dirty() {
        // the flags clear after a frame, so the next invalidation is distinguishable (§6.1)
        m_render_dirty = false;
        // both layout flags clear together, because a finished frame settled both passes (§6.1)
        m_measure_dirty = false;
        // the arrange flag clears with them, because the same frame placed every node (§6.1)
        m_arrange_dirty = false;
        // the children cleared as well, because a frame covers the whole subtree (§6.1)
        for (const auto& child : m_children)
            child->clear_dirty();
    }

    bool UiNode::visible() const { return m_visible; }

    bool UiNode::disabled() const {
        // a plain node is never disabled, because only a control carries the state (§8.3)
        return false;
    }

    void UiNode::set_visible(bool visible) {
        // an unchanged visibility invalidates nothing (§6.1)
        if (m_visible == visible)
            return;
        // a node about to hide is told first, while it is still in the tree and still hoverable (§8.3)
        if (!visible)
            notify_detaching(this);
        // the flag is stored first, so the invalidation walks a subtree that already knows it is hidden (§6.1)
        m_visible = visible;
        // a subtree that returns to the frame was skipped by both passes, so its placement is stale (§8.2)
        if (visible)
            invalidate_arrange_subtree();
        // showing or hiding a node changes what the frame contains (§6.1)
        invalidate_layout();
    }

    void UiNode::set_opacity(float opacity) {
        // the value is clamped into the unit range, because a binding computed from data can land outside it (§6.1)
        const float clamped = std::clamp(opacity, 0.0f, 1.0f);
        // an unchanged opacity invalidates nothing, because the node looks the same (§6.1)
        if (m_opacity == clamped)
            return;
        // the opacity is stored first, so the invalidation walks a tree that already knows the new one (§6.1)
        m_opacity = clamped;
        // an opacity change is visual only, because the node still occupies the same space (§6.1)
        invalidate();
    }

    float UiNode::opacity() const {
        // the opacity is what the author set, because the tree does not fold its parents in (§6.1)
        return m_opacity;
    }

    void UiNode::set_border_width(float width) {
        // a negative width is no border, because a stroke cannot be narrower than nothing (§6.1)
        const float clamped = std::max(0.0f, width);
        // an unchanged authored width invalidates nothing, because the node looks the same (§6.1)
        if (m_border_width_set && m_border_width == clamped)
            return;
        // the old extent is read before the stroke changes, because a narrower border has to erase its old fringe (§6.1)
        const Rect old_visual = visual_bounds();
        // the width is stored first, so the invalidation walks a tree that already knows the new one (§6.1)
        m_border_width = clamped;
        // the write is recorded, because an explicit stroke outranks the theme metric (§8.4)
        m_border_width_set = true;
        // both extents are damaged, because a border that shrank still leaves pixels where it used to be (§6.1)
        invalidate(old_visual.unioned(visual_bounds()));
    }

    float UiNode::border_width() const {
        // the width is what the author set, because a theme owns its own roles (§6.1)
        return m_border_width;
    }

    void UiNode::set_border_color(Color color) {
        // an unchanged authored colour invalidates nothing, because the node looks the same (§6.1)
        if (m_border_color_set && m_border_color == color)
            return;
        // the colour is stored first, so the invalidation walks a tree that already strokes the new one (§6.1)
        m_border_color = color;
        // the write is recorded, because an explicit border outranks the theme role (§8.4)
        m_border_color_set = true;
        // a border change is visual only, because it does not move the node (§6.1)
        invalidate();
    }

    Color UiNode::border_color() const {
        // the colour is what the author set, because it is independent of the fill (§6.1)
        return m_border_color;
    }

    bool UiNode::border_color_authored() const {
        // the flag is the difference between an authored colour and the literal default (§8.4)
        return m_border_color_set;
    }

    bool UiNode::border_width_authored() const {
        // the flag is the difference between an authored width and the literal default (§8.4)
        return m_border_width_set;
    }

    void UiNode::set_drop_shadow(Shadow shadow) {
        // an unchanged authored shadow invalidates nothing, because the node looks the same (§6.1)
        if (m_drop_shadow_set && m_drop_shadow == shadow)
            return;
        // the old extent is read before the cast changes, because a removed shadow has to erase its old reach (§6.1)
        const Rect old_visual = visual_bounds();
        // the shadow is stored first, so the invalidation walks a tree that already casts the new one (§6.1)
        m_drop_shadow = shadow;
        // the write is recorded, because an explicit empty cast outranks a theme role (§6.2)
        m_drop_shadow_set = true;
        // the write damages both extents, because the first authored cast may clear a theme role (§6.2)
        invalidate(old_visual.unioned(visual_bounds()));
    }

    const Shadow& UiNode::drop_shadow() const {
        // the cast is what the author set, because the tree does not invent one (§6.1)
        return m_drop_shadow;
    }

    bool UiNode::drop_shadow_authored() const {
        // the flag is the difference between an authored empty cast and an unwritten one (§6.2)
        return m_drop_shadow_set;
    }

    void UiNode::set_shadow_suppressed(bool suppressed) {
        // an unchanged flag repaints nothing, because the cast it hides is already hidden (§6.1)
        if (m_shadow_suppressed == suppressed)
            return;
        // the old area is damaged, because a cast that reappears has to repaint where it falls (§6.1)
        const Rect old_visual = visual_bounds();
        // the flag is stored first, so the invalidation walks a tree that already knows who paints the cast (§5.2)
        m_shadow_suppressed = suppressed;
        // every descendant inherits the rule, because the window server shadows the whole surface (§5.2)
        for (const std::unique_ptr<UiNode>& child : m_children)
            child->set_shadow_suppressed(suppressed);
        // every overlay inherits it too, because a floating layer over the popup is still in its window (§5.2)
        for (const std::unique_ptr<UiNode>& overlay : m_overlays)
            overlay->set_shadow_suppressed(suppressed);
        // both extents are damaged, because the cast changes what the window paints (§6.1)
        invalidate(old_visual.unioned(visual_bounds()));
    }

    bool UiNode::shadow_suppressed() const {
        // the flag is inherited from the root the popup marked (§5.2)
        return m_shadow_suppressed;
    }

    void UiNode::set_invalidation_handler(std::function<void()> handler) {
        // the handler belongs to the root, so a caller installs it on the root alone (§6.1)
        m_invalidation_handler = std::move(handler);
    }

    void UiNode::set_detaching_handler(std::function<void(UiNode*)> handler) {
        // the handler belongs to the root, so a caller installs it on the root alone (§8.3)
        m_detaching_handler = std::move(handler);
    }

    void UiNode::set_attached_handler(std::function<void(UiNode*)> handler) {
        // the handler belongs to the root, so a caller installs it on the root alone (§8.4)
        m_attached_handler = std::move(handler);
    }

    void UiNode::notify_attached(UiNode* node) {
        // the nearest observer answers, because a controller may be installed over a subtree (§8.4)
        for (UiNode* current = this; current != nullptr; current = current->m_parent) {
            // a node with no observer passes the notification upward, which is the root in the usual case (§8.4)
            if (!current->m_attached_handler)
                continue;
            // the handler is handed the node, which is alive and in the tree, so a theme can walk it (§8.4)
            current->m_attached_handler(node);
            return;
        }
    }

    void UiNode::notify_detaching(UiNode* node) {
        // the notification climbs to the root, because only the root carries the handler (§8.3)
        if (m_parent != nullptr) {
            m_parent->notify_detaching(node);
            return;
        }
        // a root with no observer has nothing to tell, because nobody is watching the tree (§8.3)
        if (!m_detaching_handler)
            return;
        // the handler is handed the node, which is still alive, so it can replay the state it holds (§8.3)
        m_detaching_handler(node);
    }

    const NodeIdentity& UiNode::identity() const {
        // the identity is what automation and semantics read (AD-11)
        return m_identity;
    }

    void UiNode::set_explicit_id(std::string id) {
        // the author assigned id is authoritative and is never overwritten by a correlation hint (AD-11)
        m_identity.explicit_id = std::move(id);
    }

    void UiNode::set_node_id(NodeId node) {
        // the in tree identifier is a correlation hint, which automation must never select on (AD-11)
        m_identity.node = node;
    }

    void UiNode::set_animation_engine(AnimationEngine* engine) {
        // the engine is borrowed, because the pipeline and the stage own it (§7.3)
        m_animations = engine;
        // the node retires or restarts the work it scheduled through the old engine (§7.3)
        on_animation_engine_changed(engine);
        // every child is handed the same engine, so a widget nested anywhere can schedule (§7.3)
        for (const std::unique_ptr<UiNode>& child : m_children)
            child->set_animation_engine(engine);
        // every overlay is handed the same engine too, because it may animate a dismissal (§7.3)
        for (const std::unique_ptr<UiNode>& overlay : m_overlays)
            overlay->set_animation_engine(engine);
    }

    void UiNode::on_animation_engine_changed(AnimationEngine* engine) {
        // a plain node schedules nothing, so a change of engine leaves it as it is (§7.3)
        (void)engine;
    }

    AnimationEngine* UiNode::animation_engine() const {
        // the engine is the one the pipeline handed down, which is null when none was (§7.3)
        return m_animations;
    }

    void UiNode::visit(const std::function<void(UiNode&)>& visitor) {
        // the node itself comes before its children, which is the order a depth first walk uses (§8.1)
        visitor(*this);
        for (const auto& child : m_children)
            child->visit(visitor);
    }

    void UiNode::visit(const std::function<void(const UiNode&)>& visitor) const {
        // the node itself comes before its children, which is the order a depth first walk uses (§8.1)
        visitor(*this);
        for (const auto& child : m_children)
            // the const overload is named explicitly, because a const unique_ptr still yields a mutable child (§8.1)
            static_cast<const UiNode&>(*child).visit(visitor);
    }
} // namespace albor
