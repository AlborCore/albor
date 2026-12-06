#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace albor::automation
{
    // the deflate effort a capture pays for, which a worker can afford to raise (§6.1, §10.3)
    enum class PngCompression
    {
        // the level the ui thread can pay for, which a direct caller keeps by default (§6.1)
        Fast,

        // the level a worker pays for, which trades time for a smaller reply (§6.1, §10.3)
        Dense,
    };

    // encode premultiplied rgba8 as a png, whose straight alpha divides a partial pixel back out (ISO 15948)
    [[nodiscard]] std::string encode_png(int width, int height, std::span<const std::uint8_t> pixels, PngCompression compression = PngCompression::Fast);
} // namespace albor::automation
