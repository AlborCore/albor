#include "albor/render/render-albor/albor_render_context.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "albor/render/draw_command.h"
#include "albor/render/image_resource.h"
#include "albor/render/line_batch.h"
#include "albor/render/mesh_resource.h"
#include "albor/render/picture_resource.h"
#include "albor/render/render-albor/albor_fill.h"
#include "albor/render/render-albor/albor_geometry.h"
#include "albor/render/render-albor/albor_glyph_path.h"

namespace albor::render
{
    namespace
    {
        // the miter limit a plain stroke joins with, which the default stroke style carries (§6.2)
        constexpr float STROKE_MITER_LIMIT = 4.0f;

        // the tessellation tolerance a flattened arc divides at, which a device pixel fourth resolves
        constexpr float TESS_TOLERANCE = 0.25f;

        // the determinant below which a transform collapses, which draws nothing (§6.2)
        constexpr float SINGULAR_LIMIT = 0.000001f;
    } // namespace

    AlborRenderContext::AlborRenderContext(FrameBatch& batch, const Rect& logical_extent, float device_scale, GlyphPathCache* glyph_paths, GlyphMeshCache* glyph_meshes) :
        m_batch(batch), m_extent(logical_extent), m_device_scale(device_scale > 0.0f ? device_scale : 1.0f), m_glyph_paths(glyph_paths), m_glyph_meshes(glyph_meshes), m_clip{.rect = logical_extent}, m_clip_device(device_transform()) {}

    void AlborRenderContext::save() {
        // the current transform, clip, clip transform and opacity are pushed, which a restore pops (§6.2)
        m_states.push_back(State{.transform = m_transform, .clip = m_clip, .clip_device = m_clip_device, .clip_scene = m_clip_scene, .opacity = m_opacity});
    }

    void AlborRenderContext::restore() {
        // a restore with nothing pushed is a no operation rather than an error (§6.2)
        if (m_states.empty())
            return;
        // the saved state becomes the current one again (§6.2)
        const State state = m_states.back();
        m_states.pop_back();
        m_transform = state.transform;
        m_clip = state.clip;
        m_clip_device = state.clip_device;
        m_clip_scene = state.clip_scene;
        m_opacity = state.opacity;
    }

    void AlborRenderContext::set_transform(const Transform& transform) {
        // the scene transform is replaced outright, which every later draw lands under (§6.2)
        m_transform = transform;
    }

    const Transform& AlborRenderContext::transform() const {
        // the recorded transform is what a test asserts against (§6.2)
        return m_transform;
    }

    void AlborRenderContext::clip_rect(const Rect& rect) {
        // a scene space clip maps the rect through the placement into the scene it stores (§6.2)
        if (m_clip_scene) {
            // a placement that collapses spans no scene area, so it cuts everything away (§6.2)
            const float determinant = m_transform.scale_x * m_transform.scale_y - m_transform.skew_x * m_transform.skew_y;
            if (std::abs(determinant) < SINGULAR_LIMIT) {
                m_clip = ClipState{};
                return;
            }
            // a rotated inner clip becomes its scene box, which may loosen it but never the container (§6.2)
            clip_to_rect(m_clip, m_transform.map(rect));
            return;
        }
        // the clip freezes the transform it is pushed under, which a later transform must not move (§6.2)
        m_clip_device = device_transform();
        // a clip pushed under a collapsed transform spans no device area, so it cuts everything away (§6.2)
        const float determinant = m_clip_device.scale_x * m_clip_device.scale_y - m_clip_device.skew_x * m_clip_device.skew_y;
        if (std::abs(determinant) < SINGULAR_LIMIT) {
            m_clip = ClipState{};
            return;
        }
        // the recorded clip is the overlap of what was there and what was asked for (§6.2)
        clip_to_rect(m_clip, rect);
    }

    void AlborRenderContext::clip_rounded_rect(const Rect& rect, float radius) {
        // a scene space clip maps the rounded rect through the placement into the scene it stores (§6.2)
        if (m_clip_scene) {
            // a placement that collapses spans no scene area, so it cuts everything away (§6.2)
            const float determinant = m_transform.scale_x * m_transform.scale_y - m_transform.skew_x * m_transform.skew_y;
            if (std::abs(determinant) < SINGULAR_LIMIT) {
                m_clip = ClipState{};
                return;
            }
            // the radius follows the placement, exactly as a recorded rounded clip scales it (§6.2)
            const float scale = std::sqrt(std::abs(determinant));
            // the scene box rounds where it can, which may loosen a rotated inner clip but never the container (§6.2)
            clip_to_rounded_rect(m_clip, m_transform.map(rect), radius * scale);
            return;
        }
        // the clip freezes the transform it is pushed under, which a later transform must not move (§6.2)
        m_clip_device = device_transform();
        // a rounded clip pushed under a collapsed transform spans no device area, so it cuts everything away (§6.2)
        const float determinant = m_clip_device.scale_x * m_clip_device.scale_y - m_clip_device.skew_x * m_clip_device.skew_y;
        if (std::abs(determinant) < SINGULAR_LIMIT) {
            m_clip = ClipState{};
            return;
        }
        // a rounded clip narrows the area and keeps the radius only where it governs (§6.2)
        clip_to_rounded_rect(m_clip, rect, radius);
    }

    const Rect& AlborRenderContext::clip() const {
        // the recorded clip is what a test asserts against (§6.2)
        return m_clip.rect;
    }

    void AlborRenderContext::set_opacity(float opacity) {
        // the opacity is clamped into the unit range, because content computes it from data (§6.1)
        m_opacity = std::clamp(opacity, 0.0f, 1.0f);
    }

    float AlborRenderContext::opacity() const {
        // the recorded opacity is what a test asserts against (§6.1)
        return m_opacity;
    }

    float AlborRenderContext::scale_factor() const {
        // the surface ratio is the one the batch maps logical points onto (§6.3, AD-27)
        return m_device_scale;
    }

