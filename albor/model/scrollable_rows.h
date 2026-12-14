#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "albor/core/scrollable_content.h"
#include "albor/model/item_key.h"
#include "albor/ui/ui_node.h"

namespace albor::model
{
    // the rows a scroll container drives, which builds only the window and recycles the rest (§8.2, AD-13)
    template <typename TItem>
    class ScrollableRows final : public UiNode, public ScrollableContent
    {
    public:
        // the signature of a row builder, which materializes one row from its item (§18.1)
        using Builder = std::unique_ptr<UiNode> (*)(void* context, const TItem& item, std::size_t index);

        // the row updater writes an existing row from the item it now shows, and is plain too (§18.1)
        using Updater = void (*)(void* context, UiNode& row, const TItem& item, std::size_t index);

        // the signature of a key reader, which reads the identity an item carries (§18.1, AD-13)
        using KeyReader = ItemKey (*)(void* context, const TItem& item);

        // the rows are owned by the view, so it is not copyable (§8.1, §18.1)
        ScrollableRows(const ScrollableRows&) = delete;
        ScrollableRows& operator=(const ScrollableRows&) = delete;
        ScrollableRows(ScrollableRows&&) = delete;
        ScrollableRows& operator=(ScrollableRows&&) = delete;
        ~ScrollableRows() = default;

        // build a view over uniform rows of the given height, which is what makes an index a position (§8.2, AD-13)
        ScrollableRows(float row_extent, std::size_t recycle_limit) :
            m_row_extent(row_extent), m_recycle_limit(recycle_limit) {}

        // report the extent the whole content would take, which is what the scrollbar measures against (§8.2)
        [[nodiscard]] Size content_extent() const override {
            // a row height of zero has no extent at all, which is what an undeclared height means (§8.2)
            if (m_row_extent <= 0.0f)
                return Size{m_measured_size.width, 0.0f};
            // the content is as tall as the count of rows the items name (§8.2, AD-13)
            const std::size_t count = m_items == nullptr ? 0 : m_items->size();
            return Size{m_measured_size.width, static_cast<float>(count) * m_row_extent};
        }

        // build only the rows the window intersects, which keeps a long list cheap (§8.2, AD-13)
        void set_scroll_viewport(const ScrollViewport& viewport) override {
            // the window is stored first, so the reconcile walks a view that already knows it (§8.2)
            m_window = viewport;
            // the rows are rebuilt now, because the offset is what decides which ones exist (§8.2, AD-13)
            rebuild();
        }

        // measure the whole content rather than the built rows, because a scroll range needs the whole extent (§8.2)
        void measure(const SizeConstraints& constraints, Size& out_size) override {
            // the content takes the width it is offered and its full row count for the height (§8.2)
            const Size content{.width = constraints.maximum.width, .height = content_extent().height};
            // the result is clamped into the offered constraints, because a parent decision is final (§8.2)
            m_measured_size = constraints.constrain(content);
            // the parent reads the whole extent, which is what a scroll container needs (§8.2)
            out_size = m_measured_size;
        }

        void arrange(const Rect& bounds) override {
            // the assigned bounds replace the previous ones, while the measured size stands (§8.2)
            m_bounds = bounds;
            // the rows and their slots are walked together, because each needs its own index (§8.2, AD-13)
            for (std::size_t built = 0; built < child_count() && built < m_slots.size(); built++) {
                // the row sits at its own place in the content, which the viewport offset already moved (§8.2)
                const std::size_t index = m_slots[built].index;
                // the row fills the content width, because a log row spans the viewport (§8.2)
                const Rect row = Rect::from_origin_size(Point{.x = bounds.x, .y = bounds.y + static_cast<float>(index) * m_row_extent}, Size{.width = bounds.width, .height = m_row_extent});
                // the row is placed only when it asked for a pass or its place moved (§8.2)
                arrange_if_changed(*child_at(built), row);
            }
        }

        // override: take the height the container settled on, which is what the window divides by (§8.2, AD-13)
        void set_row_extent(float row_extent) override {
            // an unchanged height lays the same rows out, so nothing is rebuilt (§8.2)
            if (m_row_extent == row_extent)
                return;
            // the height is stored first, so the reconcile walks a view that already knows it (§8.2)
            m_row_extent = row_extent;
            // the content grew or shrank, so the whole window is decided again (§8.2, AD-13)
            rebuild();
        }

        // hand out the height one row takes, which is what the window divides by (§8.2)
        [[nodiscard]] float row_extent() const { return m_row_extent; }

