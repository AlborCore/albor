#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "albor/model/item_key.h"
#include "albor/ui/ui_node.h"

namespace albor::model
{
    // the row view a repeater owns, which materializes one node per item and reconciles them by identity (§18
    template <typename TItem>
    class KeyedView
    {
    public:
        // the signature of a row builder, which materializes one row from its item (§13
        using Builder = std::unique_ptr<UiNode> (*)(void* context, const TItem& item, std::size_t index);
        // the row updater writes an existing row from the item it now shows, and is plain too (§13
        using Updater = void (*)(void* context, UiNode& row, const TItem& item, std::size_t index);

        // the signature of a key reader, which reads the identity an item carries (§18.1, AD-13)
        using KeyReader = ItemKey (*)(void* context, const TItem& item);

        // build a view whose rows live inside the given parent at the given offset (§18.1, AD-13)
        KeyedView(UiNode* parent, std::size_t offset) :
            m_parent(parent), m_offset(offset) {}

        // the rows are owned by the parent node, so the view is not copyable (§8.1, §18.1)
        KeyedView(const KeyedView&) = delete;
        KeyedView& operator=(const KeyedView&) = delete;
        KeyedView(KeyedView&&) = delete;
        KeyedView& operator=(KeyedView&&) = delete;
        ~KeyedView() = default;

        // reconcile the rows against the given items, which matches by key and touches only what differs (§18.1, AD-13)
        void reconcile(void* context, std::span<const TItem> items, Builder builder, Updater updater, KeyReader key_reader) {
            // a content only update keeps every row in place, so each one is rewritten where it stands (§18.1)
            if (rows_in_place(context, items, key_reader)) {
                // the row is updated from the item it now shows, which is what makes a keystroke cheap (§18.1, AD-13)
                for (std::size_t index = 0; index < items.size(); index++)
                    updater(context, *m_rows[index].node, items[index], index);
                return;
            }
            // the rows the items still name are matched by identity, because a match must keep its row (§18.1, AD-13)
            std::unordered_multimap<ItemKey, UiNode*> matched;
            matched.reserve(m_rows.size());
            // every row the view holds joins the match, because an item may still name it (§18.1, AD-13)
            for (const Row& row : m_rows) {
                // a row with no node has nothing to match, because the builder returned nothing for it (§18.1)
                if (row.node == nullptr)
                    continue;
                // the row is indexed under its key, so the item that carries it finds it (§18.1, AD-13)
                matched.emplace(row.key, row.node);
            }
            // the fresh rows are held here until the parent adopts them, because the tree owns what it walks (§8.1)
            std::vector<std::unique_ptr<UiNode>> fresh(items.size());
            // the order is rebuilt in item order, which is the order the view shows (§18.1)
            std::vector<Row> next;
            next.reserve(items.size());
            // each item is placed, because the parent order follows the item order (§8.1, §18.1)
            for (std::size_t index = 0; index < items.size(); index++) {
                // the item is the one this row shows, which is what the builder and the updater both read (§18.1)
                const TItem& item = items[index];
                // the identity decides whether the row is reused, which is the whole point of the key (§18.1, AD-13)
                const ItemKey key = key_reader(context, item);
                // the surviving rows are searched, because a match is what keeps the row alive (§18.1, AD-13)
                const auto found = matched.find(key);
                // a matched row is updated rather than rebuilt, so its state survives the reconcile (§18.1, AD-13)
                if (found != matched.end()) {
                    // the row is updated in place, which is what makes a move a move rather than a rebuild (§18.1, AD-13)
                    updater(context, *found->second, item, index);
                    // the row joins the fresh order, and its owner stays the parent during the reconcile (§8.1, §18.1)
                    next.push_back(Row{.key = key, .node = found->second});
                    // the survivor is consumed, because one item owns one row (§18.1, AD-13)
                    matched.erase(found);
                    continue;
                }
                // an unmatched item has no row, so one is materialized for it (§18.1)
                fresh[index] = builder(context, item, index);
                // the new row joins the fresh order, and the fresh vector keeps it alive (§8.1, §18.1)
                next.push_back(Row{.key = key, .node = fresh[index].get()});
            }
            // the rows are placed in item order without detaching the ones that stay (§8.1, §18.1)
            for (std::size_t index = 0; index < next.size(); index++) {
                // a builder that returned nothing has no node to place, so the item goes unshown (§18.1)
                if (next[index].node == nullptr)
                    continue;
                // the position is where the item order puts the row, which the parent shows (§8.1, §18.1)
                const std::size_t position = m_offset + index;
                // a row already at its position keeps it, which is the whole of a content update (§8.1)
                if (m_parent->child_at(position) == next[index].node)
                    continue;
                // a fresh row is adopted at its position, because the parent owns what it shows (§8.1)
                if (fresh[index] != nullptr) {
                    m_parent->insert_child(position, std::move(fresh[index]));
                    continue;
                }
                // a surviving row is moved rather than detached, so focus and capture stay with it (§8.1, §8.3)
                m_parent->move_child(next[index].node, position);
            }
            // whatever the items no longer name is destroyed here, which is what removes a row (§18.1, AD-13)
            for (const auto& entry : matched)
                (void)m_parent->remove_child(entry.second);
            // the fresh order replaces the old one, which is what a reconcile leaves behind (§18.1)
            m_rows = std::move(next);
        }