    void AlborRenderContext::push_layer(float opacity) {
        // the layer begins at the state the context stands at, which its pop returns to (§6.2)
        m_states.push_back(State{.transform = m_transform, .clip = m_clip, .clip_device = m_clip_device, .clip_scene = m_clip_scene, .opacity = m_opacity});
        // the marker names the draw the layer begins at, which the backend opens its offscreen pass on (§6.2)
        m_batch.layers.push_back(BatchLayer{.opacity = std::clamp(opacity, 0.0f, 1.0f), .draw_begin = m_batch.draws.size(), .draw_end = m_batch.draws.size()});
        // the open index tells the matching pop which marker to close (§6.2)
        m_layers.push_back(m_batch.layers.size() - 1u);
    }

    void AlborRenderContext::pop_layer() {
        // a pop with no layer open is a no operation, because the pair is the caller's contract (§6.2)
        if (m_layers.empty())
            return;
        // the marker closes at the current draw, which is the range its offscreen pass covers (§6.2)
        m_batch.layers[m_layers.back()].draw_end = m_batch.draws.size();
        // the layer is no longer open, which the next pop reads (§6.2)
        m_layers.pop_back();
        // the state the push saved becomes current again, which balances it (§6.2)
        restore();
    }

    std::size_t AlborRenderContext::depth() const {
        // the depth is how many states are stacked, which a test asserts against (§6.2)
        return m_states.size();
    }

    Transform AlborRenderContext::device_transform() const {
        // the scene transform lands first and the device scale second, which maps logical onto physical (§6.3, AD-27)
        return m_transform.then(Transform::scaling(m_device_scale, m_device_scale));
    }

    float AlborRenderContext::to_device_length(float length) const {
        // the average scale of the device transform maps a logical length onto the physical raster (§6.3, AD-27)
        const Transform device = device_transform();
        // every caller is already past the drawable gate, so the transform cannot have collapsed here (§6.2)
        return length * std::sqrt(std::abs(device.scale_x * device.scale_y - device.skew_x * device.skew_y));
    }

    bool AlborRenderContext::drawable() const {
        // a clip without area cuts every draw away (§6.2)
        if (m_clip.rect.empty())
            return false;
        // a colour that puts no ink down draws nothing, which a zero opacity makes (§6.1)
        if (m_opacity <= 0.0f)
            return false;
        // a transform that collapses to a line or a point draws nothing (§6.2)
        const Transform device = device_transform();
        const float determinant = std::abs(device.scale_x * device.scale_y - device.skew_x * device.skew_y);
        return determinant >= SINGULAR_LIMIT;
    }

    BatchScissor AlborRenderContext::scissor() const {
        // an unclipped draw carries no scissor, which the shader skips (§6.2)
        BatchScissor result;
        // a rectangular clip that covers the whole extent leaves every draw uncut (§6.2)
        if (m_clip.rect == m_extent && m_clip.radius <= 0.0f && m_clip_device == Transform::scaling(m_device_scale, m_device_scale))
            return result;
        // a clip without area cuts every draw away, so no scissor is carried at all (§6.2)
        if (m_clip.rect.empty())
            return result;
        // the frozen clip transform maps the clip onto the raster it was pushed for (§6.2)
        const Transform device = m_clip_device;
        result.enabled = true;
        // the scales turn the extent into a one device pixel ramp per axis (nanovg technique)
        result.scale_x = std::sqrt(device.scale_x * device.scale_x + device.skew_x * device.skew_x) / FRINGE;
        result.scale_y = std::sqrt(device.skew_y * device.skew_y + device.scale_y * device.scale_y) / FRINGE;
        // the corner radius rounds the mask, which zero leaves the clip rectangular (§6.2)
        result.radius = m_clip.radius;
        // the corner radius feathers the mask, which the shader ramps over (§6.2)
        result.feather = m_clip.radius > 0.0f ? FRINGE : 0.0f;
        // a square clip lands on whole device pixels, which is where the reference puts an axis aligned clip (§6.2, AD-26)
        const bool axis_aligned = std::abs(device.skew_x) < 0.0001f && std::abs(device.skew_y) < 0.0001f;
        if (m_clip.radius <= 0.0f && axis_aligned) {
            // the two corners map onto the raster, which the rounding snaps to the pixel grid (§6.2, AD-26)
            const Point origin = device.apply(Point{.x = m_clip.rect.x, .y = m_clip.rect.y});
            const Point corner = device.apply(Point{.x = m_clip.rect.x + m_clip.rect.width, .y = m_clip.rect.y + m_clip.rect.height});
            // the snapped box is the area the mask keeps, which the fragment compares against directly
            const float left = std::round(std::min(origin.x, corner.x));
            const float top = std::round(std::min(origin.y, corner.y));
            const float right = std::round(std::max(origin.x, corner.x));
            const float bottom = std::round(std::max(origin.y, corner.y));
            // the box is already in device pixels, so the ramp stays one device pixel wide
            result.scale_x = 1.0f / FRINGE;
            result.scale_y = 1.0f / FRINGE;
            // an identity inverse compares the raster position against the box centre (§6.2)
            result.inverse = Transform{};
            result.extent_x = (right - left) * 0.5f;
            result.extent_y = (bottom - top) * 0.5f;
            // the box centre shifts the comparison, which the shader adds in (§6.2)
            result.inverse.translate_x = -(left + right) * 0.5f;
            result.inverse.translate_y = -(top + bottom) * 0.5f;
            return result;
        }
        // the clip centre anchors the space the shader compares against (§6.2)
        const float center_x = m_clip.rect.x + m_clip.rect.width * 0.5f;
        const float center_y = m_clip.rect.y + m_clip.rect.height * 0.5f;
        // the inverse maps a raster position onto the clip centre, which the extent compares against
        result.inverse = invert_transform(device).then(Transform::translation(-center_x, -center_y));
        // the extents are the half size of the clip, which a fragment outside crosses
        result.extent_x = m_clip.rect.width * 0.5f;
        result.extent_y = m_clip.rect.height * 0.5f;
        return result;
    }

