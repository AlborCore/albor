#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "albor/runtime/binding_engine.h"
#include "albor/ui/ui_node.h"

namespace albor
{
    // the engine a previewed field measures and edits its run through (§9.1)
    class TextEngine;
} // namespace albor

namespace albor::preview
{
    // what one preview build produced, which is what the host window shows (§12.2)
    struct PreviewResult
    {
        // the tree the source described, which is null when the source could not be read (§12.2)
        std::unique_ptr<UiNode> root;

        // the diagnostics the compiler produced, which a preview window shows rather than swallows (§12.2)
        std::size_t diagnostics = 0;
    };

    // build a ui tree from a .ui source, using the compiler front end and the real runtime widgets (§12.2)
    [[nodiscard]] PreviewResult build(const std::string& source, BindingEngine& engine, const std::filesystem::path& source_path = {});

    // build a tree whose fields measure through the host engine, which lets a preview open their menus (§8.3)
    [[nodiscard]] PreviewResult build(const std::string& source, BindingEngine& engine, TextEngine* text_engine, const std::filesystem::path& source_path = {});
} // namespace albor::preview