        // take the items the rows are built from, which are borrowed rather than copied (§8.2)
        void set_items(const std::vector<TItem>& items) {
            // the items are borrowed, because the owner outlives the rows it feeds (§8.2)
            m_items = &items;
            // the item set changed, so every row is decided again; the address cannot decide it (§8.2, AD-13)
            rebuild();
        }

        // install the three plain functions the rows are built and matched through (§13.3)
        void set_view(Builder builder, Updater updater, KeyReader key_reader, void* context) {
            // a changed builder or updater cannot read rows the previous one made (§13.3, §18.1)
            const bool incompatible = m_builder != builder || m_updater != updater;
            // the built rows are released first, because the new updater would cast them wrongly (§18.1)
            if (incompatible)
                release_rows();
            // the view is swapped in place, so a window after this point uses the new functions (§13.3)
            m_builder = builder;
            m_updater = updater;
            m_key_reader = key_reader;
            // the context is what the plain functions read, because they cannot capture one (§13.3)
            m_context = context;
            // the rows were built by the previous view, so they are decided again (§18.1)
            rebuild();
        }

        // override: hand out how many rows the window built, which a list walks to overlay its states (§8.2, AD-13)
        [[nodiscard]] std::size_t materialized_row_count() const override { return materialized(); }

        // override: hand out the first item index the window covers, which maps a position to its item (§8.2, AD-13)
        [[nodiscard]] std::size_t first_row_index() const override { return first_index(); }

        // override: hand out the built row at a position, which is the child the window adopted there (§8.2, AD-13)
        [[nodiscard]] UiNode* row_node(std::size_t position) override { return child_at(position); }

        // hand out how many rows are built, which is the window rather than the item count (§8.2, AD-13)
        [[nodiscard]] std::size_t materialized() const { return child_count(); }

        // hand out the first item index the window covers, which is where the built rows begin (§8.2, AD-13)
        [[nodiscard]] std::size_t first_index() const { return m_first; }

        // hand out how many rows left the window and are held ready to be reused (§8.2, AD-13)
        [[nodiscard]] std::size_t recycled() const { return m_pool.size(); }

    private:
        // what one built row stands for, which is what places it in the content after a rebuild (§8.2, AD-13)
        struct Slot
        {
            // the identity this row was built for, which is what a later window matches on (§18.1, AD-13)
            ItemKey key;

            // the item index this row shows, which is its place in the content (§8.2, AD-13)
            std::size_t index = 0;
        };

        // release every built row and every pooled one, which is what an incompatible view change needs (§18.1, AD-13)
        void release_rows() {
            // the built rows leave the tree first, because the tree owns what it walks (§8.1)
            while (child_count() > 0)
                (void)remove_child(child_at(0));
            // the slots go with them, because no row stands behind a slot any more (§18.1)
            m_slots.clear();
            // the pool is released too, because a pooled row carries the old updater's expectations (§18.1)
            m_pool.clear();
        }

        // hand back the index range the window intersects, which is what virtualization decides (§8.2, AD-13)
        [[nodiscard]] std::pair<std::size_t, std::size_t> window_range() const {
            // without items or a row height there is no window to compute, so nothing is built (§8.2)
            if (m_items == nullptr || m_row_extent <= 0.0f)
                return {0, 0};
            // the top reaches back past the offset by the overscan, which is what hides a rebuild at the edge (§8.2)
            const float top = m_window.offset - m_window.overscan;
            // a negative top clamps to the first row, because there is nothing above the content (§8.2)
            const std::size_t first = static_cast<std::size_t>(std::max(0.0f, std::floor(top / m_row_extent)));
            // a window that starts past the end covers nothing, which is what scrolling past the last row does (§8.2)
            if (first >= m_items->size())
                return {m_items->size(), m_items->size()};
            // the bottom reaches past the viewport by the same overscan (§8.2)
            const float bottom = std::max(0.0f, m_window.offset + m_window.viewport.height + m_window.overscan);
            // the reach is how many rows reach that far, which is what the window covers (§8.2, AD-13)
            const std::size_t reach = static_cast<std::size_t>(std::ceil(bottom / m_row_extent));
            // the end is clamped to what the items hold, because there is no row past the last item (§8.2)
            return {first, std::min(m_items->size(), std::max(first, reach))};
        }

        // report whether the window names the rows the view shows, in order and at their positions (§8.2, AD-13)
        [[nodiscard]] bool window_in_place(const std::vector<ItemKey>& wanted, std::size_t first) const {
            // a different count is a row that entered or left, so the window must be placed (§18.1)
            if (wanted.size() != m_slots.size())
                return false;
            // each wanted identity is compared with the slot at its position, because order is part of the window (§18.1)
            for (std::size_t index = 0; index < wanted.size(); index++) {
                // the row must show the same identity and index, and it must still be a child (§8.1, §18.1)
                if (m_slots[index].key != wanted[index] || m_slots[index].index != first + index || child_at(index) == nullptr)
                    return false;
            }
            // every item names the row it already shows, so nothing has to move or be built (§18.1)
            return true;
        }