    void AlborRenderContext::to_device(Contour& contour) const {
        // the device transform maps every contour point onto the physical raster (§6.3, AD-27)
        const Transform device = device_transform();
        for (ContourPoint& point : contour.points) {
            // the point lands where the transform places it
            point.position = device.apply(point.position);
        }
        // the directions and the lengths follow the mapped points, which the expansion reads
        stamp_directions(contour);
    }

    void AlborRenderContext::record(EmittedRange range, CoverageKind coverage, float ramp, const Color& color, std::uint64_t texture, bool convex, CompositionMode composition, std::uint32_t base_vertex) {
        // an expansion that appended no index records no draw (§6.2)
        if (range.index_count == 0)
            return;
        // the draw carries the range, the paint, the blend and the scissor of the moment it was recorded (§6.3)
        BatchDraw draw;
        draw.index_begin = range.index_begin;
        draw.index_count = range.index_count;
        draw.base_vertex = base_vertex;
        draw.coverage = coverage;
        draw.ramp = ramp;
        draw.color = pack_color(color);
        draw.composition = composition;
        draw.scissor = scissor();
        draw.texture = texture;
        draw.convex = convex;
        m_batch.draws.push_back(draw);
    }

    void AlborRenderContext::emit_fill(Contour contour, const Color& color, std::uint64_t texture, CompositionMode composition) {
        // the fill measures against the device fringe, which a sub fringe width never reaches (§6.3)
        to_device(contour);
        // the fill fans the inset ring and straddles the boundary with its fringe (nanovg technique)
        const EmittedRange range = expand_fill(m_batch, contour);
        // the expansion resolved the convexity, which the draw record carries for the stencil decision
        const bool convex = contour.convex;
        // the fill draws with the lateral coverage as its alpha, dimmed by the node opacity (nanovg technique)
        record(range, CoverageKind::Plain, 1.0f, color.with_alpha(m_opacity), texture, convex, composition);
    }

    void AlborRenderContext::emit_stroke(Contour contour, const Color& color, float width, Cap cap, Join join, CompositionMode composition) {
        // the stroke expands in device space, where the fringe is one pixel (§6.3, AD-27)
        to_device(contour);
        // the strip folds its lateral coverage around the centre and ramps its ends (nanovg technique)
        const StrokeEmission emission = stroke_geometry(contour, width, cap, join);
        // the stroke draw carries the ramp the folded coverage folds by, dimmed by the opacity and the hairline alpha
        const Color dimmed = color.with_alpha(m_opacity).with_alpha(emission.alpha);
        record(emission.range, CoverageKind::Folded, emission.ramp, dimmed, 0, false, composition);
    }

    StrokeEmission AlborRenderContext::stroke_geometry(Contour& contour, float width, Cap cap, Join join) {
        // a stroke with no width puts no ink down (§6.2)
        const float half_width = to_device_length(width) * 0.5f;
        if (half_width <= 0.0f)
            return StrokeEmission{.range = {0, 0}, .alpha = 0.0f};
        // the strip folds its lateral coverage around the centre and ramps its ends (nanovg technique)
        return expand_stroke(m_batch, contour, half_width, cap, join, STROKE_MITER_LIMIT, TESS_TOLERANCE);
    }

    void AlborRenderContext::emit_shape(Contour contour, const Paint& paint, Cap cap, Join join) {
        // the fill comes first, because the stroke overlaps it (§6.2)
        if (paint.fills())
            emit_fill(contour, paint.fill, 0, paint.composition);
        // the stroke follows over the same contour (§6.2)
        if (paint.strokes())
            emit_stroke(std::move(contour), paint.stroke, paint.stroke_width, cap, join, paint.composition);
    }

    void AlborRenderContext::emit_image(const Rect& destination, const Color& color, std::uint64_t texture, CompositionMode composition) {
        // an image with no destination area draws nothing (§6.4)
        if (destination.empty() || texture == 0)
            return;
        // the destination corners map onto the raster under the device transform (§6.3, AD-27)
        const Transform device = device_transform();
        // the quad goes through the fringe, so a fractional destination antialiases like every other shape (§6.2)
        Contour contour = rect_contour(destination);
        to_device(contour);
        // the range the quad appends starts at the current counts
        const std::uint32_t index_begin = static_cast<std::uint32_t>(m_batch.indices.size());
        const std::size_t vertex_begin = m_batch.vertices.size();
        const EmittedRange range = expand_fill(m_batch, contour);
        // the inverse maps each vertex back to its logical position, which the uv corners read (§6.4)
        const Transform inverse = invert_transform(device);
        for (std::size_t index = vertex_begin; index < m_batch.vertices.size(); index++) {
            // the logical position places the vertex inside the destination it samples (§6.4)
            const Point logical = inverse.apply(Point{.x = m_batch.vertices[index].x, .y = m_batch.vertices[index].y});
            // the uv clamps at the edge, which a fringe vertex just outside the quad keeps sampling (§6.4)
            m_batch.vertices[index].u = std::clamp((logical.x - destination.x) / destination.width, 0.0f, 1.0f);
            m_batch.vertices[index].v = std::clamp((logical.y - destination.y) / destination.height, 0.0f, 1.0f);
        }
        // the image draw samples its texture across the range it appended, dimmed by the node opacity (§6.4)
        record(EmittedRange{.index_begin = index_begin, .index_count = range.index_count}, CoverageKind::Plain, 1.0f, color.with_alpha(m_opacity), texture, contour.convex, composition);
    }

