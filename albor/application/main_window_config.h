#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "albor/core/paint.h"
#include "albor/ui/tooltip.h"

namespace albor
{
    class FrameScene;
    struct WindowMetrics;

    // what builds the immutable scene of one tick when an application draws by hand rather than through a tree (§6.1)
    using SceneSource = std::function<std::shared_ptr<const FrameScene>(const WindowMetrics& metrics, std::uint64_t frame_index)>;

    // how a main window builds and presents its frames, which the application applies once over that window's stage (§6.1)
    struct MainWindowConfig
    {
        // the colour the scene clears with, or the fallback a translucent surface replaces (§5.2, §6.1)
        Color background = Color::rgb(0.05f, 0.06f, 0.08f);

        // whether every tick renders even when no node is dirty, which is the exception (§6.1)
        bool always_render = false;

        // the source that replaces the pipeline's own build, which an application that owns its scene installs (§6.1)
        SceneSource scene_source;

        // the bubble a hover tooltip presents, which an application that installs a theme resolves (§8.3, §8.4)
        TooltipStyle tooltip_style;
    };
} // namespace albor
