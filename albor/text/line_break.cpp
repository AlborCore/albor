#include "albor/text/line_break.h"

namespace albor
{
    std::size_t hard_line_break_length(std::string_view text, std::size_t offset) {
        // an offset outside the text names no byte and therefore no break (§9.1)
        if (offset >= text.size())
            return 0;
        // the first byte decides whether a one-byte or an encoded break can start here (§9.1)
        const unsigned char lead = static_cast<unsigned char>(text[offset]);
        // a carriage return pairs with a following line feed, which is one break rather than two (§9.1)
        if (lead == '\r')
            return offset + 1 < text.size() && text[offset + 1] == '\n' ? 2 : 1;
        // line feed, vertical tab and form feed are each one mandatory break byte (§9.1)
        if (lead == '\n' || lead == '\v' || lead == '\f')
            return 1;
        // U+0085 is encoded as two bytes and is a mandatory break on its own (§9.1)
        if (lead == 0xC2 && offset + 1 < text.size() && static_cast<unsigned char>(text[offset + 1]) == 0x85)
            return 2;
        // U+2028 and U+2029 are three-byte mandatory breaks (§9.1)
        if (lead == 0xE2 && offset + 2 < text.size() && static_cast<unsigned char>(text[offset + 1]) == 0x80) {
            // the trailing byte distinguishes the line and paragraph separators (§9.1)
            const unsigned char tail = static_cast<unsigned char>(text[offset + 2]);
            // both Unicode separators end a mandatory line (§9.1)
            if (tail == 0xA8 || tail == 0xA9)
                return 3;
        }
        // every other byte belongs to ordinary text or to an incomplete sequence (§9.1)
        return 0;
    }

    std::size_t hard_line_break_start_at(std::string_view text, std::size_t offset) {
        // an offset outside the text names no break to contain it (§9.1)
        if (offset >= text.size())
            return offset;
        // the earlier starts are searched first, because a carriage return line feed pair contains its second byte (§9.1)
        for (std::size_t back = 2; back > 0; back--) {
            // a start before the text cannot own the offset (§9.1)
            if (offset < back)
                continue;
            // the candidate start is where a sequence could begin (§9.1)
            const std::size_t start = offset - back;
            // a sequence covering the offset is the break that contains it (§9.1)
            if (hard_line_break_length(text, start) > back)
                return start;
        }
        // a break starting at the offset itself contains it as its first byte (§9.1)
        if (hard_line_break_length(text, offset) != 0)
            return offset;
        // an offset outside every break names itself rather than a break start (§9.1)
        return offset;
    }

    std::size_t hard_line_break_start_before(std::string_view text, std::size_t offset) {
        // an offset outside the text names no break to end at it (§9.1)
        if (offset == 0 || offset > text.size())
            return offset;
        // a carriage return line feed pair is one break ending at the second byte (§9.1)
        if (offset >= 2 && text[offset - 2] == '\r' && text[offset - 1] == '\n')
            return offset - 2;
        // line feed, vertical tab, form feed and a lone carriage return are one byte (§9.1)
        const unsigned char last = static_cast<unsigned char>(text[offset - 1]);
        // a one-byte break ends at the offset itself (§9.1)
        if (last == '\n' || last == '\r' || last == '\v' || last == '\f')
            return offset - 1;
        // U+0085 ends a break two bytes before the offset (§9.1)
        if (offset >= 2 && static_cast<unsigned char>(text[offset - 2]) == 0xC2 && last == 0x85)
            return offset - 2;
        // U+2028 and U+2029 end a break three bytes before the offset (§9.1)
        if (offset >= 3 && static_cast<unsigned char>(text[offset - 3]) == 0xE2 && static_cast<unsigned char>(text[offset - 2]) == 0x80 && (last == 0xA8 || last == 0xA9))
            return offset - 3;
        // an offset that no break ends at names itself (§9.1)
        return offset;
    }

    bool ends_with_hard_line_break(std::string_view text) {
        // empty text has no trailing break, because there is no byte to end one (§9.1)
        if (text.empty())
            return false;
        // a break ending at the text end is the trailing break the caller asked for (§9.1)
        return hard_line_break_start_before(text, text.size()) != text.size();
    }
} // namespace albor
