#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include "albor/runtime/property_id.h"

namespace albor
{
    // the identifier of a registered binding, where zero names no binding
    using BindingId = std::uint64_t;

    // the work a binding runs to produce the value of one property (§7.3)
    using BindingEvaluator = std::function<void()>;

    // the work a static binding runs, which carries its context as a plain pointer instead of capturing one (§13.3)
    using StaticBindingFn = void (*)(void* context);

    // the packed key a dependency map indexes on, which keeps two components from colliding on a shared slot (§7.2, §7.3)
    [[nodiscard]] constexpr std::uint64_t property_key(PropertyId id) { return (static_cast<std::uint64_t>(id.base) << 32) | static_cast<std::uint64_t>(id.slot); }

    // the eager push engine that propagates property changes along the dependency graph (§7.3, AD-04a, AD-04c)
    class BindingEngine
    {
    public:
        // the largest number of evaluation passes a settle may make before it declares a cycle (§7.3)
        static constexpr std::size_t EVALUATION_BUDGET = 64;

        // build an engine over no components, which begin_component then scopes
        BindingEngine() = default;

        BindingEngine(const BindingEngine&) = delete;
        BindingEngine& operator=(const BindingEngine&) = delete;
        BindingEngine(BindingEngine&&) = delete;
        BindingEngine& operator=(BindingEngine&&) = delete;
        ~BindingEngine() = default;

        // begin a component and hand out the base offset every property of it shares (§7.2, AD-04b)
        [[nodiscard]] std::uint32_t begin_component();

        // hand out the next property slot of the component that is currently open
        [[nodiscard]] PropertyId next_property_id();

        // install an evaluator that writes the target from its dependencies, returning zero when empty (§7.3)
        [[nodiscard]] BindingId bind(PropertyId target, std::vector<PropertyId> dependencies, BindingEvaluator evaluator);

        // install a static evaluator over caller-owned dependencies, returning zero when the function is null (§13.3)
        [[nodiscard]] BindingId bind_static(PropertyId target, std::span<const PropertyId> dependencies, StaticBindingFn evaluator, void* context);

        // remove a binding, which stops the engine evaluating it (§7.3)
        bool unbind(BindingId binding);

        // report whether a handle still names a registered binding
        [[nodiscard]] bool bound(BindingId binding) const;

        // hand out the target a registered binding writes, or the invalid id for a stale handle
        [[nodiscard]] PropertyId target(BindingId binding) const;

        // hand out the declared dependencies of a binding, in the order they were declared
        [[nodiscard]] const std::vector<PropertyId>& dependencies(BindingId binding) const;

        // report how many bindings depend on a property, which a test asserts on
        [[nodiscard]] std::size_t dependent_count(PropertyId source) const;

        // hand out the number of bindings that are still registered
        [[nodiscard]] std::size_t size() const;

        // hand out how many binding slots the engine holds, which counts dead slots a test asserts on (§7.3)
        [[nodiscard]] std::size_t binding_slot_count() const;

        // mark every binding that depends on a property dirty, which a property write calls (§7.3)
        void notify_changed(PropertyId source);

        // hand out the ratio the surface maps logical pixels onto, for bindings that resolve a physical length (§6, AD-27)
        [[nodiscard]] float surface_scale() const;

        // replace the surface ratio and notify the bindings that read a physical length (§6, AD-27)
        void set_surface_scale(float scale);

        // resolve a physical pixel length onto the logical pixels layout and paint use (§6, AD-27)
        [[nodiscard]] float logical_length(float physical) const;

        // mark one binding dirty without a property change, which an animation presence write calls (AD-04d)
        void invalidate(BindingId binding);

        // evaluate the dirty bindings in topological order until none remain or the budget is spent (§7.3, AD-04c)
        std::size_t settle();

        // hand out how many bindings are waiting to be evaluated
        [[nodiscard]] std::size_t dirty_count() const;

        // hand out how many evaluations the engine has performed, which a test asserts on
        [[nodiscard]] std::size_t evaluation_count() const;

        // report whether the last settle found a cycle or spent its whole budget with work remaining (§7.3, AD-04c)
        [[nodiscard]] bool cycle_detected() const;

        // forget the cycle diagnostic without running a settle, which a test clears a case with (§7.3)
        void clear_cycle();

    private:
        // one registered binding with the sources it reads and the work it runs
        struct Binding
        {
            // the property the evaluator writes
            PropertyId target;

            // the properties the evaluator reads, in declaration order
            std::vector<PropertyId> dependencies;

            // the shared callable survives self-rebinding, while the static path stays allocation free (§7.3)
            std::shared_ptr<BindingEvaluator> evaluator;

            // the static work that runs when the binding installed a plain function instead of a callable (§13.3)
            StaticBindingFn static_evaluator = nullptr;

            // the context the static work reads, which it cannot capture on its own (§13.3)
            void* static_context = nullptr;

            // report whether the binding still carries work, which is what a live handle means (§7.3)
            [[nodiscard]] bool registered() const { return (evaluator != nullptr && static_cast<bool>(*evaluator)) || static_evaluator != nullptr; }

            // whether the binding is waiting to be evaluated
            bool dirty = false;

            // whether the binding sits on the current topological walk, which finds a cycle (§7.3)
            bool visiting = false;

            // whether the binding already took its place in the order of the current pass (§7.3, AD-04a)
            bool ordered = false;

            // the generation this slot carries, which tells a stale handle from its replacement (§7.3)
            std::uint32_t generation = 1;
        };

        // find a binding by handle, returning null when the handle is stale
        [[nodiscard]] Binding* find(BindingId binding);

        // find a binding by handle for reading, returning null when the handle is stale
        [[nodiscard]] const Binding* find(BindingId binding) const;

        // claim a slot for a new binding, reusing a dead slot and advancing its generation (§7.3)
        [[nodiscard]] BindingId claim_slot(PropertyId target);

        // mark a binding dirty and append it to the active settle order when it is not ordered yet (§7.3)
        void mark_dirty(BindingId binding);

        // hand out the handle of the binding that writes a property, or zero when nothing does
        [[nodiscard]] BindingId producer_of(PropertyId target) const;

        // walk a binding depth first so the returned order evaluates sources before consumers (§7.3, AD-04a)
        void visit(BindingId binding, std::vector<BindingId>& order);

        // the binding slots, including dead slots waiting for reuse (§7.3)
        std::vector<Binding> m_bindings;

        // the dead slots a later binding may claim, which keeps a rebuild from growing storage (§7.3)
        std::vector<std::uint32_t> m_free_slots;

        // the order of the active settle, which a write extends while the pass runs (§7.3)
        std::vector<BindingId>* m_settle_order = nullptr;

        // the bindings that read each source property, which is the reverse edge of the graph (§7.3)
        std::unordered_map<std::uint64_t, std::vector<BindingId>> m_dependents;

        // the binding that writes each target property, which is the forward edge of the graph (§7.3)
        std::unordered_map<std::uint64_t, BindingId> m_producers;

        // the allocator that hands out component scoped property identifiers (§7.2)
        PropertyIdAllocator m_allocator;

        // how many evaluations the engine has performed
        std::size_t m_evaluations = 0;

        // whether the last settle found a cycle or spent its budget with work remaining (§7.3, AD-04c)
        bool m_cycle_detected = false;

        // the ratio the surface maps logical pixels onto, which starts at the identity (§6, AD-27)
        float m_surface_scale = 1.0f;
    };
} // namespace albor
