#include "albor/widgets/menu_bar.h"

#include <utility>

namespace albor
{
    MenuBar::MenuBar(BindingEngine* engine, std::string explicit_id) :
        ToolBar(engine, std::move(explicit_id)) {}

    SemanticNode MenuBar::semantic_node() const {
        // the strip carries every field a toolbar carries, which is the shared container contract (§10.1)
        SemanticNode node = ToolBar::semantic_node();
        // the role is a menu bar, because a reader announces the strip that hosts menus (§10.1)
        node.set_role(SemanticRole::MenuBar);
        return node;
    }
} // namespace albor
