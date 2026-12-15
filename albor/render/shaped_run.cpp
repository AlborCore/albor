#include "albor/render/shaped_run.h"

#include <cmath>
#include <utility>

namespace albor
{
    namespace
    {
        // the last glyph of the cluster that starts at an index, because a mark shares its base's cluster (§9.2)
        std::size_t cluster_last(const std::vector<ShapedGlyph>& glyphs, std::size_t index) {
            // the walk steps forward while the glyphs carry the same cluster, so the whole cluster is covered (§9.2)
            std::size_t last = index;
            while (last + 1 < glyphs.size() && glyphs[last + 1].cluster == glyphs[index].cluster)
                last++;
            return last;
        }

        // the visual edge a cluster starts at, which reads forward from its left edge and back from its right (§9.2)
        float leading_edge(const ShapedRun::Line& line, std::size_t first, std::size_t last, bool rtl) {
            // a right to left cluster begins at the far side of its advance, which is the next glyph's pen (§9.2)
            if (rtl)
                return last + 1 < line.glyphs.size() ? line.glyphs[last + 1].position.x : line.width;
            // a left to right cluster begins where its first glyph sits (§9.2)
            return line.glyphs[first].position.x;
        }

        // the far edge of a character's box in visual order, which is where the next glyph begins (§9.2)
        float box_right(const ShapedRun::Line& line, std::size_t last) {
            // the character ends where the next glyph in visual order sits, or at the row advance (§9.2)
            return last + 1 < line.glyphs.size() ? line.glyphs[last + 1].position.x : line.width;
        }

        // the visual edge a cluster ends at, which is its right edge reading forward and its left edge reading back (§9.2)
        float trailing_edge(const ShapedRun::Line& line, std::size_t first, std::size_t last, bool rtl) {
            // a right to left cluster ends where its first glyph sits, because the pen moved leftward from there (§9.2)
            if (rtl)
                return line.glyphs[first].position.x;
            // a left to right cluster ends at the next glyph's pen, which is the advance it covered (§9.2)
            return last + 1 < line.glyphs.size() ? line.glyphs[last + 1].position.x : line.width;
        }

        // the cluster a byte offset names, which is the one it starts or the one it falls inside (§9.2)
        struct ClusterAt
        {
            // the first and last glyph of the cluster, which bound its visual edges (§9.2)
            std::size_t first = 0;
            std::size_t last = 0;
            // whether the cluster reads right to left, which decides which edge a caret stands at (§9.2)
            bool rtl = false;
            // whether any cluster was found at or before the offset, because a row may begin past its first byte (§9.2)
            bool found = false;
        };

        // resolve the cluster a byte offset belongs to, which a caret stop reads its edges from (§9.2)
        ClusterAt cluster_at(const std::vector<ShapedGlyph>& glyphs, std::size_t byte) {
            // the walk keeps the greatest cluster at or before the offset, which is the one holding the byte (§9.2)
            ClusterAt found;
            for (std::size_t index = 0; index < glyphs.size(); index = cluster_last(glyphs, index) + 1) {
                // a cluster past the offset cannot contain it, so the walk keeps what it already found (§9.2)
                if (glyphs[index].cluster > byte)
                    continue;
                // a nearer cluster replaces the one before it, which is the greatest at or below the offset (§9.2)
                if (found.found && glyphs[index].cluster <= glyphs[found.first].cluster)
                    continue;
                found.first = index;
                found.last = cluster_last(glyphs, index);
                found.rtl = glyphs[index].rtl;
                found.found = true;
            }
            return found;
        }

        // the cluster the line's last character starts at, which the end caret stands behind (§9.2)
        ClusterAt last_cluster(const std::vector<ShapedGlyph>& glyphs) {
            // the walk keeps the greatest cluster of the line, which is the last character in reading order (§9.2)
            ClusterAt found;
            for (std::size_t index = 0; index < glyphs.size(); index = cluster_last(glyphs, index) + 1) {
                // a cluster not past the one already found cannot be the last (§9.2)
                if (found.found && glyphs[index].cluster <= glyphs[found.first].cluster)
                    continue;
                // the greater cluster is the last character so far (§9.2)
                found.first = index;
                found.last = cluster_last(glyphs, index);
                found.rtl = glyphs[index].rtl;
                found.found = true;
            }
            return found;
        }

