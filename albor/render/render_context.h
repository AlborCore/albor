#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "albor/core/geometry.h"
#include "albor/core/paint.h"
#include "albor/render/frame_scene.h"
#include "albor/render/glyph_outline.h"

namespace albor
{
    // a retained immutable resource the scene build passes down, which the backend replays in constant time (§6.4, AD-06)
    class LineBatch;
    class PathResource;
    class PictureResource;
    class ImageResource;
    class MeshResource;

    // the two dimensional drawing surface a renderer backend hands to the scene build (§6.2)
    class RenderContext
    {
    public:
        virtual ~RenderContext() = default;

        // push the current state, transform and clip onto the state stack (§6.2)
        virtual void save() = 0;

        // pop the state the matching save pushed (§6.2)
        virtual void restore() = 0;

        // replace the current transform (§6.2)
        virtual void set_transform(const Transform& transform) = 0;

        // read back the current transform, which a test asserts against a test double (§6.2)
        [[nodiscard]] virtual const Transform& transform() const = 0;

        // intersect the clip with an axis aligned rectangle (§6.2)
        virtual void clip_rect(const Rect& rect) = 0;

        // intersect the clip with a rounded rectangle (§6.2)
        virtual void clip_rounded_rect(const Rect& rect, float radius) = 0;

        // read back the current clip, which a test asserts against a test double (§6.2)
        [[nodiscard]] virtual const Rect& clip() const = 0;

        // report whether stage one is culling the commands outside a damage region (§6.1)
        [[nodiscard]] virtual bool has_damage_filter() const {
            // a context that is not culling keeps every command, which is the full frame case (§6.1)
            return false;
        }

        // hand out the region stage one culls against, which is empty when nothing is culled (§6.1)
        [[nodiscard]] virtual Rect damage_filter() const {
            // no filter means every command belongs to the frame (§6.1)
            return Rect{};
        }

        // set the opacity every later draw is dimmed by, which is how a node property reaches the surface (§6.1)
        virtual void set_opacity(float opacity) = 0;

        // read back the current opacity, which a test asserts against a test double (§6.1)
        [[nodiscard]] virtual float opacity() const = 0;

        // hand out the ratio the surface maps logical pixels onto, which a surface context reports (§6, AD-27)
        [[nodiscard]] virtual float scale_factor() const {
            // a context with no surface of its own works at the identity ratio (§6, AD-27)
            return 1.0f;
        }

        // resolve a physical pixel length onto the logical pixels commands record in (§6, AD-27)
        [[nodiscard]] float logical_length(float physical) const {
            // a physical length divides by the surface ratio, which is the recorder's density (§6, AD-27)
            const float scale = scale_factor();
            // a non positive ratio falls back to the identity, which keeps the draw finite (§6, AD-27)
            return scale > 0.0f ? physical / scale : physical;
        }

        // begin a layer the later draws composite into, which restores this state at the matching pop (§6.2)
        virtual void push_layer(float opacity) = 0;

        // end the layer the matching push began, compositing its draws once at the layer opacity (§6.2)
        virtual void pop_layer() = 0;

        // draw a filled and stroked rectangle (§6.2)
        virtual void draw_rect(const Rect& rect, const Paint& paint) = 0;

        // draw a filled and stroked rounded rectangle (§6.2)
        virtual void draw_rounded_rect(const Rect& rect, float radius, const Paint& paint) = 0;

        // draw a polyline joined from vertex to vertex, which is the continuous stroke a control glyph needs (§6.2)
        virtual void draw_polyline(const std::span<const Point>& points, const StrokeStyle& stroke) = 0;

        // draw the shadow a shape casts, which the backend blurs offscreen and composites under it (§6.2)
        virtual void draw_shadow(const Rect& rect, float radius, const Shadow& shadow) = 0;

        // draw a shaped text run whose origin is the top left of its box (§6.2, §9.1)
        virtual void draw_text(const TextLayout& layout, Point origin, const Paint& paint) = 0;