        // move the position the first row occupies, because a guarded body shifts it (§18.1, §11.1)
        void set_offset(std::size_t offset) { m_offset = offset; }

        // remove every row from the parent, which is what a torn-down guarded body does (§18.1, AD-13)
        void clear() {
            // each row is handed back and destroyed, because the view no longer names it (§18.1, AD-13)
            for (const Row& row : m_rows)
                (void)m_parent->remove_child(row.node);
            m_rows.clear();
        }

        // hand out how many rows the view holds, which is a count of items rather than of positions (§18.1)
        [[nodiscard]] std::size_t size() const { return m_rows.size(); }

        // report whether the view holds no row, which a container asks before it lays out (§8.2, §18.1)
        [[nodiscard]] bool empty() const { return m_rows.empty(); }

        // hand out the row at the given position, which is how a host reads a row back (§18.1)
        [[nodiscard]] UiNode* row_at(std::size_t index) const { return m_rows.at(index).node; }

        // hand out the identity of the row at the given position, which a test asserts against (§18.1, AD-13)
        [[nodiscard]] const ItemKey& key_at(std::size_t index) const { return m_rows.at(index).key; }

    private:
        // one materialized row and the identity it was built for, which is what a match compares (§18.1, AD-13)
        struct Row
        {
            // the identity this row shows, which is what makes the row the same row across a reconcile (§18.1, AD-13)
            ItemKey key;

            // the node, which the parent owns while the view is at rest (§8.1, §18.1)
            UiNode* node = nullptr;
        };

        // report whether the items name the rows the view shows, in the order and at the positions they hold (§18.1)
        [[nodiscard]] bool rows_in_place(void* context, std::span<const TItem> items, KeyReader key_reader) const {
            // a different count is a row that left or arrived, so the view must place it (§18.1)
            if (items.size() != m_rows.size())
                return false;
            // each item is compared with the row at its position, because order is part of a match (§18.1)
            for (std::size_t index = 0; index < items.size(); index++) {
                // a row with no node cannot be updated, so the item is materialized again (§18.1)
                if (m_rows[index].node == nullptr)
                    return false;
                // the key must match, and the row must sit where the view shows it (§8.1, §18.1)
                if (key_reader(context, items[index]) != m_rows[index].key || m_parent->child_at(m_offset + index) != m_rows[index].node)
                    return false;
            }
            // every item names the row it already shows, so nothing has to move or be rebuilt (§18.1)
            return true;
        }

        // the parent the rows hang from, because a repeater is a child of the container that holds it (§8.1, §18.1)
        UiNode* m_parent = nullptr;

        // the position the first row occupies, because rows keep the place their repeat was written (§8.1, §18.1)
        std::size_t m_offset = 0;

        // the rows in item order, which is the order the parent shows (§18.1)
        std::vector<Row> m_rows;
    };
} // namespace albor::model