        // rebuild the window, keeping the rows that survived and recycling the rest (§8.2, AD-13)
        void rebuild() {
            // the window decides which items are built, which is the whole of virtualization (§8.2, AD-13)
            const auto [first, last] = window_range();
            // the first index is remembered, because a row's place in the content follows from it (§8.2)
            m_first = first;
            // without the three plain functions no row can be built, so the window stays empty (§13.3)
            if (m_items == nullptr || m_builder == nullptr || m_updater == nullptr || m_key_reader == nullptr) {
                // every built row leaves the tree, because no row can be shown without the functions (§18.1)
                while (child_count() > 0)
                    (void)remove_child(child_at(0));
                // the slots are emptied, because no row stands behind them any more (§18.1)
                m_slots.clear();
                return;
            }
            // the identities the window wants, which is what decides which built rows survive (§18.1, AD-13)
            std::vector<ItemKey> wanted;
            wanted.reserve(last - first);
            // each item in the window names the row it would show, which is what the match reads (§18.1, AD-13)
            for (std::size_t index = first; index < last; index++)
                wanted.push_back(m_key_reader(m_context, (*m_items)[index]));
            // a window that did not change is rewritten where it stands, so no row leaves and focus stays (§18.1, AD-13)
            if (window_in_place(wanted, first)) {
                // each row is updated from its item and measured again, because a content change moved it (§18.1)
                for (std::size_t index = 0; index < wanted.size(); index++) {
                    // the row is the one the slot names, which is the child at its position (§8.1, AD-13)
                    UiNode* const row = child_at(index);
                    // the row is rewritten from the item it now shows, which is what a content change is (§18.1)
                    m_updater(m_context, *row, (*m_items)[first + index], first + index);
                    // the row is measured as it stands, because the frame that changed it has no later measure (§8.2)
                    Size measured{};
                    row->measure(SizeConstraints::tight(Size{.width = m_window.viewport.width, .height = m_row_extent}), measured);
                }
                return;
            }
            // the built rows are indexed by the identity they were built for, so a match is not rebuilt (§18.1, AD-13)
            std::unordered_multimap<ItemKey, UiNode*> existing;
            existing.reserve(m_slots.size());
            // the slots and the children are walked together, because each row stands behind its slot (§8.2, AD-13)
            for (std::size_t built = 0; built < m_slots.size() && built < child_count(); built++) {
                // the row is indexed under its identity, which is what a later window matches (§18.1, AD-13)
                existing.emplace(m_slots[built].key, child_at(built));
            }
            // what one row of the next window is, which is its node and its place in the content (§18.1)
            struct NextRow
            {
                // the identity this row shows, which is what the next window matches against (§18.1, AD-13)
                ItemKey key;
                // the item index this row shows, which is its place in the content (§8.2, AD-13)
                std::size_t index = 0;
                // the node the row shows, which the tree owns once it is placed (§8.1)
                UiNode* node = nullptr;
                // the fresh row before the tree adopts it, which is empty for a surviving row (§8.1)
                std::unique_ptr<UiNode> owned;
            };
            // the next window is what the slots describe, in the order the content shows it (§8.2, AD-13)
            std::vector<NextRow> next;
            next.reserve(wanted.size());
            // every item in the window is placed, in item order, which is the order the content shows (§8.1, §18.1)
            for (std::size_t index = 0; index < wanted.size(); index++) {
                // the identity was decided in the wanted pass, which is what the match reads (§18.1, AD-13)
                const ItemKey& key = wanted[index];
                // a surviving row is looked up by its key, because a match must not rebuild what it matched (§18.1, AD-13)
                const auto found = existing.find(key);
                // a matched row survives, so its state is not lost to a window that kept its item (§18.1, AD-13)
                if (found != existing.end()) {
                    // the row joins the next window at its item index, and the tree keeps owning it (§8.1, §18.1)
                    next.push_back(NextRow{.key = key, .index = first + index, .node = found->second, .owned = nullptr});
                    // the survivor is consumed, because one item owns one row (§18.1, AD-13)
                    existing.erase(found);
                    continue;
                }
                // an unmatched row is filled after the rows that left are pooled, since the pool reuses them (§8.2, AD-13)
                next.push_back(NextRow{.key = key, .index = first + index, .node = nullptr, .owned = nullptr});
            }
            // the rows the window no longer names are detached, because they truly leave the tree (§8.1, §18.1)
            for (const auto& entry : existing) {
                // the row is handed back before it is pooled, because the tree owns it while it is built (§8.1)
                std::unique_ptr<UiNode> row = remove_child(entry.second);
                // a row the pool can take is held ready rather than built again (§8.2, AD-13)
                if (row != nullptr && m_pool.size() < m_recycle_limit)
                    m_pool.push_back(std::move(row));
            }
            // the rows the window wants that have no survivor are recycled or built (§8.2, AD-13)
            for (NextRow& row : next) {
                // a survivor already shows its item, so only a fresh row needs a node (§18.1)
                if (row.node != nullptr)
                    continue;
                // a pooled row is reused, which is what stops a scroll allocating per row (§8.2, AD-13)
                if (!m_pool.empty()) {
                    // the row is taken out of the pool, because one owner holds it (§8.2)
                    row.owned = std::move(m_pool.back());
                    // the pool shrinks by the row that took one (§8.2)
                    m_pool.pop_back();
                }
                // a builder with nothing to reuse is the only path that allocates a node (§8.2, AD-13)
                else
                    row.owned = m_builder(m_context, (*m_items)[row.index], row.index);
                // the node is read before it moves, because insert_child hands back the parent (§8.1)
                row.node = row.owned.get();
            }
            // the slots are the ones the placed rows stand for, which is what the arrange pass reads (§8.2)
            std::vector<Slot> slots;
            slots.reserve(next.size());
            // the rows are placed in item order without detaching the ones that stay (§8.1, §18.1)
            for (NextRow& row : next) {
                // a builder that returned nothing has no row to place, so the item goes unshown (§18.1)
                if (row.node == nullptr)
                    continue;
                // the position is where the content order puts the row, which is the next free slot (§8.1)
                const std::size_t position = slots.size();
                // a row already at its position keeps it, which is the whole of a content update (§8.1)
                if (child_at(position) != row.node) {
                    // a fresh row is adopted at its position, because the tree owns what it shows (§8.1)
                    if (row.owned != nullptr)
                        insert_child(position, std::move(row.owned));
                    // a surviving row is moved rather than detached, so focus and capture stay with it (§8.1, §8.3)
                    else
                        move_child(row.node, position);
                }
                // the row joins the order the slots describe, because the arrange pass walks the same order (§8.1, §8.2)
                slots.push_back(Slot{.key = row.key, .index = row.index});
            }
            // every row in the window is rewritten from the item it now shows, which is what a scroll changes (§18.1)
            for (std::size_t position = 0; position < slots.size(); position++) {
                // the row is the one the slots placed, which is the child at its position (§8.1, AD-13)
                UiNode* const row = child_at(position);
                // the item is read by the index the slot carries, because the window may have moved (§18.1)
                const TItem& item = (*m_items)[slots[position].index];
                // the row is rewritten from the item it now shows, which is all a recycled row needs (§18.1, AD-13)
                m_updater(m_context, *row, item, slots[position].index);
                // the row is measured here, because the frame that built it has already passed its measure pass (§8.2)
                Size measured{};
                row->measure(SizeConstraints::tight(Size{.width = m_window.viewport.width, .height = m_row_extent}), measured);
            }
            // the slots are the ones the placed rows stand for, which is what the arrange pass reads (§8.2)
            m_slots = std::move(slots);
        }

