#pragma once

#include <cstddef>
#include <string_view>

namespace albor
{
    // the bytes a hard line break occupies at the offset, or zero when no break starts there (§9.1)
    [[nodiscard]] std::size_t hard_line_break_length(std::string_view text, std::size_t offset);

    // the first byte of the hard line break containing the offset, or the offset when it names none (§9.1)
    [[nodiscard]] std::size_t hard_line_break_start_at(std::string_view text, std::size_t offset);

    // the first byte of the hard line break ending at the offset, or the offset when no break ends there (§9.1)
    [[nodiscard]] std::size_t hard_line_break_start_before(std::string_view text, std::size_t offset);

    // report whether the text ends with a hard line break (§9.1)
    [[nodiscard]] bool ends_with_hard_line_break(std::string_view text);
} // namespace albor
