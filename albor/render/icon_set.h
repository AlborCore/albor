#pragma once

#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "albor/render/image_resource.h"

namespace albor
{
    // the raster sizes a window icon carries, which the platform picks from (§5.1)
    class IconSet
    {
    public:
        // build a set from decoded images, keeping the order the caller supplied (§5.1)
        explicit IconSet(std::vector<std::shared_ptr<const ImageResource>> sizes);

        // hand out the sizes the platform advertises, in declaration order (§5.1)
        [[nodiscard]] std::span<const std::shared_ptr<const ImageResource>> sizes() const;

        // hand out the largest size, which an app icon with one surface uses (§5.1)
        [[nodiscard]] std::shared_ptr<const ImageResource> largest() const;

        // hand out the size closest to an extent, which a title bar metric picks by (§5.1)
        [[nodiscard]] std::shared_ptr<const ImageResource> closest_to(std::size_t extent) const;

    private:
        // the decoded sizes, in the order the caller supplied them (§5.1)
        std::vector<std::shared_ptr<const ImageResource>> m_sizes;
    };

    inline IconSet::IconSet(std::vector<std::shared_ptr<const ImageResource>> sizes) :
        m_sizes(std::move(sizes)) {
        // a null or malformed handle is not an icon, so the set drops it rather than handing it to a platform (§5.1)
        std::erase_if(m_sizes, [](const std::shared_ptr<const ImageResource>& image) {
            // a null handle carries no extent or pixels (§6.4)
            if (!image)
                return true;
            // a zero extent or a buffer shorter than the extent cannot form a platform icon (§6.4)
            return image->width() == 0 || image->height() == 0 || image->pixels().size() < image->width() * image->height() * 4u;
        });
    }

    inline std::span<const std::shared_ptr<const ImageResource>> IconSet::sizes() const {
        // the span is the vector's own storage, which the set owns for its life (§5.1)
        return m_sizes;
    }

    inline std::shared_ptr<const ImageResource> IconSet::largest() const {
        // the largest area is what an app icon prefers, because it scales down better than up (§5.1)
        std::shared_ptr<const ImageResource> best;
        // every size is measured, because the caller supplies the order rather than the area (§5.1)
        for (const std::shared_ptr<const ImageResource>& image : m_sizes) {
            // the first image and every larger one take the answer, because the area is the preference (§5.1)
            if (!best || image->width() * image->height() > best->width() * best->height())
                best = image;
        }
        return best;
    }

    inline std::shared_ptr<const ImageResource> IconSet::closest_to(std::size_t extent) const {
        // the nearest extent starts at the widest distance, which every size improves on (§5.1)
        std::size_t distance = std::numeric_limits<std::size_t>::max();
        // the best size starts empty, which an empty set hands back (§5.1)
        std::shared_ptr<const ImageResource> best;
        // every size is measured against the requested extent, because the platform chooses by metric (§5.1)
        for (const std::shared_ptr<const ImageResource>& image : m_sizes) {
            // the width is the advertised extent, which the resource validated at creation (§6.4)
            const std::size_t width = image->width();
            // the distance is absolute, because a size may sit either side of the request (§5.1)
            const std::size_t candidate = width > extent ? width - extent : extent - width;
            // a nearer size takes the answer, and the declaration order breaks an equal distance (§5.1)
            if (!best || candidate < distance) {
                best = image;
                distance = candidate;
            }
        }
        return best;
    }
} // namespace albor