        // the height one row takes, which is what turns an index into a position (§8.2, AD-13)
        float m_row_extent = 0.0f;

        // how many rows may be held ready to be reused, which bounds what a long scroll costs (§8.2, AD-13)
        std::size_t m_recycle_limit = 32;

        // the items the rows are built from, which are borrowed because their owner outlives them (§8.2)
        const std::vector<TItem>* m_items = nullptr;

        // the window the scroll container is showing, which is what decides the rows (§8.2)
        ScrollViewport m_window;

        // the first item index the built rows cover, which is what places them in the content (§8.2, AD-13)
        std::size_t m_first = 0;

        // what each built row stands for, in the order the children were adopted (§8.2, AD-13)
        std::vector<Slot> m_slots;

        // the rows that left the window and are held ready to be written rather than rebuilt (§8.2, AD-13)
        std::vector<std::unique_ptr<UiNode>> m_pool;

        // the builder that materializes one row, which is a plain function over the context (§13.3)
        Builder m_builder = nullptr;

        // the updater that rewrites one row in place, which is a plain function over the context (§13.3)
        Updater m_updater = nullptr;

        // the reader that names the identity an item carries, which is a plain function over the context (§13.3)
        KeyReader m_key_reader = nullptr;

        // the context the three plain functions read, which they cannot capture on their own (§13.3)
        void* m_context = nullptr;
    };
} // namespace albor::model