    void AlborRenderContext::draw_rect(const Rect& rect, const Paint& paint) {
        // a draw that cannot put ink down is refused before any geometry is built (§6.2)
        if (!drawable() || rect.empty())
            return;
        // a plain rectangle is the four cornered contour both halves share (§6.2)
        emit_shape(rect_contour(rect), paint, Cap::Butt, Join::Miter);
    }

    void AlborRenderContext::draw_rounded_rect(const Rect& rect, float radius, const Paint& paint) {
        // a draw that cannot put ink down is refused before any geometry is built (§6.2)
        if (!drawable() || rect.empty())
            return;
        // the cornered contour carries the radii the caller asked for, flattened to a device pixel (§6.2)
        const float scale = std::sqrt(std::abs(device_transform().scale_x * device_transform().scale_y - device_transform().skew_x * device_transform().skew_y));
        emit_shape(rounded_rect_contour(rect, radius, TESS_TOLERANCE / std::max(scale, 0.0001f)), paint, Cap::Butt, Join::Miter);
    }

    void AlborRenderContext::draw_polyline(const std::span<const Point>& points, const StrokeStyle& stroke) {
        // a polyline with fewer than two vertices has no segment to stroke (§6.2)
        if (!drawable() || points.size() < 2)
            return;
        // the vertices join into one open contour, which the polyline stroke walks (§6.2)
        Contour contour;
        for (const Point& point : points) {
            // a point on top of its predecessor spans no segment, so it adds no cap or join to the contour
            if (!contour.points.empty() && point == contour.points.back().position)
                continue;
            // every vertex corners at, which the round join reads
            ContourPoint vertex;
            vertex.position = point;
            vertex.flags = Corner;
            contour.points.push_back(vertex);
        }
        // a run that collapses onto one point puts no ink down, which the stroke has no segment to carry
        if (contour.points.size() < 2)
            return;
        // the ends and the elbows both close roundly, which is how a control glyph reads (§6.2)
        emit_stroke(contour, stroke.color, stroke.width, Cap::Round, Join::Round, stroke.composition);
    }

    void AlborRenderContext::draw_shadow(const Rect& rect, float radius, const Shadow& shadow) {
        // a cast needs both a colour and a shape, because one without the other puts no ink down (§6.2)
        if (!drawable() || !shadow.casts() || rect.empty())
            return;
        // a cast with a non finite bound or kernel cannot be sized or blurred, so it puts no ink down (§6.2)
        if (!std::isfinite(rect.x) || !std::isfinite(rect.y) || !std::isfinite(rect.width) || !std::isfinite(rect.height) || !std::isfinite(radius) || !std::isfinite(shadow.offset.x) || !std::isfinite(shadow.offset.y) || !std::isfinite(shadow.blur))
            return;
        // the caster moves by the shadow offset, which is where the cast falls (§6.2)
        const Rect caster = Rect::from_origin_size(Point{.x = rect.x + shadow.offset.x, .y = rect.y + shadow.offset.y}, Size{.width = rect.width, .height = rect.height});
        // the cast is described in device space, where the blur kernel measures its sigma (§6.3, AD-27)
        const Transform device = device_transform();
        // the four corners are mapped, because a skewed caster is a quad that two corners cannot bound (§6.2, AD-27)
        const Point corners[] = {Point{.x = caster.x, .y = caster.y}, Point{.x = caster.x + caster.width, .y = caster.y}, Point{.x = caster.x + caster.width, .y = caster.y + caster.height}, Point{.x = caster.x, .y = caster.y + caster.height}};
        // the first mapped corner starts every edge of the bound (§6.2)
        const Point first = device.apply(corners[0]);
        // the left edge starts at the first corner (§6.2)
        float left = first.x;
        // the right edge starts at the same corner (§6.2)
        float right = left;
        // the top edge starts at the same corner (§6.2)
        float top = first.y;
        // the bottom edge starts at the same corner (§6.2)
        float bottom = top;
        // every further corner widens the edges, which keeps the cast around the shape it came from (§6.2)
        for (const Point& corner : corners) {
            // the corner lands where the transform places it (§6.2)
            const Point drawn = device.apply(corner);
            // the left edge follows the leftmost corner (§6.2)
            left = std::min(left, drawn.x);
            // the right edge follows the rightmost corner (§6.2)
            right = std::max(right, drawn.x);
            // the top edge follows the topmost corner (§6.2)
            top = std::min(top, drawn.y);
            // the bottom edge follows the bottommost corner (§6.2)
            bottom = std::max(bottom, drawn.y);
        }
        // the radius and the blur scale with the device, which keeps the cast the same logical size (AD-27)
        const float scale = std::sqrt(std::abs(device.scale_x * device.scale_y - device.skew_x * device.skew_y));
        BatchShadow cast;
        // the caster is placed from its own space, so a rotation or a skew reaches the silhouette (§6.2, §6.1)
        cast.transform = Transform::translation(caster.x, caster.y).then(device);
        // the local extent is the caster's authored size, which the silhouette measures its corners against (§6.2)
        cast.extent = Size{.width = caster.width, .height = caster.height};
        // the mapped box bounds where the placed shape lands, which sizes the offscreen target (§6.2)
        cast.rect = Rect{.x = left, .y = top, .width = right - left, .height = bottom - top};
        // the radius stays in the caster's own space, where the silhouette applies it (§6.2, AD-27)
        cast.radius = radius;
        // the reference treats the blur radius as twice the sigma, which the kernel matches (§6.2, AD-26)
        cast.sigma = shadow.blur * 0.5f * scale;
        // the reach is the reference's three blur radii, which is six sigmas and bounds the offscreen layer (§6.2, AD-26)
        cast.reach = shadow.blur_reach() * scale;
        cast.color = pack_color(shadow.color.with_alpha(m_opacity));
        cast.scissor = scissor();
        // the shadow joins the frame in paint order, which the draw that casts it composites first (§6.2)
        const int index = static_cast<int>(m_batch.shadows.size());
        m_batch.shadows.push_back(cast);
        // the draw carries the cast, so a backend composites it under the shape it belongs to (§6.2)
        BatchDraw draw;
        draw.shadow = index;
        draw.scissor = cast.scissor;
        draw.color = cast.color;
        m_batch.draws.push_back(draw);
    }