        // the cluster the line's first character starts at, which a caret before every cluster stands at (§9.2)
        ClusterAt first_cluster(const std::vector<ShapedGlyph>& glyphs) {
            // the walk keeps the smallest cluster of the line, which is the first character in reading order (§9.2)
            ClusterAt found;
            for (std::size_t index = 0; index < glyphs.size(); index = cluster_last(glyphs, index) + 1) {
                // a cluster not before the one already found cannot be the first (§9.2)
                if (found.found && glyphs[index].cluster >= glyphs[found.first].cluster)
                    continue;
                // the smaller cluster is the first character so far (§9.2)
                found.first = index;
                found.last = cluster_last(glyphs, index);
                found.rtl = glyphs[index].rtl;
                found.found = true;
            }
            return found;
        }

        // one candidate caret the line offers, which a press resolves to (§9.2)
        struct CaretStop
        {
            // where the caret stands, and the byte offset it names (§9.2)
            float x = 0.0f;
            std::size_t byte = 0;
            // the rank the stop takes when two stops share a position, because a junction names two offsets (§9.2)
            int rank = 0;
        };

        // the ranks a shared caret position resolves by, from the forward reading character to the backward one (§9.2)
        constexpr int RANK_LEADING_LTR = 0;
        constexpr int RANK_END = 1;
        constexpr int RANK_LEADING_RTL = 2;

        // keep the nearer of two caret stops, which is what a press maps to (§9.2)
        void keep_nearer(CaretStop& best, bool& found, const CaretStop& candidate, float x) {
            // the first candidate is the nearest by definition, because no distance was measured yet (§9.2)
            if (!found) {
                best = candidate;
                found = true;
                return;
            }
            const float distance = std::abs(candidate.x - x);
            // the best distance is measured again rather than stored, because a stop is a few bytes (§9.2)
            const float best_distance = std::abs(best.x - x);
            // a nearer stop replaces the one before it, whichever side of the press it lies on (§9.2)
            if (distance < best_distance) {
                best = candidate;
                return;
            }
            // a farther stop leaves the answer alone, because a press resolves to the nearest caret (§9.2)
            if (distance > best_distance)
                return;
            const bool candidate_ranks_first = candidate.x < best.x || (candidate.x == best.x && candidate.rank < best.rank);
            // an equal distance keeps the left stop, and a shared position keeps the higher rank (§9.2)
            if (candidate_ranks_first)
                best = candidate;
        }
    } // namespace

    std::shared_ptr<const ShapedRun> ShapedRun::make(std::vector<Line> lines, float font_size, std::uint64_t font_hash, ShapeSource source) {
        // a run is shared as an immutable snapshot, because the render thread only ever reads it (§10.5, AD-18)
        return std::shared_ptr<const ShapedRun>(new ShapedRun(std::move(lines), font_size, font_hash, source));
    }

    ShapedRun::ShapedRun(std::vector<Line> lines, float font_size, std::uint64_t font_hash, ShapeSource source) :
        m_lines(std::move(lines)), m_font_size(font_size), m_font_hash(font_hash), m_source(source) {}

    float ShapedRun::font_size() const {
        // the size is what every line of the run was shaped at (§9.1)
        return m_font_size;
    }

    std::uint64_t ShapedRun::font_hash() const {
        // the hash is the font's identity, and zero means the engine reported none (§15, AD-34)
        return m_font_hash;
    }

    ShapeSource ShapedRun::shape_source() const {
        // the source decides the command a recorder emits, so it travels with the immutable run (§9.1, AD-34)
        return m_source;
    }

    const std::vector<ShapedRun::Line>& ShapedRun::lines() const {
        // the lines are in reading order, so a renderer replays them as they come (§9.1)
        return m_lines;
    }

    bool ShapedRun::empty() const {
        // a run whose lines carry no glyph costs nothing to draw (§6.2)
        for (const Line& line : m_lines)
            if (!line.glyphs.empty())
                return false;
        return true;
    }

    std::size_t ShapedRun::glyph_count() const {
        // the count sums the lines, which is what a caller asks to size a reservation with (§9.1)
        std::size_t count = 0;
        for (const Line& line : m_lines)
            count += line.glyphs.size();
        return count;
    }

