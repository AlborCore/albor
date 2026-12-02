#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "albor/render/icon_set.h"

namespace albor::wayland
{
    // one toplevel icon buffer, which carries a square extent and the premultiplied argb words wl_shm names (§5.1)
    struct WaylandIconImage
    {
        // the square edge the buffer supplies, in pixels (§5.1)
        std::size_t extent = 0;

        // the premultiplied argb words the buffer carries, in row order (§5.1)
        std::vector<std::uint32_t> pixels;
    };

    // hand out the buffers a toplevel icon supplies, dropping every size the protocol cannot carry (§5.1)
    [[nodiscard]] std::vector<WaylandIconImage> toplevel_icon_images(const IconSet& icons);
} // namespace albor::wayland