    void AlborRenderContext::append_glyph_mesh(const GlyphMesh& mesh, float offset_x, float offset_y, const Color& color, CompositionMode composition) {
        // the mesh starts at the current index and vertex, which the draw's base vertex names
        const std::uint32_t index_begin = static_cast<std::uint32_t>(m_batch.indices.size());
        const std::uint32_t vertex_begin = static_cast<std::uint32_t>(m_batch.vertices.size());
        // the cached vertices are copied as one block, which a debug build copies far faster than one push at a time
        m_batch.vertices.insert(m_batch.vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        // every copied vertex lands at the glyph position, which a translation keeps exact (AD-27)
        for (std::size_t index = vertex_begin; index < m_batch.vertices.size(); index++) {
            m_batch.vertices[index].x += offset_x;
            m_batch.vertices[index].y += offset_y;
        }
        // the cached indices are copied as one block too, which keeps the triangle list the mesh carried (AD-27)
        m_batch.indices.insert(m_batch.indices.end(), mesh.indices.begin(), mesh.indices.end());
        // the mesh is one draw, which its own zero based indices reach through the batch's vertex base (§6.3, AD-06)
        record(EmittedRange{.index_begin = index_begin, .index_count = static_cast<std::uint32_t>(m_batch.indices.size()) - index_begin}, CoverageKind::Plain, 1.0f, color.with_alpha(m_opacity), 0, false, composition, vertex_begin);
    }

    void AlborRenderContext::append_cached_glyph(const GlyphPathKey& key, const std::vector<PathVerb>& verbs, const std::vector<Point>& points, float device_x, float device_y, const Color& color, CompositionMode composition) {
        // a glyph with no point draws nothing, so no mesh is built for it (§6.2)
        if (points.empty())
            return;
        // the key names the mesh by the outline and the scale its fringe lands at (§6.4, AD-27)
        const GlyphMeshKey mesh_key{.path = key, .device_scale = m_device_scale};
        // a mesh an earlier frame expanded answers before the outline is walked again (§6.4, AD-06)
        if (const std::shared_ptr<const GlyphMesh> held = m_glyph_meshes->find(mesh_key); held != nullptr) {
            // the mesh sits at the glyph origin in device space, so the device position places it (AD-27)
            append_glyph_mesh(*held, device_x, device_y, color, composition);
            return;
        }
        // the outline is measured in device space without the translate, which the replay adds back (AD-27)
        std::vector<Point> scaled;
        scaled.reserve(points.size());
        for (const Point& point : points)
            scaled.push_back(Point{.x = point.x * m_device_scale, .y = point.y * m_device_scale});
        // the subpaths become contours, which one group fill sweeps so the counters stay open (§6.4)
        std::vector<Contour> contours = build_contours(verbs, scaled);
        // the mesh is expanded into a batch of its own, which the cache keeps as device space geometry (§6.4)
        FrameBatch scratch;
        (void)expand_fill_group(scratch, contours, FillRule::NonZero);
        // the expanded mesh is shared under the identity it was built for, so a later frame replays it (§6.4)
        std::shared_ptr<GlyphMesh> built = std::make_shared<GlyphMesh>();
        built->vertices = std::move(scratch.vertices);
        built->indices = std::move(scratch.indices);
        m_glyph_meshes->store(mesh_key, built);
        // the first frame draws the mesh it just built, under the same placement a hit uses (AD-27)
        append_glyph_mesh(*built, device_x, device_y, color, composition);
    }

    void AlborRenderContext::draw_text(const TextLayout& layout, Point origin, const Paint& paint) {
        // a run with no glyph or a context the frame does not draw through records nothing (§6.2)
        if (!drawable() || layout.empty())
            return;
        // the text takes the fill colour when the paint fills, and the stroke colour otherwise (§6.2)
        const Color color = paint.fills() ? paint.fill : paint.stroke;
        // a mesh is cached in device space, so it answers only while the scene transform is a translation (AD-27)
        const bool mesh_cacheable = m_glyph_meshes != nullptr && m_transform.scale_x == 1.0f && m_transform.scale_y == 1.0f && m_transform.skew_x == 0.0f && m_transform.skew_y == 0.0f;
        // the glyphs are replayed as shaped, which is what stage one measured (§9.1, AD-18)
        const ShapedRun& run = *layout.run;
        // every line carries its own typeface and its own baseline (§9.1)
        for (const ShapedRun::Line& line : run.lines()) {
            // a line this backend cannot resolve draws nothing, which is a refusal rather than a blank (§9.1)
            if (!line.font.valid())
                continue;
            // the baseline is the run origin under the line's own origin (§9.1)
            const Point baseline{.x = origin.x + line.origin.x, .y = origin.y + line.origin.y};
            // every glyph is its own outline, whose counters the group fill cuts (§6.2, §6.4)
            for (const ShapedGlyph& glyph : line.glyphs) {
                // the path key names the outline the glyph needs, which the cache and the walk both read (§6.4)
                const GlyphPathKey key{.font_hash = line.font.font_hash(), .glyph_id = glyph.id, .font_size = run.font_size()};
                // the glyph sits at its own offset from the baseline, which the shaped run placed (§9.1)
                const float glyph_x = baseline.x + glyph.position.x;
                const float glyph_y = baseline.y + glyph.position.y;
                // the glyph lands at its scene position under the device scale, which the mesh replay places it at (AD-27)
                const float device_x = (m_transform.translate_x + glyph_x) * m_device_scale;
                const float device_y = (m_transform.translate_y + glyph_y) * m_device_scale;
                // a mesh an earlier frame expanded answers before the outline is walked again (§6.4, AD-06)
                if (mesh_cacheable) {
                    // the mesh key adds the scale its fringe lands at, which the cache replays by (AD-27)
                    const GlyphMeshKey mesh_key{.path = key, .device_scale = m_device_scale};
                    // a hit replays the cached triangles at the glyph position, which skips the walk (§6.4)
                    if (const std::shared_ptr<const GlyphMesh> held_mesh = m_glyph_meshes->find(mesh_key); held_mesh != nullptr) {
                        // the mesh sits at the glyph origin in device space, so the device position places it (AD-27)
                        append_glyph_mesh(*held_mesh, device_x, device_y, color, paint.composition);
                        // the glyph is drawn, so the rest of the loop belongs to the next one (§9.1)
                        continue;
                    }
                }
                // a hit draws a path an earlier frame walked, and a miss walks the font below (§9.1, AD-06)
                const std::shared_ptr<const GlyphPath> held = m_glyph_paths != nullptr ? m_glyph_paths->find(key) : nullptr;
                // the walk runs into a local, so a context with no cache allocates nothing a frame (§9.1, AD-06)
                GlyphPath walked;
                // a miss walks the font bytes the run carries, which needs no platform typeface (§9.1, AD-34)
                if (held == nullptr)
                    walked = glyph_path(line.font, glyph.id, run.font_size());
                // a walk is retained only where a surface keeps a cache, under that identity (§6.4, AD-06)
                if (held == nullptr && m_glyph_paths != nullptr)
                    m_glyph_paths->store(key, std::make_shared<const GlyphPath>(walked));
                // the path is the cached walk on a hit and the local walk on a miss (§6.4)
                const GlyphPath& path = held != nullptr ? *held : walked;
                // a glyph without a visible shape draws nothing, which a space is (§6.2)
                if (path.points.empty())
                    continue;
                // a cacheable glyph replays its mesh or expands it once, which keeps a scroll frame from sweeping (§6.4)
                if (mesh_cacheable) {
                    // the key names the outline and the device scale, which the mesh cache replays by (§6.4, AD-27)
                    append_cached_glyph(key, path.verbs, path.points, device_x, device_y, color, paint.composition);
                    // the glyph is drawn, so the per frame expansion below is skipped (§6.2)
                    continue;
                }
                // the outline shifts onto the glyph position before the device transform maps it (§6.3, AD-27)
                std::vector<Point> points;
                points.reserve(path.points.size());
                for (const Point& point : path.points)
                    points.push_back(Point{.x = point.x + glyph_x, .y = point.y + glyph_y});
                // the subpaths become contours, which one group fill sweeps so the counters stay open (§6.4)
                std::vector<Contour> contours = build_contours(path.verbs, points);
                for (Contour& contour : contours)
                    to_device(contour);
                const EmittedRange range = expand_fill_group(m_batch, contours, FillRule::NonZero);
                // the fill draws with the lateral coverage as its alpha, dimmed by the node opacity (§6.2)
                record(range, CoverageKind::Plain, 1.0f, color.with_alpha(m_opacity), 0, false, paint.composition);
            }
        }
    }

    void AlborRenderContext::draw_line_batch(const std::shared_ptr<const LineBatch>& batch, const Transform& transform, const StrokeStyle& stroke) {
        // a batch with no segment draws nothing (§6.4, AD-06)
        if (!drawable() || !batch || batch->segment_count() == 0)
            return;
        // the retained transform applies before the current one, which is where the scene placed the segments (§6.4)
        const Transform outer = m_transform;
        m_transform = transform.then(outer);
        // the batch coalesces into one draw, which is what makes its replay constant time (§6.4, AD-06)
        const std::uint32_t index_begin = static_cast<std::uint32_t>(m_batch.indices.size());
        // every consecutive point pair is one open two point contour, which the stroke caps at both ends (§6.4)
        const std::span<const Point> points = batch->points();
        StrokeEmission last;
        for (std::size_t index = 0; index + 1 < points.size(); index += 2) {
            // the two endpoints carry the corner flag the join calculation reads
            Contour contour;
            ContourPoint start;
            start.position = points[index];
            start.flags = Corner;
            contour.points.push_back(start);
            ContourPoint end;
            end.position = points[index + 1];
            end.flags = Corner;
            contour.points.push_back(end);
            // the segments draw with the butt ends and the miter corners the retained style asks for (§6.4)
            to_device(contour);
            last = stroke_geometry(contour, stroke.width, Cap::Butt, Join::Miter);
        }
        // the one draw spans every segment the batch expanded, dimmed once by the opacity and the hairline alpha (§6.4)
        const Color dimmed = stroke.color.with_alpha(m_opacity).with_alpha(last.alpha);
        record(EmittedRange{.index_begin = index_begin, .index_count = static_cast<std::uint32_t>(m_batch.indices.size()) - index_begin}, CoverageKind::Folded, last.ramp, dimmed, 0, false, stroke.composition);
        // the transform the draw was recorded under is restored (§6.4)
        m_transform = outer;
    }

    void AlborRenderContext::draw_path(const std::shared_ptr<const PathResource>& path, const Transform& transform, const Paint& paint) {
        // a path with no command draws nothing (§6.4, AD-06)
        if (!drawable() || !path || path->verbs().empty())
            return;
        // the retained transform applies before the current one, which is where the scene placed the contour (§6.4)
        const Transform outer = m_transform;
        m_transform = transform.then(outer);
        // every contour of the stream fills first, as one group, so an inner contour cuts a hole (§6.4)
        std::vector<Contour> contours = build_contours(path->verbs(), path->points());
        // the contours land in device space once, which the fill and the stroke both measure in (§6.3, AD-27)
        for (Contour& contour : contours)
            to_device(contour);
        if (paint.fills()) {
            // the group sweeps into one draw, which the fill rule cuts the holes by (§6.2)
            const EmittedRange range = expand_fill_group(m_batch, contours, paint.fill_rule);
            record(range, CoverageKind::Plain, 1.0f, paint.fill.with_alpha(m_opacity), 0, false, paint.composition);
        }
        // the strokes follow over the contours, which the recorded style asks for (§6.4)
        if (paint.strokes()) {
            for (Contour& contour : contours) {
                // the strip folds its lateral coverage around the centre and ramps its ends (nanovg technique)
                const StrokeEmission emission = stroke_geometry(contour, paint.stroke_width, Cap::Butt, Join::Miter);
                // the stroke draw carries the folded ramp, dimmed by the opacity and the hairline alpha
                record(emission.range, CoverageKind::Folded, emission.ramp, paint.stroke.with_alpha(m_opacity).with_alpha(emission.alpha), 0, false, paint.composition);
            }
        }
        // the transform the draw was recorded under is restored (§6.4)
        m_transform = outer;
    }

    void AlborRenderContext::draw_glyph_outline(const GlyphOutline& outline, const Transform& transform, const Paint& paint) {
        // a context the frame does not draw through, or a glyph with no contour, records nothing (§6.2)
        if (!drawable() || outline.empty()) {
            return;
        }
        // a stroked or even odd glyph keeps the general path replay, which the mesh cannot represent (§6.4)
        if (!paint.fills() || paint.strokes() || paint.fill_rule != FillRule::NonZero) {
            draw_path(outline.path(), transform, paint);
            return;
        }
        // a mesh is device space geometry, so only a translation placement answers it (AD-27)
        const bool mesh_cacheable = m_glyph_meshes != nullptr && transform.scale_x == 1.0f && transform.scale_y == 1.0f && transform.skew_x == 0.0f && transform.skew_y == 0.0f;
        // a scaled or sheared glyph replays the retained path, which carries the transform (§6.4)
        if (!mesh_cacheable) {
            draw_path(outline.path(), transform, paint);
            return;
        }
        // the outline's identity names its mesh, which the cache keeps beside the walked paths (§6.4, AD-06)
        const GlyphPathKey key{.font_hash = outline.font_hash(), .glyph_id = outline.glyph_id(), .font_size = outline.font_size()};
        // the outline's pen lands in device space, which the mesh vertices are already built in (AD-27)
        const float device_x = transform.translate_x * m_device_scale;
        const float device_y = transform.translate_y * m_device_scale;
        // the mesh is replayed or expanded once, which is what a scroll frame needs instead of a sweep (§6.4)
        append_cached_glyph(key, outline.verbs(), outline.points(), device_x, device_y, paint.fill, paint.composition);
    }

    void AlborRenderContext::draw_picture(const std::shared_ptr<const PictureResource>& picture, const Transform& transform) {
        // a picture with no command draws nothing (§6.4, AD-06)
        if (!drawable() || !picture || picture->empty())
            return;
        // a placement that collapses spans no device area, so the picture draws nothing (§6.2)
        const float placement_determinant = transform.scale_x * transform.scale_y - transform.skew_x * transform.skew_y;
        if (std::abs(placement_determinant) < SINGULAR_LIMIT)
            return;
        // the picture nests under the transform the scene gave it, which applies before the current one (§6.4)
        const Transform outer = m_transform;
        // the clip the picture was placed under returns when its list ends (§6.4)
        const ClipState outer_clip = m_clip;
        const Transform outer_clip_device = m_clip_device;
        const bool outer_clip_scene = m_clip_scene;
        // the frozen clip transform maps the push space into the scene, which a later transform never moves (§6.2)
        const Transform clip_to_scene = m_clip_device.then(Transform::scaling(1.0f / m_device_scale, 1.0f / m_device_scale));
        // an axis aligned placement rebases the clip exactly, while a rotated one keeps it in scene space (§6.2)
        const bool axis_aligned = std::abs(transform.skew_x) < 0.0001f && std::abs(transform.skew_y) < 0.0001f;
        if (!m_clip_scene && !axis_aligned) {
            // the clip becomes the scene box the push transform maps it into (§6.2)
            const float scene_scale = std::sqrt(std::abs(clip_to_scene.scale_x * clip_to_scene.scale_y - clip_to_scene.skew_x * clip_to_scene.skew_y));
            m_clip.rect = clip_to_scene.map(m_clip.rect);
            m_clip.radius = scene_scale > 0.0f ? std::min(m_clip.radius * scene_scale, std::min(m_clip.rect.width, m_clip.rect.height) * 0.5f) : 0.0f;
            // a scene space clip is scissored by the device scale alone, which keeps the container exact (§6.2)
            m_clip_device = Transform::scaling(m_device_scale, m_device_scale);
            m_clip_scene = true;
        }
        m_transform = transform.then(outer);
        if (!m_clip_scene) {
            // the picture and the clip meet in the scene, so the clip is rebased through both transforms (§6.2, §6.4)
            const Transform picture_to_clip = transform.then(outer).then(clip_to_scene.inverse());
            const Transform clip_to_picture = picture_to_clip.inverse();
            // the radius follows the rebase, exactly as a recorded rounded clip scales it (§6.2)
            const float placement_scale = std::sqrt(std::abs(clip_to_picture.scale_x * clip_to_picture.scale_y - clip_to_picture.skew_x * clip_to_picture.skew_y));
            m_clip.rect = clip_to_picture.map(m_clip.rect);
            m_clip.radius = placement_scale > 0.0f ? std::min(m_clip.radius * placement_scale, std::min(m_clip.rect.width, m_clip.rect.height) * 0.5f) : 0.0f;
            // the frozen device transform follows the rebased clip, so the scissor maps the picture space once (§6.2)
            m_clip_device = device_transform();
        }
        // the list replays against the unclipped base its recorder started from (§6.2, §6.4)
        replay_commands(picture->commands(), *this, DrawCommand::unclipped());
        // the clip, its device transform, its space and the placement return to the scene that drew the picture (§6.4)
        m_clip = outer_clip;
        m_clip_device = outer_clip_device;
        m_clip_scene = outer_clip_scene;
        m_transform = outer;
    }

    void AlborRenderContext::draw_image(const std::shared_ptr<const ImageResource>& image, const Rect& destination, const Paint& paint) {
        // an image with no pixels draws nothing (§6.4, AD-06)
        if (!drawable() || !image || image->pixels().empty() || destination.empty())
            return;
        // the paint dims the sampled texel through its alpha alone, which the reference does too (§6.4, AD-26)
        const float alpha = paint.fills() ? paint.fill.alpha : (paint.strokes() ? paint.stroke.alpha : 1.0f);
        const Color tint = Color::rgba(1.0f, 1.0f, 1.0f, alpha);
        // the pixels upload once per frame, which the backend then caches by the identifier it stamped (AD-06)
        const bool uploaded = std::any_of(m_batch.uploads.begin(), m_batch.uploads.end(), [&image](const BatchUpload& upload) { return upload.id == image->id(); });
        // an image the frame has not uploaded yet joins the upload list, which the backend copies before the draw
        if (!uploaded)
            m_batch.uploads.push_back(BatchUpload{.id = image->id(), .image = image});
        // the texture the backend caches is keyed on the resource identifier, which never repeats (AD-06)
        emit_image(destination, tint, image->id(), paint.composition);
    }

    void AlborRenderContext::draw_mesh(const std::shared_ptr<const MeshResource>& mesh, const std::shared_ptr<const ImageResource>& texture, const Paint& paint) {
        // a context the frame does not draw through, or a mesh with no triangle, records nothing (§6.4)
        if (!drawable() || !mesh || mesh->empty())
            return;
        // a paint that neither fills nor strokes puts no ink down, which a zero opacity leaves (§6.1, §6.4)
        if (!paint.fills() && !paint.strokes())
            return;
        // the paint dims the mesh through its visible channel alone, which the reference does too (§6.4, AD-26)
        const float alpha = paint.fills() ? paint.fill.alpha : paint.stroke.alpha;
        // the tint is white with the paint alpha, because the vertex colour carries the mesh colour (§6.4)
        const Color tint = Color::rgba(1.0f, 1.0f, 1.0f, alpha);
        // the texture identifier starts at zero, which the backend reads as no texture at all (§6.4)
        std::uint64_t texture_id = 0;
        // a texture with pixels is uploaded once per frame, which the backend then caches by its identifier (AD-06)
        if (texture && !texture->pixels().empty()) {
            // the identifier keys the cache, which never repeats (§6.4, AD-06)
            texture_id = texture->id();
            // a texture the frame already carries needs no second upload (AD-06)
            const bool uploaded = std::any_of(m_batch.uploads.begin(), m_batch.uploads.end(), [&texture](const BatchUpload& upload) { return upload.id == texture->id(); });
            // a texture the frame has not uploaded yet joins the upload list, which the backend copies before the draw
            if (!uploaded)
                m_batch.uploads.push_back(BatchUpload{.id = texture->id(), .image = texture});
        }
        // the mesh vertices land in device space under the device transform (§6.3, AD-27)
        const Transform device = device_transform();
        // the vertex run starts at the count the batch already holds, which the draw's base vertex names (§6.3)
        const std::uint32_t vertex_begin = static_cast<std::uint32_t>(m_batch.vertices.size());
        // every vertex is copied with its device position, its texture coordinate and its packed colour (§6.4)
        for (const MeshVertex& vertex : mesh->vertices()) {
            // the device transform maps the user space position onto the physical raster (§6.3, AD-27)
            const Point position = device.apply(vertex.position);
            // the vertex carries the seeds a plain draw holds at one, which leaves the coverage full (§6.3)
            BatchVertex vertex_out;
            vertex_out.x = position.x;
            vertex_out.y = position.y;
            vertex_out.lateral = 1.0f;
            vertex_out.longitudinal = 1.0f;
            vertex_out.u = vertex.uv.x;
            vertex_out.v = vertex.uv.y;
            // the colour premultiplies into the byte order the shader unpacks (§6.3, §6.4)
            vertex_out.color = pack_color(vertex.color);
            m_batch.vertices.push_back(vertex_out);
        }
        // the indices stay zero based, and the draw's base vertex shifts them into this run (§6.3, AD-06)
        const std::uint32_t index_begin = static_cast<std::uint32_t>(m_batch.indices.size());
        // every whole triangle is copied, because a partial one is not a triangle (§6.4)
        for (std::size_t first = 0; first + 2 < mesh->indices().size(); first += 3) {
            // the three indices are read together, because a triangle needs all of them (§6.4)
            const std::uint32_t triangle[3] = {mesh->indices()[first], mesh->indices()[first + 1], mesh->indices()[first + 2]};
            // a triangle that names no vertex is skipped, so a hand-built mesh cannot read past the run (§6.4)
            if (triangle[0] >= mesh->vertices().size() || triangle[1] >= mesh->vertices().size() || triangle[2] >= mesh->vertices().size())
                continue;
            // the three indices join the batch in drawing order (§6.4)
            m_batch.indices.push_back(triangle[0]);
            m_batch.indices.push_back(triangle[1]);
            m_batch.indices.push_back(triangle[2]);
        }
        // the mesh is one draw over the range it appended, dimmed by the context opacity (§6.4)
        record(EmittedRange{.index_begin = index_begin, .index_count = static_cast<std::uint32_t>(m_batch.indices.size()) - index_begin}, CoverageKind::Plain, 1.0f, tint.with_alpha(m_opacity), texture_id, false, paint.composition, vertex_begin);
    }
} // namespace albor::render