    std::size_t ShapedRun::line_at_byte(std::size_t byte) const {
        // an empty run shaped no line, so the first index stands for the absence of one (§9.1)
        if (m_lines.empty())
            return 0;
        // the lines are in reading order, so the first line ending past the offset is the one holding it (§9.1)
        for (std::size_t index = 0; index < m_lines.size(); index++) {
            // a line that shaped nothing owns the byte it begins at, because a blank row is a caret stop (§9.1)
            if (m_lines[index].glyphs.empty() && m_lines[index].start_byte == m_lines[index].end_byte && byte == m_lines[index].start_byte)
                return index;
            if (byte < m_lines[index].end_byte)
                return index;
        }
        // an offset past every line resolves to the last, because a run never reports a line it did not shape (§9.1)
        return m_lines.size() - 1;
    }

    float ShapedRun::x_at_byte(std::size_t line_index, std::size_t byte) const {
        // a line the run does not carry has no position, so the offset reported is the origin (§9.1)
        if (line_index >= m_lines.size())
            return 0.0f;
        // the line is resolved once, because every answer reads the same glyphs (§9.1)
        const Line& line = m_lines[line_index];
        // a line with no glyphs puts its caret at the origin, which is what an empty line means (§9.1)
        if (line.glyphs.empty())
            return 0.0f;
        // the cluster the row's last character starts at, which the end caret stands behind (§9.2)
        const ClusterAt last = last_cluster(line.glyphs);
        // an offset at or past the row end, or past the last character's start, is the end caret (§9.2)
        if (byte >= line.end_byte || byte > line.glyphs[last.first].cluster)
            return trailing_edge(line, last.first, last.last, last.rtl);
        const ClusterAt found = cluster_at(line.glyphs, byte);
        // a row whose text begins past the offset stands the caret before its first character (§9.2)
        if (!found.found) {
            const ClusterAt first = first_cluster(line.glyphs);
            return leading_edge(line, first.first, first.last, first.rtl);
        }
        // the caret stands at the leading edge of the cluster that starts at or holds the offset (§9.2)
        return leading_edge(line, found.first, found.last, found.rtl);
    }

    std::size_t ShapedRun::byte_at_x(std::size_t line_index, float x) const {
        // a line the run does not carry has no offset, so the start of the text stands (§9.1)
        if (line_index >= m_lines.size())
            return 0;
        // the line is resolved once, because every answer reads the same glyphs (§9.1)
        const Line& line = m_lines[line_index];
        // a line with no glyphs resolves to the offset it begins at (§9.1)
        if (line.glyphs.empty())
            return line.start_byte;
        // the nearest caret of the row is what a press resolves to, which is one answer across every run (§9.2)
        CaretStop best;
        bool found = false;
        for (std::size_t index = 0; index < line.glyphs.size(); index = cluster_last(line.glyphs, index) + 1) {
            const std::size_t last = cluster_last(line.glyphs, index);
            const bool rtl = line.glyphs[index].rtl;
            // the caret before a character stands at its leading edge, which reads forward or backward (§9.2)
            const CaretStop leading{.x = leading_edge(line, index, last, rtl), .byte = line.glyphs[index].cluster, .rank = rtl ? RANK_LEADING_RTL : RANK_LEADING_LTR};
            keep_nearer(best, found, leading, x);
        }
        const ClusterAt last = last_cluster(line.glyphs);
        // the caret behind the row's last character stands at its trailing edge, which is the end offset (§9.2)
        const CaretStop end{.x = trailing_edge(line, last.first, last.last, last.rtl), .byte = line.end_byte, .rank = RANK_END};
        keep_nearer(best, found, end, x);
        return best.byte;
    }

