#include "albor/platform/linux/wayland/icon_buffers.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace albor::wayland
{
    std::vector<WaylandIconImage> toplevel_icon_images(const IconSet& icons) {
        // the plan carries one buffer per supplied size, which the compositor picks from (§5.1)
        std::vector<WaylandIconImage> images;
        // every size the set kept is measured, because the caller decides the order (§5.1)
        for (const std::shared_ptr<const ImageResource>& image : icons.sizes()) {
            // a non-square size is dropped, because the protocol refuses that buffer rather than scaling it (§5.1)
            if (image->width() != image->height())
                continue;
            // the buffer carries the square edge as its extent (§5.1)
            WaylandIconImage entry;
            entry.extent = image->width();
            // every pixel becomes one premultiplied argb word, which is the layout wl_shm names (§5.1)
            entry.pixels.reserve(entry.extent * entry.extent);
            for (std::size_t pixel = 0; pixel < entry.extent * entry.extent; pixel++) {
                // the resource stores premultiplied rgba bytes, which the compositor blends as they are (§5.1)
                const std::uint8_t* rgba = image->pixels().data() + pixel * 4u;
                // the word is argb, so the channels keep their premultiplied values under the alpha (§5.1)
                entry.pixels.push_back((static_cast<std::uint32_t>(rgba[3]) << 24) | (static_cast<std::uint32_t>(rgba[0]) << 16) | (static_cast<std::uint32_t>(rgba[1]) << 8) | static_cast<std::uint32_t>(rgba[2]));
            }
            // the buffer joins the plan, in the order the set supplied (§5.1)
            images.push_back(std::move(entry));
        }
        return images;
    }
} // namespace albor::wayland