        // draw a retained immutable line batch under a transform, which replays without rebuilding geometry (§6.4, AD-06)
        virtual void draw_line_batch(const std::shared_ptr<const LineBatch>& batch, const Transform& transform, const StrokeStyle& stroke) = 0;

        // draw a retained immutable path under a transform, which replays without rebuilding geometry (§6.4, AD-06)
        virtual void draw_path(const std::shared_ptr<const PathResource>& path, const Transform& transform, const Paint& paint) = 0;

        // draw one embedded glyph outline, which a backend with a mesh cache replays without tessellating (§6.4, AD-06)
        virtual void draw_glyph_outline(const GlyphOutline& outline, const Transform& transform, const Paint& paint) {
            // a backend with no glyph mesh cache replays the retained outline path every frame (§6.2)
            draw_path(outline.path(), transform, paint);
        }

        // replay a retained picture's commands in order under a transform (§6.4, AD-06)
        virtual void draw_picture(const std::shared_ptr<const PictureResource>& picture, const Transform& transform) = 0;

        // draw an image into a destination rectangle where bytes are premultiplied and alpha modulates (§6.4, AD-26)
        virtual void draw_image(const std::shared_ptr<const ImageResource>& image, const Rect& destination, const Paint& paint) = 0;

        // draw a retained triangle mesh, which the reference composites as one unit (§6.4, AD-06)
        virtual void draw_mesh(const std::shared_ptr<const MeshResource>& mesh, const std::shared_ptr<const ImageResource>& texture, const Paint& paint) = 0;
    };

    // the surface a window presents into, which owns one drawing context per frame (§6.2)
    class RenderSurface
    {
    public:
        virtual ~RenderSurface() = default;

        // report whether the surface is ready to accept a frame
        [[nodiscard]] virtual bool valid() const = 0;

        // hand out the metrics the surface presents at
        [[nodiscard]] virtual const WindowMetrics& metrics() const = 0;

        // resize the surface, which a window resize requires (§6.2)
        virtual void resize(const WindowMetrics& metrics) = 0;

        // report whether the surface keeps its target between frames, which lets stage one cull (§6.1)
        [[nodiscard]] virtual bool retains_target() const {
            // a surface that redraws every pixel cannot be handed a culled scene (§6.1)
            return false;
        }

        // report whether the surface presents per-pixel alpha, which a popup card and its cast rely on (§5.2, §6.2)
        [[nodiscard]] virtual bool translucent() const {
            // a surface that owns its pixels opaquely presents no alpha (§6.2)
            return false;
        }

        // tell the surface which region the next frame redraws, reporting whether it can retain the target (§6.1)
        virtual bool set_damage_region(const std::optional<Rect>& damage) {
            // a surface that cannot retain pixels refuses the hint and redraws the whole frame (§6.1)
            (void)damage;
            return false;
        }

        // begin a frame and hand out the context that draws it, keeping the frame state the end resolves (§6.1, AD-18)
        virtual RenderContext& begin_frame() = 0;

        // end the frame and present the frame state the begin kept, exactly once per begun frame (§6.1, §6.3)
        virtual void end_frame() = 0;

        // report how many frames the surface handed to its target, which a capture reads across threads (§6.1, §6.3)
        [[nodiscard]] virtual std::size_t presented_frames() const {
            // a surface with no native target presents nothing through this seam (§6.3)
            return 0;
        }

        // read the last FINISHED frame back, refusing before the first or mid frame; see render/screenshot.h (§6.3)
        [[nodiscard]] virtual std::vector<std::uint8_t> read_pixels() const {
            // a surface that cannot read back reports nothing, which is a refusal rather than an error (§6.3)
            return {};
        }

        // read the last FINISHED frame back, waiting no longer than the budget on a device (§6.3)
        [[nodiscard]] virtual std::vector<std::uint8_t> read_pixels_for(std::chrono::milliseconds budget) const {
            // a surface that waits on no device reads at once, which the budget cannot shorten (§6.3)
            (void)budget;
            return read_pixels();
        }
    };
} // namespace albor