    std::pair<float, float> ShapedRun::span_extent(std::size_t line_index, std::size_t start, std::size_t end) const {
        // a line the run does not carry covers nothing, so the origin stands (§9.1)
        if (line_index >= m_lines.size())
            return {0.0f, 0.0f};
        // the line is resolved once, because every answer reads the same glyphs (§9.1)
        const Line& line = m_lines[line_index];
        // an empty span covers no character, which a collapsed selection means (§8.3)
        if (line.glyphs.empty() || start >= end)
            return {0.0f, 0.0f};
        // the edges of the covered characters, which the span is the union of (§9.2)
        float left = 0.0f;
        float right = 0.0f;
        bool covered = false;
        // the character holding a span that begins inside one, which is the partial range case (§9.2)
        std::size_t partial_first = 0;
        std::size_t partial_last = 0;
        bool has_partial = false;
        for (std::size_t index = 0; index < line.glyphs.size(); index = cluster_last(line.glyphs, index) + 1) {
            const std::size_t last = cluster_last(line.glyphs, index);
            const std::uint32_t cluster = line.glyphs[index].cluster;
            // a character that starts before the span is the one a partial range begins inside (§9.2)
            if (cluster < start) {
                // the nearest character before the span is the one a partial range belongs to (§9.2)
                if (!has_partial || cluster > line.glyphs[partial_first].cluster) {
                    partial_first = index;
                    partial_last = last;
                    has_partial = true;
                }
                continue;
            }
            // a character at or past the span's end contributes nothing, because runs are not cluster ordered (§9.2)
            if (cluster >= end)
                continue;
            // the covered character contributes its whole box, whichever way it reads (§9.2)
            const float box_left = line.glyphs[index].position.x;
            const float right_edge = box_right(line, last);
            left = covered ? std::min(left, box_left) : box_left;
            right = covered ? std::max(right, right_edge) : right_edge;
            covered = true;
        }
        // the character after the partial one tells whether the span really begins inside it (§9.2)
        std::uint32_t successor = 0;
        bool has_successor = false;
        // every glyph is read, because the run order does not sort the clusters (§9.2)
        if (has_partial) {
            for (const ShapedGlyph& glyph : line.glyphs) {
                // a cluster past the partial one is a candidate successor only when it is the nearest (§9.2)
                if (glyph.cluster > line.glyphs[partial_first].cluster && (!has_successor || glyph.cluster < successor)) {
                    successor = glyph.cluster;
                    has_successor = true;
                }
            }
        }
        // only a span beginning before the next character starts inside this one, and a trailing one names nothing (§9.2)
        if (has_partial && has_successor && successor > start) {
            const float box_left = line.glyphs[partial_first].position.x;
            const float right_edge = box_right(line, partial_last);
            left = covered ? std::min(left, box_left) : box_left;
            right = covered ? std::max(right, right_edge) : right_edge;
            covered = true;
        }
        // a span covering no character reports no extent, which an empty band means (§9.2)
        if (!covered)
            return {0.0f, 0.0f};
        // the extent is the union of the covered boxes, which a highlight paints as one band (§9.2)
        return {left, right};
    }

    std::size_t ShapedRun::next_boundary_byte(std::size_t line_index, std::size_t byte) const {
        // a line the run does not carry has no boundary to step to, so the offset stands (§9.1)
        if (line_index >= m_lines.size())
            return byte;
        // the line is resolved once, because every answer reads the same glyphs (§9.1)
        const Line& line = m_lines[line_index];
        // a step starting at or past the end of the line has nothing to reach, so it stays (§9.1)
        if (byte >= line.end_byte)
            return line.end_byte;
        // the offset the step lands on starts at the end of the line, which is where the last glyph steps to (§9.1)
        std::size_t next = line.end_byte;
        // the nearest cluster past the offset is the next character, because a cluster is one character (§9.1)
        for (const ShapedGlyph& glyph : line.glyphs)
            if (glyph.cluster > byte && glyph.cluster < next)
                next = glyph.cluster;
        // the nearest cluster is where the caret lands (§9.1)
        return next;
    }

    std::size_t ShapedRun::previous_boundary_byte(std::size_t line_index, std::size_t byte) const {
        // a line the run does not carry has no boundary to step back to, so the offset stands (§9.1)
        if (line_index >= m_lines.size())
            return byte;
        // the line is resolved once, because every answer reads the same glyphs (§9.1)
        const Line& line = m_lines[line_index];
        // a step from at or before the start of the line has nothing to reach, so it stays (§9.1)
        if (byte <= line.start_byte)
            return line.start_byte;
        // the offset the step lands on starts at the beginning of the line (§9.1)
        std::size_t previous = line.start_byte;
        // the furthest cluster short of the offset is the previous character, because a cluster is one (§9.1)
        for (const ShapedGlyph& glyph : line.glyphs)
            if (glyph.cluster < byte && glyph.cluster > previous)
                previous = glyph.cluster;
        // the furthest cluster is where the caret lands (§9.1)
        return previous;
    }
} // namespace albor
