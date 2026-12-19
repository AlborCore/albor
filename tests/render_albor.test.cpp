#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include <gtest/gtest.h>

#include "albor/core/paint.h"
#include "albor/render/font_face.h"
#include "albor/render/frame_scene.h"
#include "albor/render/image_resource.h"
#include "albor/render/line_batch.h"
#include "albor/render/mesh_resource.h"
#include "albor/render/path_resource.h"
#include "albor/render/picture_resource.h"
#include "albor/render/render-albor/albor_batch.h"
#include "albor/render/render-albor/albor_contour.h"
#include "albor/render/render-albor/albor_fill.h"
#include "albor/render/render-albor/albor_geometry.h"
#include "albor/render/render-albor/albor_glyph_cache.h"
#include "albor/render/render-albor/albor_render_context.h"
#include "albor/render/render-albor/albor_renderer_backend.h"
#include "albor/render/render_context.h"
#include "albor/render/renderer_backend.h"
#include "albor/render/resource_factory.h"
#include "albor/render/screenshot.h"
#include "albor/render/shaped_run.h"
#include "albor/render/text_layout.h"
#include "albor/window/window_metrics.h"

using namespace albor;
using namespace albor::render;

TEST(ContourChecks, CountsThePointsCurveVerbsConsume) {
    // arrange a stream that mixes every verb, which the demand must match to the point list (§6.4)
    const PathVerb verbs[6] = {PathVerb::MoveTo, PathVerb::QuadraticTo, PathVerb::CubicTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo};
    // act
    const std::size_t demand = PathResource::point_demand(verbs);
    // assert a quadratic consumes two points and a cubic three, which is what a factory validates (§6.4)
    EXPECT_EQ(demand, 8U);
}

TEST(ContourChecks, FlattensAQuadraticCurveIntoAContour) {
    // arrange a quadratic arc from the origin through a raised control to a level end (§6.4)
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::QuadraticTo};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 5.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert the curve is tessellated into several segments that reach the written end point (§6.4)
    ASSERT_EQ(contours.size(), 1U);
    EXPECT_GT(contours[0].points.size(), 10U);
    EXPECT_FLOAT_EQ(contours[0].points.back().position.x, 10.0f);
    EXPECT_FLOAT_EQ(contours[0].points.back().position.y, 0.0f);
}

TEST(ContourChecks, FlattensACubicCurveIntoAContour) {
    // arrange a cubic arc with two control points, which a spline through samples needs (§6.4)
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::CubicTo};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 2.0f, .y = 10.0f}, Point{.x = 8.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert the curve is tessellated and reaches the written end point (§6.4)
    ASSERT_EQ(contours.size(), 1U);
    EXPECT_GT(contours[0].points.size(), 10U);
    EXPECT_FLOAT_EQ(contours[0].points.back().position.x, 10.0f);
    EXPECT_FLOAT_EQ(contours[0].points.back().position.y, 0.0f);
}

TEST(ContourChecks, AQuadraticWithoutAMoveStartsAtTheOrigin) {
    // arrange a curve that opens without a move, whose current point is the origin (§6.4)
    const PathVerb verbs[1] = {PathVerb::QuadraticTo};
    const Point points[2] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert the first sample leaves the origin rather than the control point (§6.4)
    ASSERT_EQ(contours.size(), 1U);
    ASSERT_FALSE(contours[0].points.empty());
    EXPECT_LT(contours[0].points.front().position.x, 2.0f);
    EXPECT_LT(contours[0].points.front().position.y, 2.0f);
}

TEST(ContourChecks, ACurveAfterCloseStartsAtTheContourStart) {
    // arrange a closed triangle and a curve that follows it, which continues from the contour start (§6.4)
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::Close, PathVerb::QuadraticTo};
    const Point points[5] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert the curve leaves the closed contour's start, not its last point (§6.4)
    ASSERT_FALSE(contours.empty());
    ASSERT_GT(contours[0].points.size(), 3U);
    EXPECT_NEAR(contours[0].points[3].position.x, 10.0f, 2.0f);
    EXPECT_NEAR(contours[0].points[3].position.y, 10.0f, 2.0f);
}

TEST(ContourChecks, BuildsOneClosedContourFromAClosedSquare) {
    // arrange
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_TRUE(contours[0].closed);
    EXPECT_EQ(contours[0].points.size(), 3u);
}

TEST(ContourChecks, NormalizesTheWindingToAPositiveArea) {
    // arrange a square recorded against the winding the expansion normalizes away
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 10.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_GT(polygon_area(contours[0].points), 0.0f);
}

TEST(ContourChecks, LeavesAnOpenContourOpen) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_FALSE(contours[0].closed);
    EXPECT_EQ(contours[0].points.size(), 2u);
}

TEST(ContourChecks, StampsUnitDirectionsAlongTheLeavingSegments) {
    // arrange a square recorded in the winding the normalization keeps
    const PathVerb verbs[5] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    // the first point leaves downward and the second leaves across, which the wrap closes back up
    EXPECT_NEAR(contours[0].points[0].dx, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[0].dy, 1.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[1].dx, 1.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[1].dy, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[2].dx, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[2].dy, -1.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[3].dx, -1.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[3].dy, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[0].length, 10.0f, 0.0001f);
}

TEST(JoinChecks, MarksASquareConvex) {
    // arrange
    Contour contour = rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 10.0f, .height = 10.0f});
    // act
    calculate_joins(contour, 1.0f, Join::Miter, 4.0f);
    // assert
    EXPECT_TRUE(contour.convex);
    // every point of a square turns left, which the winding normalization guarantees
    for (const ContourPoint& point : contour.points)
        EXPECT_TRUE((point.flags & Left) != 0u);
}

TEST(JoinChecks, MarksAnLShapeConcave) {
    // arrange an L whose corner at the notch turns against the others
    const PathVerb verbs[6] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[5] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 4.0f}};
    // act
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    calculate_joins(contours[0], 1.0f, Join::Miter, 4.0f);
    // assert
    EXPECT_FALSE(contours[0].convex);
}

TEST(TransformInverseChecks, InvertsAScaleAndTranslationRoundTrip) {
    // arrange
    const Transform transform{.scale_x = 2.0f, .skew_x = 0.0f, .translate_x = 5.0f, .skew_y = 0.0f, .scale_y = 3.0f, .translate_y = 7.0f};
    const Point point{.x = 3.0f, .y = 4.0f};
    // act
    const Transform inverse = invert_transform(transform);
    // assert
    const Point mapped = transform.apply(point);
    const Point restored = inverse.apply(mapped);
    EXPECT_NEAR(restored.x, point.x, 0.0001f);
    EXPECT_NEAR(restored.y, point.y, 0.0001f);
}

TEST(TransformInverseChecks, InvertsASkewRoundTrip) {
    // arrange a transform with both skews and a translation
    const Transform transform{.scale_x = 1.5f, .skew_x = 0.25f, .translate_x = 3.0f, .skew_y = -0.5f, .scale_y = 2.0f, .translate_y = -4.0f};
    const Point point{.x = 7.0f, .y = -2.0f};
    // act
    const Transform inverse = invert_transform(transform);
    // assert
    const Point mapped = transform.apply(point);
    const Point restored = inverse.apply(mapped);
    EXPECT_NEAR(restored.x, point.x, 0.0001f);
    EXPECT_NEAR(restored.y, point.y, 0.0001f);
}

TEST(TransformInverseChecks, InvertsASingularToTheIdentity) {
    // arrange a transform whose linear part cannot invert
    const Transform transform{.scale_x = 0.0f, .skew_x = 0.0f, .translate_x = 5.0f, .skew_y = 0.0f, .scale_y = 0.0f, .translate_y = 7.0f};
    // act
    const Transform inverse = invert_transform(transform);
    // assert
    EXPECT_EQ(inverse, Transform{});
}

TEST(CurveDivsChecks, GrowsSegmentsWithTheRadius) {
    // act
    const int small = curve_divs(1.0f, 3.14159265358979f, 0.25f);
    const int large = curve_divs(50.0f, 3.14159265358979f, 0.25f);
    // assert
    EXPECT_GT(large, small);
}

TEST(RectContourChecks, WindsAPositiveArea) {
    // arrange
    const Contour contour = rect_contour(Rect{.x = 1.0f, .y = 2.0f, .width = 20.0f, .height = 10.0f});
    // act, assert
    EXPECT_EQ(contour.points.size(), 4u);
    EXPECT_TRUE(contour.closed);
    EXPECT_GT(polygon_area(contour.points), 0.0f);
}

TEST(RoundedRectContourChecks, StaysInsideTheRectangle) {
    // arrange
    const Contour contour = rounded_rect_contour(Rect{.x = 1.0f, .y = 2.0f, .width = 20.0f, .height = 10.0f}, 3.0f, 0.25f);
    // act, assert
    EXPECT_TRUE(contour.closed);
    // every arc point sits inside the rectangle the corners round
    for (const ContourPoint& point : contour.points) {
        EXPECT_GE(point.position.x, 1.0f);
        EXPECT_LE(point.position.x, 21.0f);
        EXPECT_GE(point.position.y, 2.0f);
        EXPECT_LE(point.position.y, 12.0f);
    }
}

TEST(RoundedRectContourChecks, WindsAPositiveArea) {
    // arrange
    const Contour contour = rounded_rect_contour(Rect{.x = 1.0f, .y = 2.0f, .width = 20.0f, .height = 10.0f}, 3.0f, 0.25f);
    // act, assert
    EXPECT_GT(polygon_area(contour.points), 0.0f);
}

TEST(ExpandFillChecks, InsetsTheRingAndExpandsTheFringeOfASquare) {
    // arrange
    Contour contour = rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 10.0f, .height = 10.0f});
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contour);
    // assert
    EXPECT_GT(range.index_count, 0u);
    ASSERT_EQ(contour.convex, true);
    // the fan covers the four inset ring vertices, which the fringe strip then runs beside
    ASSERT_EQ(batch.vertices.size(), 14u);
    EXPECT_NEAR(batch.vertices[0].x, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].y, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].lateral, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[1].x, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[1].y, 9.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].x, 9.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].y, 9.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[3].x, 9.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[3].y, 0.5f, 0.0001f);
    // the fringe crosses from the inset ring to half a fringe outside, per corner
    EXPECT_NEAR(batch.vertices[4].x, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].y, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].lateral, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[5].x, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[5].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[5].lateral, 0.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[13].x, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[13].y, -0.5f, 0.0001f);
    // the fan over the four ring vertices and the eight fringe triangles carry thirty indices
    EXPECT_EQ(batch.indices.size(), 30u);
    // the fringe midpoints sit on the original boundary, which the coverage ramps across
    EXPECT_NEAR((batch.vertices[4].x + batch.vertices[5].x) * 0.5f, 0.0f, 0.0001f);
}

TEST(ExpandFillChecks, RefusesAContourWithoutARing) {
    // arrange an open two point contour, which no fill can cover
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contours[0]);
    // assert
    EXPECT_EQ(range.index_count, 0u);
    EXPECT_EQ(batch.vertices.size(), 0u);
    EXPECT_EQ(batch.indices.size(), 0u);
}

TEST(ExpandStrokeChecks, WrapsARoundCappedLineInTheFringe) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Round, Join::Round, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // two four segment round caps close over the two point body, which the strip indices span
    EXPECT_EQ(batch.vertices.size(), 20u);
    EXPECT_EQ(batch.indices.size(), (20u - 2u) * 3u);
    // the stroke band plus its fringe stays inside the true arc bounds, which the chord approximation sags within
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_GE(min_x, -0.51f);
    EXPECT_LE(max_x, 14.51f);
    EXPECT_GE(min_y, -0.51f);
    EXPECT_LE(max_y, 4.51f);
    // the caps reach past the end points, which the straight body alone never would
    EXPECT_LT(min_x, 2.0f);
    EXPECT_GT(max_x, 12.0f);
}

TEST(ExpandStrokeChecks, EmulatesTheCoverageOfAThinStroke) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 0.25f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 0.5f, 0.0001f);
}

TEST(ExpandStrokeChecks, RampsTheLongitudinalCoverageAcrossAButtCap) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    ASSERT_GE(batch.vertices.size(), 8u);
    EXPECT_NEAR(batch.vertices[0].x, 1.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].longitudinal, 0.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[1].x, 1.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[1].y, 4.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[1].longitudinal, 0.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].x, 2.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].longitudinal, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[3].x, 2.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[3].y, 4.5f, 0.0001f);
    // the end cap mirrors it past the far end
    EXPECT_NEAR(batch.vertices[4].x, 11.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].longitudinal, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].x, 12.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].longitudinal, 0.0f, 0.0001f);
}

TEST(PackColorChecks, PremultipliesAndPacksRedFirst) {
    // act
    const std::uint32_t packed = pack_color(Color::rgba(1.0f, 0.0f, 0.0f, 0.5f));
    // assert
    EXPECT_EQ(packed, 0x80000080u);
}

TEST(PackColorChecks, PacksAnOpaqueGreenIntoTheGreenByte) {
    // act
    const std::uint32_t packed = pack_color(Color::rgb(0.0f, 1.0f, 0.0f));
    // assert
    EXPECT_EQ(packed, 0xFF00FF00u);
}

TEST(ContourChecks, DropsATrailingPointThatRepeatsTheStart) {
    // arrange a square whose close repeats the first point
    const PathVerb verbs[5] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_TRUE(contours[0].closed);
    EXPECT_EQ(contours[0].points.size(), 3u);
}

TEST(ContourChecks, OpensAContourForALeadingLine) {
    // arrange a verb stream that lines before any move
    const PathVerb verbs[2] = {PathVerb::LineTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 5.0f, .y = 5.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_EQ(contours[0].points.size(), 2u);
}

TEST(ContourChecks, ReportsNoAreaUnderThreePoints) {
    // arrange an open two point run
    const std::vector<ContourPoint> points(2);
    // act, assert
    EXPECT_EQ(polygon_area(points), 0.0f);
}

TEST(ContourChecks, IgnoresVerbsWithoutPoints) {
    // arrange verbs whose point list is empty
    const PathVerb verbs[3] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::Close};
    const std::span<const Point> points;
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    ASSERT_EQ(contours.size(), 1u);
    EXPECT_TRUE(contours[0].points.empty());
    EXPECT_TRUE(contours[0].closed);
}

TEST(ContourChecks, SealsNothingWithoutAContour) {
    // arrange a close that follows no move
    const PathVerb verbs[1] = {PathVerb::Close};
    const std::span<const Point> points;
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    EXPECT_EQ(contours.size(), 0u);
}

TEST(ContourChecks, StampsCornerOnEveryRecordedPoint) {
    // arrange a closed triangle
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}};
    // act
    const std::vector<Contour> contours = build_contours(verbs, points);
    // assert
    for (const ContourPoint& point : contours[0].points)
        // every recorded point corners at, which the join calculation bevels from
        EXPECT_TRUE((point.flags & Corner) != 0u);
}

TEST(ExpandFillChecks, SplitsASharpSpikeCorner) {
    // arrange a spike whose notch turns past the fill miter limit on the right hand side
    const PathVerb verbs[5] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 5.0f, .y = 9.0f}, Point{.x = 5.0f, .y = 2.0f}, Point{.x = 8.0f, .y = 6.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contours[0]);
    // assert
    EXPECT_GT(range.index_count, 0u);
    EXPECT_FALSE(contours[0].convex);
    // the notch corner splits into the two edge insets, which the averaged normal never reaches
    bool found_first = false;
    bool found_second = false;
    for (const BatchVertex& vertex : batch.vertices) {
        if (std::abs(vertex.x - 4.5f) < 0.001f && std::abs(vertex.y - 2.0f) < 0.001f)
            found_first = true;
        if (std::abs(vertex.x - 5.4f) < 0.001f && std::abs(vertex.y - 1.7f) < 0.001f)
            found_second = true;
    }
    EXPECT_TRUE(found_first);
    EXPECT_TRUE(found_second);
}

TEST(ExpandStrokeChecks, StitchesASmallSquareThroughItsInnerBevels) {
    // arrange a square whose half width dwarfs its side, which the inner side of every join bevels
    Contour contour = rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 2.0f, .height = 2.0f});
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contour, 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    EXPECT_TRUE(contour.convex);
    // four mitered joins of ten vertices close through the two wrap vertices
    EXPECT_EQ(batch.vertices.size(), 42u);
    EXPECT_EQ(batch.indices.size(), (42u - 2u) * 3u);
}

TEST(ExpandStrokeChecks, BevelsTheCornersOfANotch) {
    // arrange an L stroked under a miter limit every corner exceeds
    const PathVerb verbs[7] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[6] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 1.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    EXPECT_FALSE(contours[0].convex);
    // the band plus its fringe reaches half a fringe past the shape bounds on every side
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_NEAR(min_x, -2.5f, 0.001f);
    EXPECT_NEAR(max_x, 12.5f, 0.001f);
    EXPECT_NEAR(min_y, -2.5f, 0.001f);
    EXPECT_NEAR(max_y, 12.5f, 0.001f);
}

TEST(ExpandStrokeChecks, ArcsTheJoinsOfARoundNotch) {
    // arrange the same notch stroked round, which arcs every corner it widens
    const PathVerb verbs[6] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[5] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 4.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Round, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the arcs keep the band inside the fringe bounds the corners reach
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_GE(min_x, -2.51f);
    EXPECT_LE(max_x, 12.51f);
    EXPECT_GE(min_y, -2.51f);
    EXPECT_LE(max_y, 12.51f);
}

TEST(ExpandStrokeChecks, SquaresTheCapsOfALine) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Square, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the start cap reaches a half width behind the end and the end cap mirrors it
    ASSERT_EQ(batch.vertices.size(), 8u);
    EXPECT_NEAR(batch.vertices[0].x, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[0].longitudinal, 0.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].x, 0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[2].longitudinal, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].x, 13.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[4].longitudinal, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].x, 14.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].y, -0.5f, 0.0001f);
    EXPECT_NEAR(batch.vertices[6].longitudinal, 0.0f, 0.0001f);
}

TEST(ExpandStrokeChecks, RefusesAContourWithoutASegment) {
    // arrange a move that starts nothing
    const PathVerb verbs[1] = {PathVerb::MoveTo};
    const Point points[1] = {Point{.x = 3.0f, .y = 3.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 0.0f, 0.0001f);
    EXPECT_EQ(batch.vertices.size(), 0u);
}

TEST(ExpandFillChecks, FillsARoundedRectangleConvexly) {
    // arrange
    Contour contour = rounded_rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 20.0f, .height = 10.0f}, 3.0f, 0.25f);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contour);
    // assert
    EXPECT_GT(range.index_count, 0u);
    EXPECT_TRUE(contour.convex);
    // the ring stays inside the shape and the fringe reaches half a fringe past it
    for (const BatchVertex& vertex : batch.vertices) {
        // the full coverage seed sits on the inset ring, which stays inside the shape
        if (vertex.lateral >= 1.0f) {
            EXPECT_GE(vertex.x, 0.49f);
            EXPECT_LE(vertex.x, 19.51f);
            EXPECT_GE(vertex.y, 0.49f);
            EXPECT_LE(vertex.y, 9.51f);
        }
        else {
            EXPECT_GE(vertex.x, -0.51f);
            EXPECT_LE(vertex.x, 20.51f);
            EXPECT_GE(vertex.y, -0.51f);
            EXPECT_LE(vertex.y, 10.51f);
        }
    }
}

TEST(ExpandStrokeChecks, StrokesAClosedSquarePlainly) {
    // arrange a square whose half width stays inside every join limit
    Contour contour = rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 10.0f, .height = 10.0f});
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contour, 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // four plain stations of two vertices close through the two wrap vertices
    EXPECT_EQ(batch.vertices.size(), 10u);
    EXPECT_EQ(batch.indices.size(), (10u - 2u) * 3u);
    // the band plus its fringe reaches half a fringe past the square on every side
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_NEAR(min_x, -2.5f, 0.001f);
    EXPECT_NEAR(max_x, 12.5f, 0.001f);
    EXPECT_NEAR(min_y, -2.5f, 0.001f);
    EXPECT_NEAR(max_y, 12.5f, 0.001f);
}

TEST(ExpandStrokeChecks, StrokesAZigzagOpenly) {
    // arrange an open three segment polyline whose corners stay inside every join limit
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 10.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the caps and the two plain stations carry the strip
    EXPECT_EQ(batch.vertices.size(), 12u);
    // the band plus its fringe and the butt caps bound the polyline
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_NEAR(min_x, -0.5f, 0.001f);
    EXPECT_NEAR(max_x, 20.5f, 0.001f);
    EXPECT_NEAR(min_y, -2.5f, 0.001f);
    EXPECT_NEAR(max_y, 12.5f, 0.001f);
}

TEST(ExpandStrokeChecks, MitersAConcaveNotchInwardly) {
    // arrange a small L whose notch bevels inward while the miter holds outward
    const PathVerb verbs[7] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[6] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 2.0f}, Point{.x = 1.0f, .y = 2.0f}, Point{.x = 1.0f, .y = 1.0f}, Point{.x = 2.0f, .y = 1.0f}, Point{.x = 2.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    EXPECT_FALSE(contours[0].convex);
    // six mitered joins of ten vertices close through the two wrap vertices
    EXPECT_EQ(batch.vertices.size(), 62u);
    EXPECT_EQ(batch.indices.size(), (62u - 2u) * 3u);
}

TEST(ExpandStrokeChecks, ArcsTheCornersOfAnOpenZigzag) {
    // arrange an open zigzag stroked round, which arcs both corners
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 10.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Round, Join::Round, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the round caps and the two arced joins stay inside the fringe bounds
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_GE(min_x, -2.51f);
    EXPECT_LE(max_x, 22.51f);
    EXPECT_GE(min_y, -2.51f);
    EXPECT_LE(max_y, 12.51f);
}

TEST(ExpandStrokeChecks, BevelsTheSpikeOfAnOpenSliver) {
    // arrange an open spike whose only join turns past the miter limit
    const PathVerb verbs[3] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.5f}, Point{.x = 0.0f, .y = 1.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 1.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the bevelled spike stays inside the fringe bounds the caps reach
    float min_x = batch.vertices[0].x;
    float max_x = min_x;
    float min_y = batch.vertices[0].y;
    float max_y = min_y;
    for (const BatchVertex& vertex : batch.vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }
    EXPECT_GE(min_x, -0.71f);
    EXPECT_LE(max_x, 12.51f);
    EXPECT_GE(min_y, -4.01f);
    EXPECT_LE(max_y, 5.01f);
}

TEST(ExpandStrokeChecks, DoesNotRepeatTheVerticesOfABevelJoin) {
    // arrange an open turn stroked with the bevel join, which must not emit duplicate vertices
    const PathVerb verbs[3] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Bevel, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    ASSERT_GE(batch.vertices.size(), 2u);
    // a repeated station would create zero area triangles, which the bevel join leaves to the miter branch
    for (std::size_t index = 0; index + 1 < batch.vertices.size(); index++) {
        const BatchVertex& current = batch.vertices[index];
        const BatchVertex& next = batch.vertices[index + 1];
        EXPECT_FALSE(current.x == next.x && current.y == next.y);
    }
}

TEST(ContourChecks, MergesAPointThatRepeatsItsPredecessor) {
    // arrange a square whose second corner repeats the first
    const PathVerb verbs[6] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point repeated[5] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    const Point clean[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    // act
    const std::vector<Contour> with_repeat = build_contours(verbs, repeated);
    const std::vector<Contour> without_repeat = build_contours(verbs, clean);
    // assert
    ASSERT_EQ(with_repeat.size(), 1u);
    ASSERT_EQ(without_repeat.size(), 1u);
    // the repeated point merges away, so the two contours flatten identically
    ASSERT_EQ(with_repeat[0].points.size(), without_repeat[0].points.size());
    for (std::size_t index = 0; index < with_repeat[0].points.size(); index++) {
        EXPECT_NEAR(with_repeat[0].points[index].position.x, without_repeat[0].points[index].position.x, 0.0001f);
        EXPECT_NEAR(with_repeat[0].points[index].position.y, without_repeat[0].points[index].position.y, 0.0001f);
    }
}

TEST(ContourChecks, ClearsTheDirectionOfAZeroLengthSegment) {
    // arrange a contour whose stamped directions are then collapsed by moving a point onto its successor
    const PathVerb verbs[3] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 20.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    // act
    contours[0].points[1].position = contours[0].points[0].position;
    stamp_directions(contours[0]);
    // assert
    EXPECT_NEAR(contours[0].points[0].dx, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[0].dy, 0.0f, 0.0001f);
    EXPECT_NEAR(contours[0].points[0].length, 0.0f, 0.0001f);
}

TEST(CurveDivsChecks, KeepsTheTwoSegmentFloor) {
    // act
    const int segments = curve_divs(0.001f, 3.14159265358979f, 0.25f);
    // assert
    EXPECT_EQ(segments, 2);
}

TEST(CurveDivsChecks, RefusesADegenerateRadiusOrTolerance) {
    // act
    const int radiusless = curve_divs(0.0f, 3.14159265358979f, 0.25f);
    const int toleranceless = curve_divs(3.0f, 3.14159265358979f, 0.0f);
    // assert
    EXPECT_EQ(radiusless, 2);
    EXPECT_EQ(toleranceless, 2);
}

TEST(RoundedRectContourChecks, FallsBackToTheRectangleWithoutARadius) {
    // arrange
    const Rect rect = Rect{.x = 1.0f, .y = 2.0f, .width = 20.0f, .height = 10.0f};
    // act
    const Contour rounded = rounded_rect_contour(rect, 0.0f, 0.25f);
    const Contour plain = rect_contour(rect);
    // assert
    ASSERT_EQ(rounded.points.size(), plain.points.size());
    for (std::size_t index = 0; index < rounded.points.size(); index++)
        EXPECT_EQ(rounded.points[index].position, plain.points[index].position);
}

TEST(RoundedRectContourChecks, ClampsANegativeRadiusToTheRectangle) {
    // arrange
    const Rect rect = Rect{.x = 0.0f, .y = 0.0f, .width = 10.0f, .height = 10.0f};
    // act
    const Contour contour = rounded_rect_contour(rect, -3.0f, 0.25f);
    // assert
    EXPECT_EQ(contour.points.size(), 4u);
    for (const ContourPoint& point : contour.points) {
        EXPECT_TRUE(std::isfinite(point.position.x));
        EXPECT_TRUE(std::isfinite(point.position.y));
    }
}

TEST(RoundedRectContourChecks, CornersEveryArcPoint) {
    // arrange
    const Contour contour = rounded_rect_contour(Rect{.x = 0.0f, .y = 0.0f, .width = 20.0f, .height = 10.0f}, 3.0f, 0.25f);
    // act, assert
    for (const ContourPoint& point : contour.points)
        // the arc points corner at, which the join calculation bevels from
        EXPECT_TRUE((point.flags & Corner) != 0u);
}

TEST(ExpandFillChecks, BevelsASharpApexWithoutAMiterSpike) {
    // arrange a sliver whose apex turns almost all the way back
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[3] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.1f}, Point{.x = 20.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contours[0]);
    // assert
    EXPECT_GT(range.index_count, 0u);
    // the apex bevels its outer edge, so no fringe vertex shoots down the capped miter normal
    for (const BatchVertex& vertex : batch.vertices) {
        EXPECT_LE(std::abs(vertex.y), 1.0f);
    }
}

TEST(ExpandStrokeChecks, ReportsTheRampOfAPlainStroke) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.ramp, 2.5f, 0.0001f);
}

TEST(ExpandStrokeChecks, ReportsTheRampOfAClampedHairline) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 0.25f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_NEAR(emission.ramp, 1.0f, 0.0001f);
    EXPECT_NEAR(emission.alpha, 0.5f, 0.0001f);
}

TEST(ExpandStrokeChecks, RefusesAZeroWidthStroke) {
    // arrange
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 0.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_EQ(emission.range.index_count, 0u);
    EXPECT_NEAR(emission.alpha, 0.0f, 0.0001f);
    EXPECT_EQ(batch.vertices.size(), 0u);
}

TEST(ExpandStrokeChecks, AlternatesTheStripWinding) {
    // arrange a butt capped line, whose two caps carry four vertex strips
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_GT(emission.range.index_count, 0u);
    // the first strip pair winds forwards and the second backwards, which a culling backend needs
    ASSERT_GE(batch.indices.size(), 6u);
    EXPECT_EQ(batch.indices[0], 0u);
    EXPECT_EQ(batch.indices[1], 1u);
    EXPECT_EQ(batch.indices[2], 2u);
    EXPECT_EQ(batch.indices[3], 2u);
    EXPECT_EQ(batch.indices[4], 1u);
    EXPECT_EQ(batch.indices[5], 3u);
}

TEST(ExpandStrokeChecks, WrapsAClosedTwoPointContourWithoutCaps) {
    // arrange a closed contour whose two points enclose no area
    const PathVerb verbs[3] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[2] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 12.0f, .y = 2.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const StrokeEmission emission = expand_stroke(batch, contours[0], 2.0f, Cap::Butt, Join::Miter, 4.0f, 0.25f);
    // assert
    EXPECT_GT(emission.range.index_count, 0u);
    EXPECT_NEAR(emission.alpha, 1.0f, 0.0001f);
    // the loop carries two stations plus the wrap, which no cap extends
    EXPECT_EQ(batch.vertices.size(), 6u);
}

TEST(PackColorChecks, ClampsChannelsOutsideTheUnitRange) {
    // act
    const std::uint32_t packed = pack_color(Color{.red = 2.0f, .green = -1.0f, .blue = 0.0f, .alpha = 1.0f});
    // assert
    EXPECT_EQ(packed, 0xFF0000FFu);
}

TEST(PackColorChecks, PacksATransparentColourAsNothing) {
    // act
    const std::uint32_t packed = pack_color(Color::rgba(1.0f, 1.0f, 1.0f, 0.0f));
    // assert
    EXPECT_EQ(packed, 0x00000000u);
}

TEST(PackColorChecks, PacksANonFiniteChannelAsTheEmptyEndpoint) {
    // arrange a channel that compares to nothing, which a clamp would pass through
    const float nan = std::nanf("");
    // act
    const std::uint32_t packed = pack_color(Color{.red = nan, .green = 1.0f, .blue = 0.0f, .alpha = 1.0f});
    // assert
    EXPECT_EQ(packed, 0xFF00FF00u);
}

TEST(AlborRenderContextChecks, StartsUnclippedAtTheFullExtent) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 80.0f});
    // act
    const AlborRenderContext context(batch, extent, 2.0f);
    // assert
    EXPECT_EQ(context.clip(), extent);
    EXPECT_EQ(context.transform(), Transform{});
    EXPECT_NEAR(context.opacity(), 1.0f, 0.0001f);
    EXPECT_EQ(context.depth(), 0u);
    // an unclipped draw carries no scissor, which the shader skips
    EXPECT_FALSE(context.scissor().enabled);
}

TEST(AlborRenderContextChecks, TreatsANonPositiveDeviceScaleAsUnit) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    // act
    const AlborRenderContext context(batch, extent, 0.0f);
    // assert
    EXPECT_EQ(context.device_transform(), Transform{});
}

TEST(AlborRenderContextChecks, ReportsTheDeviceScaleForPhysicalLengths) {
    // arrange a context over a two-to-one surface (§6.3, AD-27)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 80.0f});
    // act
    const AlborRenderContext context(batch, extent, 2.0f);
    // assert the context reports its surface ratio and resolves physical pixels onto logical ones (§6, AD-27)
    EXPECT_FLOAT_EQ(context.scale_factor(), 2.0f);
    EXPECT_FLOAT_EQ(context.logical_length(20.0f), 10.0f);
}

TEST(AlborRenderContextShadowChecks, PlacesACastFromItsOwnSpaceUnderAShear) {
    // arrange a context standing under a shear, which slants every caster it draws (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.set_transform(Transform{.skew_y = 0.6f});
    // act one cast is drawn at local coordinates, which the context places and offsets (§6.2)
    context.draw_shadow(Rect::from_origin_size(Point{16.0f, 16.0f}, Size{40.0f, 16.0f}), 4.0f, Shadow{.color = Color::rgb(0.0f, 0.0f, 0.0f), .offset = Point{2.0f, 3.0f}, .blur = 0.0f});
    // assert the placement sends the caster's own origin and its far corner where the shear puts them (§6.2, §6.1)
    ASSERT_EQ(batch.shadows.size(), 1u);
    const BatchShadow& cast = batch.shadows.front();
    EXPECT_FLOAT_EQ(cast.transform.apply(Point{0.0f, 0.0f}).x, 18.0f);
    EXPECT_FLOAT_EQ(cast.transform.apply(Point{0.0f, 0.0f}).y, 29.8f);
    EXPECT_FLOAT_EQ(cast.transform.apply(Point{40.0f, 0.0f}).x, 58.0f);
    EXPECT_FLOAT_EQ(cast.transform.apply(Point{40.0f, 0.0f}).y, 53.8f);
    // assert the caster keeps its authored extent, which the silhouette measures its corners against (§6.2)
    EXPECT_FLOAT_EQ(cast.extent.width, 40.0f);
    EXPECT_FLOAT_EQ(cast.extent.height, 16.0f);
    // assert the radius stays in the caster's own space, where the placed shape applies it (§6.2)
    EXPECT_FLOAT_EQ(cast.radius, 4.0f);
    // assert the mapped box covers the sheared quad, which is taller than the caster it came from (§6.2)
    EXPECT_FLOAT_EQ(cast.rect.x, 18.0f);
    EXPECT_FLOAT_EQ(cast.rect.y, 29.8f);
    EXPECT_FLOAT_EQ(cast.rect.width, 40.0f);
    EXPECT_FLOAT_EQ(cast.rect.height, 40.0f);
}

TEST(AlborRenderContextShadowChecks, ScalesThePlacementAndBlurButNotTheCasterExtent) {
    // arrange a context drawing at two device pixels per logical point, which a retina surface does (§6.3, AD-27)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 200.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    // act one cast is drawn, which the device scale spreads (§6.2)
    context.draw_shadow(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 10.0f}), 5.0f, Shadow{.color = Color::rgb(0.0f, 0.0f, 0.0f), .offset = Point{0.0f, 0.0f}, .blur = 4.0f});
    // assert the sigma doubles with the device, because the kernel measures in device pixels (§6.2, AD-27)
    ASSERT_EQ(batch.shadows.size(), 1u);
    EXPECT_FLOAT_EQ(batch.shadows.front().sigma, 4.0f);
    // assert the reach doubles as well, because it sizes the offscreen target in device pixels (§6.2)
    EXPECT_FLOAT_EQ(batch.shadows.front().reach, 24.0f);
    // assert the placement carries the device scale, because the silhouette reads it from there alone (§6.2, AD-27)
    EXPECT_FLOAT_EQ(batch.shadows.front().transform.scale_x, 2.0f);
    EXPECT_FLOAT_EQ(batch.shadows.front().transform.scale_y, 2.0f);
    EXPECT_FLOAT_EQ(batch.shadows.front().transform.translate_x, 20.0f);
    EXPECT_FLOAT_EQ(batch.shadows.front().transform.translate_y, 40.0f);
    // assert the extent stays logical, because the silhouette applies the scale itself (§6.2, AD-27)
    EXPECT_FLOAT_EQ(batch.shadows.front().extent.width, 30.0f);
    EXPECT_FLOAT_EQ(batch.shadows.front().extent.height, 10.0f);
    // assert the radius stays logical too, which the silhouette scales with the extent (§6.2)
    EXPECT_FLOAT_EQ(batch.shadows.front().radius, 5.0f);
}

TEST(DrawCommandReplayChecks, ADrawingRecordedUnderATransformLandsWhereTheTransformPutsIt) {
    // arrange a picture holding one square recorded at a translation, which is what a transformed subtree records (§6.4)
    PictureRecorder recorder;
    recorder.set_transform(Transform::translation(20.0f, 30.0f));
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(5u, recorder.commands());
    // the batch the context accumulates into stands for the frame being built (§6.3)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act the picture draws under no transform of its own, so only the recorded one can place the square (§6.4)
    context.draw_picture(picture, Transform{});
    // assert the frame carries geometry, because a picture that drops its content draws nothing (§6.4)
    ASSERT_FALSE(batch.vertices.empty());
    // every vertex lands inside the translated square, which is where the recorder transform put it (§6.2, §6.4)
    for (const BatchVertex& vertex : batch.vertices) {
        // the fill straddles the boundary with its fringe, so the square reaches one pixel past its edge (§6.3)
        EXPECT_GE(vertex.x, 20.0f - 1.5f);
        EXPECT_LE(vertex.x, 30.0f + 1.5f);
        // the vertical edge is translated by the same transform (§6.1)
        EXPECT_GE(vertex.y, 30.0f - 1.5f);
        EXPECT_LE(vertex.y, 40.0f + 1.5f);
    }
}

TEST(DrawCommandReplayChecks, ADrawingRecordedWithNoTransformStaysWhereItWasRecorded) {
    // arrange the same square recorded under no transform, which keeps the two cases comparable (§6.4)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(6u, recorder.commands());
    // the batch the context accumulates into stands for the frame being built (§6.3)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_picture(picture, Transform{});
    // assert the frame carries geometry, because the picture holds one shape (§6.4)
    ASSERT_FALSE(batch.vertices.empty());
    // every vertex stays around the origin, because nothing moved the square (§6.2)
    for (const BatchVertex& vertex : batch.vertices) {
        // the fill straddles the boundary with its fringe, so the square reaches one pixel past its edge (§6.3)
        EXPECT_GE(vertex.x, 0.0f - 1.5f);
        EXPECT_LE(vertex.x, 10.0f + 1.5f);
        // the vertical edge sits around the origin as well (§6.2)
        EXPECT_GE(vertex.y, 0.0f - 1.5f);
        EXPECT_LE(vertex.y, 10.0f + 1.5f);
    }
}

TEST(AlborRenderContextChecks, ATranslatedPictureKeepsTheSceneClipOnTheRaster) {
    // arrange a picture whose local origin lies above the clip it is replayed inside, which a damage frame produces (§6.1)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{4.0f, 0.0f}, Size{20.0f, 12.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(41u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act the scene clip starts below the picture's local origin, while the placement puts the picture inside it (§6.4)
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 20.0f}, Size{64.0f, 20.0f}));
    context.draw_picture(picture, Transform::translation(0.0f, 24.0f));
    // assert the picture drew and its scissor still maps the scene clip rather than a translated copy of it (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point mapped = scissor.inverse.apply(Point{.x = 14.0f, .y = 30.0f});
    EXPECT_LE(std::abs(mapped.x), scissor.extent_x);
    EXPECT_LE(std::abs(mapped.y), scissor.extent_y);
    // a point below the scene clip must stay outside, because a scissor that merely grew would pass the first check (§6.2)
    const Point below = scissor.inverse.apply(Point{.x = 14.0f, .y = 46.0f});
    EXPECT_GT(std::abs(below.y), scissor.extent_y);
}

TEST(AlborRenderContextChecks, APictureInnerClipNarrowsInsideThePictureSpace) {
    // arrange a picture whose fill is clipped in its own space, which a tab label records (§6.2, §6.4)
    PictureRecorder recorder;
    recorder.save();
    recorder.clip_rect(Rect::from_origin_size(Point{4.0f, 0.0f}, Size{20.0f, 12.0f}));
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    recorder.restore();
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(42u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act the scene clip and the picture's inner clip live in different spaces before the placement composes them (§6.2)
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 20.0f}, Size{64.0f, 20.0f}));
    context.draw_picture(picture, Transform::translation(0.0f, 24.0f));
    // assert the inner clip narrowed the fill instead of collapsing it against the scene clip (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point inside = scissor.inverse.apply(Point{.x = 10.0f, .y = 30.0f});
    EXPECT_LE(std::abs(inside.x), scissor.extent_x);
    EXPECT_LE(std::abs(inside.y), scissor.extent_y);
    // a point outside the inner clip must stay outside, because the fill covers the whole picture (§6.2)
    const Point outside = scissor.inverse.apply(Point{.x = 30.0f, .y = 30.0f});
    EXPECT_GT(std::abs(outside.x), scissor.extent_x);
}

TEST(AlborRenderContextChecks, TheSceneClipAndItsDeviceTransformReturnAfterAPicture) {
    // arrange a picture drawn inside a clip, which changes the clip while it replays (§6.4)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(43u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Rect clip = Rect::from_origin_size(Point{10.0f, 10.0f}, Size{40.0f, 30.0f});
    context.clip_rect(clip);
    // act the picture is placed and a rectangle follows it, which the restored clip must cut (§6.2)
    context.draw_picture(picture, Transform::translation(0.0f, 5.0f));
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert the following draw stands under the scene clip again, not the rebased picture clip (§6.2)
    EXPECT_EQ(context.clip(), clip);
    ASSERT_EQ(batch.draws.size(), 2u);
    const BatchScissor& after = batch.draws[1].scissor;
    ASSERT_TRUE(after.enabled);
    EXPECT_NEAR(after.extent_x, 20.0f, 0.0001f);
    EXPECT_NEAR(after.extent_y, 15.0f, 0.0001f);
    // the scissor centre is the scene clip centre, which a clip left in picture space would move (§6.2)
    const Point centre = after.inverse.apply(Point{.x = 30.0f, .y = 25.0f});
    EXPECT_NEAR(centre.x, 0.0f, 0.0001f);
    EXPECT_NEAR(centre.y, 0.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, APictureScaledInsideAClipMapsTheSceneClipOnce) {
    // arrange a picture replayed at double scale inside a scene clip (§6.4)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(44u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Rect clip = Rect::from_origin_size(Point{8.0f, 8.0f}, Size{32.0f, 24.0f});
    context.clip_rect(clip);
    // act the placement scales the picture while the scene clip stays where it was recorded (§6.2)
    context.draw_picture(picture, Transform::scaling(2.0f, 2.0f));
    // assert the scissor covers the scene clip and nothing more, which a missed inverse scale would widen (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point inside = scissor.inverse.apply(Point{.x = 24.0f, .y = 20.0f});
    EXPECT_LE(std::abs(inside.x), scissor.extent_x);
    EXPECT_LE(std::abs(inside.y), scissor.extent_y);
    const Point outside = scissor.inverse.apply(Point{.x = 50.0f, .y = 20.0f});
    EXPECT_GT(std::abs(outside.x), scissor.extent_x);
}

TEST(AlborRenderContextChecks, ASingularPlacementUnderAScaledSceneReplaysNothing) {
    // arrange a scene scaled enough to lift a collapsed placement above the device singularity check (§6.2)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(45u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.set_transform(Transform::scaling(1000.0f, 1000.0f));
    const Transform before = context.transform();
    // act the placement itself collapses, though the composed device transform does not (§6.2)
    context.draw_picture(picture, Transform::scaling(0.00001f, 0.00001f));
    // assert the picture drew nothing and the context stood where it was, not rebased through an identity inverse (§6.2)
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_EQ(context.transform(), before);
    EXPECT_EQ(context.clip(), extent);
}

TEST(AlborRenderContextChecks, APictureInARoundedClipScalesItsRadiusByThePlacement) {
    // arrange a rounded scene clip replayed through a picture at double scale (§6.2, §6.4)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(46u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.clip_rounded_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 40.0f}), 8.0f);
    // act the placement halves the clip and its radius as it enters picture space (§6.2)
    context.draw_picture(picture, Transform::scaling(2.0f, 2.0f));
    // assert the radius follows the placement, so the mask rounds by the scene radius after the scale (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    EXPECT_NEAR(scissor.radius, 4.0f, 0.0001f);
    const Point centre = scissor.inverse.apply(Point{.x = 20.0f, .y = 20.0f});
    EXPECT_LE(std::abs(centre.x), scissor.extent_x);
    EXPECT_LE(std::abs(centre.y), scissor.extent_y);
}

TEST(AlborRenderContextChecks, ANestedPictureMapsBothClips) {
    // arrange a hand built picture nesting another, which is the only way to exercise the recursive path (§6.4)
    PictureRecorder inner;
    inner.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> inner_picture = std::make_shared<const PictureResource>(47u, inner.commands());
    DrawCommand nest = DrawCommand::picture(inner_picture, Transform::translation(0.0f, 4.0f));
    nest.set_clip(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{32.0f, 32.0f}));
    std::vector<DrawCommand> nested;
    nested.push_back(std::move(nest));
    const std::shared_ptr<const PictureResource> outer_picture = std::make_shared<const PictureResource>(48u, nested);
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act the scene clip, the outer picture and the inner picture each place a bound on the fill (§6.2)
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 20.0f}, Size{64.0f, 20.0f}));
    context.draw_picture(outer_picture, Transform::translation(0.0f, 24.0f));
    // assert both clips composed, so the visible band is the scene clip cut by the nest clip (§6.2, §6.4)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point inside = scissor.inverse.apply(Point{.x = 10.0f, .y = 30.0f});
    EXPECT_LE(std::abs(inside.x), scissor.extent_x);
    EXPECT_LE(std::abs(inside.y), scissor.extent_y);
    const Point below = scissor.inverse.apply(Point{.x = 10.0f, .y = 44.0f});
    EXPECT_GT(std::abs(below.y), scissor.extent_y);
}

TEST(AlborRenderContextChecks, ATranslatedPictureMapsAClipPushedBeforeTheTransformMoved) {
    // arrange a clip pushed under one transform, which a later transform must not move (§6.2)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(49u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.set_transform(Transform::translation(10.0f, 0.0f));
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    context.set_transform(Transform::translation(100.0f, 0.0f));
    // act the picture is placed after the transform moved, while the clip stays where it was pushed (§6.2)
    context.draw_picture(picture, Transform::translation(0.0f, 5.0f));
    // assert the rebase used the push transform, so the scissor is the clip the scene actually holds (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point inside = scissor.inverse.apply(Point{.x = 15.0f, .y = 10.0f});
    EXPECT_LE(std::abs(inside.x), scissor.extent_x);
    EXPECT_LE(std::abs(inside.y), scissor.extent_y);
    const Point outside = scissor.inverse.apply(Point{.x = 100.0f, .y = 10.0f});
    EXPECT_GT(std::abs(outside.x), scissor.extent_x);
}

TEST(AlborRenderContextChecks, ARotatedPictureMapsAClipPushedBeforeTheTransformMoved) {
    // arrange a clip pushed under one transform, which the scene conversion must not move either (§6.2)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(50u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{200.0f, 48.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.set_transform(Transform::translation(10.0f, 0.0f));
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    context.set_transform(Transform::translation(100.0f, 0.0f));
    const Transform turn = Transform::translation(-32.0f, -24.0f).then(Transform{.scale_x = 0.0f, .skew_x = -1.0f, .skew_y = 1.0f, .scale_y = 0.0f}).then(Transform::translation(32.0f, 24.0f));
    // act the rotated picture keeps the clip in scene space, which must be the pushed clip (§6.2)
    context.draw_picture(picture, turn);
    // assert the container is the pushed clip, not the one the later transform would map (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    const Point inside = scissor.inverse.apply(Point{.x = 15.0f, .y = 10.0f});
    EXPECT_LE(std::abs(inside.x), scissor.extent_x);
    EXPECT_LE(std::abs(inside.y), scissor.extent_y);
    const Point outside = scissor.inverse.apply(Point{.x = 100.0f, .y = 10.0f});
    EXPECT_GT(std::abs(outside.x), scissor.extent_x);
}

TEST(AlborRenderContextChecks, ARotatedPictureMapsItsInnerClipIntoSceneSpace) {
    // arrange a picture whose square clip is recorded in its own space (§6.2, §6.4)
    PictureRecorder recorder;
    recorder.save();
    recorder.clip_rect(Rect::from_origin_size(Point{24.0f, 24.0f}, Size{16.0f, 16.0f}));
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    recorder.restore();
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(51u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 64.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.clip_rect(Rect::from_origin_size(Point{16.0f, 16.0f}, Size{32.0f, 32.0f}));
    const Transform turn = Transform::translation(-32.0f, -32.0f).then(Transform{.scale_x = 0.70710678f, .skew_x = -0.70710678f, .skew_y = 0.70710678f, .scale_y = 0.70710678f}).then(Transform::translation(32.0f, 32.0f));
    // act the inner clip is mapped through the placement into the scene container (§6.2)
    context.draw_picture(picture, turn);
    // assert the inner clip became its scene box, which the scissor holds in scene space (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    // the 11.31 scene box snaps to whole device pixels, which the scissor holds as 11 (§6.2, AD-26)
    EXPECT_NEAR(scissor.extent_x, 11.0f, 0.0001f);
    EXPECT_NEAR(scissor.extent_y, 11.0f, 0.0001f);
    const Point centre = scissor.inverse.apply(Point{.x = 32.0f, .y = 32.0f});
    EXPECT_LE(std::abs(centre.x), scissor.extent_x);
    EXPECT_LE(std::abs(centre.y), scissor.extent_y);
    const Point corner = scissor.inverse.apply(Point{.x = 17.0f, .y = 17.0f});
    EXPECT_GT(std::abs(corner.x), scissor.extent_x);
    EXPECT_GT(std::abs(corner.y), scissor.extent_y);
}

TEST(AlborRenderContextChecks, ARotatedPictureInsideAScaledPictureKeepsTheContainerExact) {
    // arrange a rotated picture inside an outer picture at double scale, under a scene clip (§6.4)
    PictureRecorder inner;
    inner.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{16.0f, 16.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> inner_picture = std::make_shared<const PictureResource>(52u, inner.commands());
    const Transform turn = Transform::translation(-8.0f, -8.0f).then(Transform{.scale_x = 0.0f, .skew_x = -1.0f, .skew_y = 1.0f, .scale_y = 0.0f}).then(Transform::translation(8.0f, 8.0f));
    std::vector<DrawCommand> nested;
    nested.push_back(DrawCommand::picture(inner_picture, turn));
    const std::shared_ptr<const PictureResource> outer_picture = std::make_shared<const PictureResource>(53u, nested);
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 64.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Rect container = Rect::from_origin_size(Point{8.0f, 8.0f}, Size{16.0f, 16.0f});
    context.clip_rect(container);
    // act the outer scale rebases the clip, while the rotated inner picture keeps it in scene space (§6.2)
    context.draw_picture(outer_picture, Transform::scaling(2.0f, 2.0f));
    // assert the scene container survived both placements instead of doubling with the outer scale (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    EXPECT_NEAR(scissor.extent_x, 8.0f, 0.0001f);
    EXPECT_NEAR(scissor.extent_y, 8.0f, 0.0001f);
    const Point centre = scissor.inverse.apply(Point{.x = 16.0f, .y = 16.0f});
    EXPECT_LE(std::abs(centre.x), scissor.extent_x);
    EXPECT_LE(std::abs(centre.y), scissor.extent_y);
    // the outer clip and transform return after both pictures end (§6.4)
    EXPECT_EQ(context.clip(), container);
    EXPECT_EQ(context.transform(), Transform{});
}

TEST(AlborRenderContextChecks, ARotatedPictureScissorsTheContainerAtTwoToOneScale) {
    // arrange a two-to-one context, where the scene container and the device box differ (§6.1, AD-27)
    PictureRecorder recorder;
    recorder.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    const std::shared_ptr<const PictureResource> picture = std::make_shared<const PictureResource>(54u, recorder.commands());
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 48.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    const Rect container = Rect::from_origin_size(Point{8.0f, 8.0f}, Size{16.0f, 16.0f});
    context.clip_rect(container);
    const Transform turn = Transform::translation(-32.0f, -24.0f).then(Transform{.scale_x = 0.0f, .skew_x = -1.0f, .skew_y = 1.0f, .scale_y = 0.0f}).then(Transform::translation(32.0f, 24.0f));
    // act the scene container is scissored on the physical raster (§6.2, AD-27)
    context.draw_picture(picture, turn);
    // assert the box is the container in device pixels, which a missed inverse scale would double (§6.2)
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    ASSERT_TRUE(scissor.enabled);
    EXPECT_NEAR(scissor.extent_x, 16.0f, 0.0001f);
    EXPECT_NEAR(scissor.extent_y, 16.0f, 0.0001f);
    const Point centre = scissor.inverse.apply(Point{.x = 32.0f, .y = 32.0f});
    EXPECT_LE(std::abs(centre.x), scissor.extent_x);
    EXPECT_LE(std::abs(centre.y), scissor.extent_y);
    const Point outside = scissor.inverse.apply(Point{.x = 64.0f, .y = 32.0f});
    EXPECT_GT(std::abs(outside.x), scissor.extent_x);
}

TEST(AlborRenderContextChecks, SavePushesAndRestorePopsTheWholeState) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 80.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.save();
    context.set_transform(Transform::translation(5.0f, 7.0f));
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    context.set_opacity(0.25f);
    context.restore();
    // assert
    EXPECT_EQ(context.depth(), 0u);
    EXPECT_EQ(context.transform(), Transform{});
    EXPECT_EQ(context.clip(), extent);
    EXPECT_NEAR(context.opacity(), 1.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, RestoreWithNothingPushedIsANoOperation) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.restore();
    // assert
    EXPECT_EQ(context.depth(), 0u);
    EXPECT_EQ(context.clip(), extent);
}

TEST(AlborRenderContextChecks, IntersectsTheClipWithWhatWasAsked) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rect(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}));
    context.clip_rect(Rect::from_origin_size(Point{20.0f, 10.0f}, Size{30.0f, 40.0f}));
    // assert
    EXPECT_EQ(context.clip(), Rect::from_origin_size(Point{20.0f, 20.0f}, Size{20.0f, 30.0f}));
}

TEST(AlborRenderContextChecks, ReducesARoundedClipToItsRectangle) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rounded_rect(Rect::from_origin_size(Point{5.0f, 5.0f}, Size{20.0f, 20.0f}), 6.0f);
    // assert
    EXPECT_EQ(context.clip(), Rect::from_origin_size(Point{5.0f, 5.0f}, Size{20.0f, 20.0f}));
}

TEST(AlborRenderContextChecks, ClampsTheOpacityIntoTheUnitRange) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_opacity(4.0f);
    const float high = context.opacity();
    context.set_opacity(-2.0f);
    const float low = context.opacity();
    // assert
    EXPECT_NEAR(high, 1.0f, 0.0001f);
    EXPECT_NEAR(low, 0.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, ComposesTheDeviceScaleOverTheSceneTransform) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    // act
    context.set_transform(Transform::translation(3.0f, 4.0f));
    // assert
    const Point mapped = context.device_transform().apply(Point{.x = 1.0f, .y = 1.0f});
    EXPECT_NEAR(mapped.x, 8.0f, 0.0001f);
    EXPECT_NEAR(mapped.y, 10.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, RefusesADrawUnderAnEmptyClip) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rect(Rect::from_origin_size(Point{200.0f, 200.0f}, Size{10.0f, 10.0f}));
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(context.clip().empty());
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_TRUE(batch.vertices.empty());
}

TEST(AlborRenderContextChecks, RefusesADrawAtZeroOpacity) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_opacity(0.0f);
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, RefusesADrawUnderACollapsedTransform) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_transform(Transform::scaling(0.0f, 0.0f));
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, FillsAndStrokesARectangleAsTwoDraws) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Rect rect = Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f});
    // act
    context.draw_rect(rect, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f), .stroke = Color::rgb(0.0f, 0.0f, 1.0f), .stroke_width = 2.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 2u);
    EXPECT_EQ(batch.draws[0].coverage, CoverageKind::Plain);
    EXPECT_EQ(batch.draws[0].color, 0xFF0000FFu);
    EXPECT_EQ(batch.draws[1].coverage, CoverageKind::Folded);
    EXPECT_NEAR(batch.draws[1].ramp, 1.5f, 0.0001f);
    EXPECT_EQ(batch.draws[1].color, 0xFFFF0000u);
    // the two draws partition the frame mesh, which the ranges must abut
    EXPECT_EQ(batch.draws[0].index_begin, 0u);
    EXPECT_EQ(batch.draws[0].index_count + batch.draws[1].index_count, batch.indices.size());
}

TEST(AlborRenderContextChecks, FoldsTheOpacityIntoThePackedFill) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_opacity(0.5f);
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(batch.draws[0].color, 0x80000080u);
}

TEST(AlborRenderContextChecks, ScalesTheStrokeWidthByTheDeviceScale) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    // act
    context.draw_rect(extent, Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), .stroke = Color::rgb(1.0f, 1.0f, 1.0f), .stroke_width = 2.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // a two point stroke at double scale folds by two and a half, which the doubled half width decides
    EXPECT_NEAR(batch.draws[0].ramp, 2.5f, 0.0001f);
}

TEST(AlborRenderContextChecks, RefusesAnEmptyRectangle) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_rect(Rect{}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, FillsARoundedRectangle) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_rounded_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{40.0f, 40.0f}), 8.0f, Paint{.fill = Color::rgb(0.0f, 1.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(batch.draws[0].color, 0xFF00FF00u);
    // the arc points sit outside the inset square, which the fan covers
    EXPECT_GT(batch.vertices.size(), 8u);
}

TEST(AlborRenderContextChecks, StrokesAPolylineRoundly) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point points[3] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 50.0f}};
    // act
    context.draw_polyline(points, StrokeStyle{.color = Color::rgb(1.0f, 0.0f, 0.0f), .width = 4.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(batch.draws[0].coverage, CoverageKind::Folded);
}

TEST(AlborRenderContextChecks, RefusesAPolylineOfOneVertex) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point points[1] = {Point{.x = 10.0f, .y = 10.0f}};
    // act
    context.draw_polyline(points, StrokeStyle{.color = Color::rgb(1.0f, 0.0f, 0.0f), .width = 4.0f});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, RefusesAZeroWidthPolyline) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point points[2] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}};
    // act
    context.draw_polyline(points, StrokeStyle{.color = Color::rgb(1.0f, 0.0f, 0.0f), .width = 0.0f});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, CollapsesConsecutivePolylineDuplicates) {
    // arrange the same line with a repeated point at each end and without the repeats
    FrameBatch repeated_batch;
    FrameBatch clean_batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext repeated_context(repeated_batch, extent, 1.0f);
    AlborRenderContext clean_context(clean_batch, extent, 1.0f);
    const Point repeated[4] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}};
    const Point clean[2] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}};
    const StrokeStyle stroke{.color = Color::rgb(1.0f, 0.0f, 0.0f), .width = 4.0f};
    // act the repeated points span no segment, so they must not add a cap or join
    repeated_context.draw_polyline(repeated, stroke);
    clean_context.draw_polyline(clean, stroke);
    // assert the repeated run produces the same geometry as the clean one
    ASSERT_EQ(repeated_batch.draws.size(), 1u);
    ASSERT_EQ(clean_batch.draws.size(), 1u);
    ASSERT_EQ(repeated_batch.vertices.size(), clean_batch.vertices.size());
    ASSERT_EQ(repeated_batch.indices.size(), clean_batch.indices.size());
    for (std::size_t index = 0; index < repeated_batch.vertices.size(); index++) {
        EXPECT_FLOAT_EQ(repeated_batch.vertices[index].x, clean_batch.vertices[index].x);
        EXPECT_FLOAT_EQ(repeated_batch.vertices[index].y, clean_batch.vertices[index].y);
        EXPECT_FLOAT_EQ(repeated_batch.vertices[index].lateral, clean_batch.vertices[index].lateral);
        EXPECT_FLOAT_EQ(repeated_batch.vertices[index].longitudinal, clean_batch.vertices[index].longitudinal);
    }
    EXPECT_EQ(repeated_batch.indices, clean_batch.indices);
}

TEST(AlborRenderContextChecks, RefusesAPolylineThatCollapsesToAPoint) {
    // arrange three copies of one point, whose repeats leave no segment to stroke
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point points[3] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}};
    // act
    context.draw_polyline(points, StrokeStyle{.color = Color::rgb(1.0f, 0.0f, 0.0f), .width = 4.0f});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, RecordsAShadowAsACastTheDrawComposites) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_shadow(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), 4.0f, Shadow{.color = Color::rgba(0.0f, 0.0f, 0.0f, 0.5f), .offset = Point{0.0f, 2.0f}, .blur = 4.0f});
    // assert
    ASSERT_EQ(batch.shadows.size(), 1u);
    ASSERT_EQ(batch.draws.size(), 1u);
    // the draw carries the cast, which a backend composites before the shape it belongs to
    EXPECT_EQ(batch.draws[0].shadow, 0);
    EXPECT_EQ(batch.draws[0].index_count, 0u);
    // the caster moved by the offset, and the blur splits into the sigma and the reach the reference uses
    EXPECT_NEAR(batch.shadows[0].rect.y, 12.0f, 0.0001f);
    EXPECT_NEAR(batch.shadows[0].sigma, 2.0f, 0.0001f);
    EXPECT_NEAR(batch.shadows[0].reach, 12.0f, 0.0001f);
    EXPECT_NEAR(batch.shadows[0].radius, 4.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, RefusesAShadowThatCastsNothing) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_shadow(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), 4.0f, Shadow{});
    // assert
    EXPECT_TRUE(batch.shadows.empty());
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, RefusesAShadowWithNonFiniteGeometry) {
    // arrange a valid caster beside the non finite values a data driven shadow can carry
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    const Rect rect = Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f});
    const Color color = Color::rgba(0.0f, 0.0f, 0.0f, 0.5f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    AlborRenderContext context(batch, extent, 1.0f);
    // act each non finite input is refused, because its device bound or blur has no finite size
    context.draw_shadow(rect, 4.0f, Shadow{.color = color, .offset = Point{.x = nan, .y = 2.0f}, .blur = 4.0f});
    context.draw_shadow(rect, 4.0f, Shadow{.color = color, .offset = Point{.x = 0.0f, .y = 2.0f}, .blur = infinity});
    context.draw_shadow(Rect{.x = 10.0f, .y = 10.0f, .width = nan, .height = 20.0f}, 4.0f, Shadow{.color = color, .offset = Point{.x = 0.0f, .y = 2.0f}, .blur = 4.0f});
    // assert
    EXPECT_TRUE(batch.shadows.empty());
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, DefersTheTextToItsOwnPhase) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_text(TextLayout{}, Point{0.0f, 0.0f}, Paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, StrokesEverySegmentOfALineBatch) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}};
    const LineBatch line_batch(7u, points);
    // act
    context.draw_line_batch(std::make_shared<const LineBatch>(9u, points), Transform::translation(5.0f, 5.0f), StrokeStyle{.color = Color::rgb(1.0f, 1.0f, 1.0f), .width = 2.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(line_batch.segment_count(), 2u);
    EXPECT_EQ(batch.draws[0].index_begin, 0u);
    EXPECT_EQ(batch.draws[0].index_count, batch.indices.size());
    // the retained transform placed the segments, which the lowest vertex proves
    float min_x = batch.vertices[0].x;
    for (const BatchVertex& vertex : batch.vertices)
        min_x = std::min(min_x, vertex.x);
    EXPECT_NEAR(min_x, 4.5f, 0.3f);
    EXPECT_EQ(context.transform(), Transform{});
}

TEST(AlborRenderContextChecks, RefusesAMissingOrEmptyLineBatch) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Point empty[1] = {Point{.x = 0.0f, .y = 0.0f}};
    // act
    context.draw_line_batch(nullptr, Transform{}, StrokeStyle{.color = Color::rgb(1.0f, 1.0f, 1.0f), .width = 2.0f});
    context.draw_line_batch(std::make_shared<const LineBatch>(11u, empty), Transform{}, StrokeStyle{.color = Color::rgb(1.0f, 1.0f, 1.0f), .width = 2.0f});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, FillsAndStrokesARetainedPath) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[3] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 50.0f}, Point{.x = 50.0f, .y = 50.0f}};
    const PathResource path(3u, verbs, points);
    // act
    context.draw_path(std::make_shared<const PathResource>(4u, verbs, points), Transform::translation(2.0f, 3.0f), Paint{.fill = Color::rgb(1.0f, 0.0f, 1.0f), .stroke = Color::rgb(0.0f, 1.0f, 1.0f), .stroke_width = 1.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 2u);
    EXPECT_EQ(batch.draws[0].coverage, CoverageKind::Plain);
    EXPECT_EQ(batch.draws[1].coverage, CoverageKind::Folded);
    EXPECT_EQ(context.transform(), Transform{});
}

TEST(AlborRenderContextChecks, CarriesTheCompositionIntoEveryRecordedDraw) {
    // arrange a context that paints one rectangle and one path with distinct compositions (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PathVerb verbs[4] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[3] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 50.0f}, Point{.x = 50.0f, .y = 50.0f}};
    // act the rectangle blends lighter, the path xor and its stroke the same, and one draw keeps the default
    context.draw_rect(Rect::from_origin_size(Point{4.0f, 4.0f}, Size{20.0f, 20.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f), .composition = CompositionMode::Lighter});
    context.draw_path(std::make_shared<const PathResource>(20u, verbs, points), Transform{}, Paint{.fill = Color::rgb(0.0f, 1.0f, 0.0f), .stroke = Color::rgb(0.0f, 0.0f, 1.0f), .stroke_width = 1.0f, .composition = CompositionMode::Xor});
    context.draw_rect(Rect::from_origin_size(Point{30.0f, 4.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 1.0f, 0.0f)});
    // assert each record carries the composition its paint named, which the backend maps to its blend
    ASSERT_EQ(batch.draws.size(), 4u);
    EXPECT_EQ(batch.draws[0].composition, CompositionMode::Lighter);
    EXPECT_EQ(batch.draws[1].composition, CompositionMode::Xor);
    EXPECT_EQ(batch.draws[2].composition, CompositionMode::Xor);
    EXPECT_EQ(batch.draws[3].composition, CompositionMode::SourceOver);
}

TEST(AlborRenderContextChecks, RecordsTheDrawRangeALayerComposites) {
    // arrange a context that paints one rectangle outside a group and two inside it (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Paint paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)};
    const Rect square = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    // act
    context.draw_rect(square, paint);
    context.push_layer(0.5f);
    context.draw_rect(square, paint);
    context.draw_rect(square, paint);
    context.pop_layer();
    context.draw_rect(square, paint);
    // assert the layer names the two draws it covers and the opacity the group composites at (§6.2)
    ASSERT_EQ(batch.draws.size(), 4u);
    ASSERT_EQ(batch.layers.size(), 1u);
    EXPECT_FLOAT_EQ(batch.layers[0].opacity, 0.5f);
    EXPECT_EQ(batch.layers[0].draw_begin, 1u);
    EXPECT_EQ(batch.layers[0].draw_end, 3u);
}

TEST(AlborRenderContextChecks, NestedLayersKeepTheirOwnDrawRanges) {
    // arrange a group inside a group, where each composites its own children (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Paint paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)};
    const Rect square = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f});
    // act
    context.push_layer(0.5f);
    context.draw_rect(square, paint);
    context.push_layer(0.25f);
    context.draw_rect(square, paint);
    context.pop_layer();
    context.draw_rect(square, paint);
    context.pop_layer();
    // assert the outer group covers every draw and the inner group only its own (§6.2)
    ASSERT_EQ(batch.layers.size(), 2u);
    EXPECT_EQ(batch.layers[0].draw_begin, 0u);
    EXPECT_EQ(batch.layers[0].draw_end, 3u);
    EXPECT_EQ(batch.layers[1].draw_begin, 1u);
    EXPECT_EQ(batch.layers[1].draw_end, 2u);
    EXPECT_FLOAT_EQ(batch.layers[1].opacity, 0.25f);
}

TEST(AlborRenderContextChecks, ALayerPopReturnsTheStateThePushSaved) {
    // arrange a transform and clip the group begins under, which its pop must restore (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.set_transform(Transform::translation(7.0f, 9.0f));
    context.clip_rect(Rect::from_origin_size(Point{2.0f, 2.0f}, Size{80.0f, 80.0f}));
    const Transform saved = context.transform();
    const Rect saved_clip = context.clip();
    // act
    context.push_layer(0.25f);
    context.set_transform(Transform::translation(1.0f, 1.0f));
    context.clip_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{10.0f, 10.0f}));
    context.pop_layer();
    // assert
    EXPECT_EQ(context.transform(), saved);
    EXPECT_EQ(context.clip(), saved_clip);
    EXPECT_EQ(context.depth(), 0u);
}

TEST(AlborRenderContextChecks, ALayerOfNoDrawsRecordsAnEmptyRange) {
    // arrange a group that paints nothing, which an empty node subtree produces (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.push_layer(0.5f);
    context.pop_layer();
    // assert
    ASSERT_EQ(batch.layers.size(), 1u);
    EXPECT_EQ(batch.layers[0].draw_begin, batch.layers[0].draw_end);
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, APopWithNoLayerOpenRecordsNothing) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.pop_layer();
    // assert a mismatched pop cannot close the frame's outer group (§6.2)
    EXPECT_TRUE(batch.layers.empty());
    EXPECT_EQ(context.depth(), 0u);
}

TEST(AlborRenderContextChecks, CutsASameWoundHoleUnderEvenOdd) {
    // arrange a nested path of one winding, which the even odd rule sends through the sweep (§6.2)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PathVerb verbs[10] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 8.0f}, Point{.x = 16.0f, .y = 16.0f}, Point{.x = 16.0f, .y = 24.0f}, Point{.x = 24.0f, .y = 24.0f}, Point{.x = 24.0f, .y = 16.0f}};
    // act
    context.draw_path(std::make_shared<const PathResource>(21u, verbs, points), Transform{}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f), .fill_rule = FillRule::EvenOdd});
    // assert the hole centre lies outside every fill triangle, which the rule the paint named decides
    ASSERT_EQ(batch.draws.size(), 1u);
    const Point hole{.x = 20.0f, .y = 20.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the hole centre is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the centre sits inside
        const float ab = (b.x - a.x) * (hole.y - a.y) - (b.y - a.y) * (hole.x - a.x);
        const float bc = (c.x - b.x) * (hole.y - b.y) - (c.y - b.y) * (hole.x - b.x);
        const float ca = (a.x - c.x) * (hole.y - c.y) - (a.y - c.y) * (hole.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_FALSE(covered);
}

TEST(AlborRenderContextChecks, RefusesAMissingOrEmptyPath) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_path(nullptr, Transform{}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, FillsNothingForAStrokelessPathOfTwoPoints) {
    // arrange a path that closes into no area, which the fill refuses and the stroke never asks for
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PathVerb verbs[2] = {PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[2] = {Point{.x = 10.0f, .y = 10.0f}, Point{.x = 50.0f, .y = 10.0f}};
    // act
    context.draw_path(std::make_shared<const PathResource>(5u, verbs, points), Transform{}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, ReplaysAPictureNestedUnderItsTransform) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    std::vector<DrawCommand> commands;
    commands.push_back(DrawCommand::rectangle(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)}));
    const PictureResource picture(6u, commands);
    // act
    context.draw_picture(std::make_shared<const PictureResource>(8u, commands), Transform::translation(10.0f, 10.0f));
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the nested transform moved the rectangle, so the lowest vertex sits past the translation
    float min_x = batch.vertices[0].x;
    for (const BatchVertex& vertex : batch.vertices)
        min_x = std::min(min_x, vertex.x);
    EXPECT_GE(min_x, 9.4f);
    EXPECT_EQ(context.transform(), Transform{});
}

TEST(AlborRenderContextChecks, ReplaysAPictureItsSceneClipDoesNotReach) {
    // arrange a picture recorded in its own space, drawn at a translation beyond the narrowed scene clip (§6.1, §6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    context.clip_rect(Rect::from_origin_size(Point{40.0f, 40.0f}, Size{10.0f, 10.0f}));
    std::vector<DrawCommand> commands;
    commands.push_back(DrawCommand::rectangle(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)}));
    // act
    context.draw_picture(std::make_shared<const PictureResource>(20u, commands), Transform::translation(40.0f, 40.0f));
    // assert the picture space bound was not culled by a scene space clip, which would drop the visible draw (§6.1)
    EXPECT_EQ(batch.draws.size(), 1u);
}

TEST(AlborRenderContextChecks, AGlyphOutlineReplaysItsRetainedMesh) {
    // arrange one triangular glyph outline, which the surface expands once (§6.4, AD-06)
    GlyphOutlineData data;
    data.verbs = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    data.points = {Point{0.0f, 0.0f}, Point{10.0f, 0.0f}, Point{0.0f, 10.0f}};
    const GlyphOutline outline(11u, 7u, 13.0f, data);
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    const Paint paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)};
    GlyphMeshCache cache;
    // act the first frame expands the outline into the cache and draws it (§6.4)
    FrameBatch first;
    AlborRenderContext drawing(first, extent, 1.0f, nullptr, &cache);
    drawing.draw_glyph_outline(outline, Transform::translation(5.0f, 6.0f), paint);
    // assert the mesh was retained and the frame carried its triangles (§6.4, AD-06)
    EXPECT_EQ(cache.count(), 1u);
    ASSERT_FALSE(first.vertices.empty());
    // act the second frame replays the retained mesh at the same placement (§6.4)
    FrameBatch second;
    AlborRenderContext replaying(second, extent, 1.0f, nullptr, &cache);
    replaying.draw_glyph_outline(outline, Transform::translation(5.0f, 6.0f), paint);
    // assert the same geometry came from the cache, and no second mesh was built (§6.4, AD-06)
    EXPECT_EQ(cache.count(), 1u);
    ASSERT_EQ(second.vertices.size(), first.vertices.size());
    EXPECT_EQ(second.indices, first.indices);
}

TEST(AlborRenderContextChecks, AScaledGlyphOutlineIsNotCachedInDeviceSpace) {
    // arrange a glyph drawn under a scale, which a device space mesh cannot represent (AD-27)
    GlyphOutlineData data;
    data.verbs = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    data.points = {Point{0.0f, 0.0f}, Point{10.0f, 0.0f}, Point{0.0f, 10.0f}};
    const GlyphOutline outline(12u, 8u, 13.0f, data);
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    const Paint paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)};
    GlyphMeshCache cache;
    FrameBatch batch;
    AlborRenderContext context(batch, extent, 1.0f, nullptr, &cache);
    // act
    context.draw_glyph_outline(outline, Transform::scaling(2.0f, 2.0f), paint);
    // assert the scaled outline still drew, but kept no device space mesh (§6.4, AD-27)
    EXPECT_EQ(cache.count(), 0u);
    EXPECT_FALSE(batch.vertices.empty());
}

TEST(AlborRenderContextChecks, RefusesAMissingOrEmptyPicture) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PictureResource empty(10u, {});
    // act
    context.draw_picture(nullptr, Transform{});
    context.draw_picture(std::make_shared<const PictureResource>(12u, std::vector<DrawCommand>{}), Transform{});
    // assert
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_TRUE(empty.empty());
}

TEST(AlborRenderContextChecks, BlitsAnImageAcrossItsDestination) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[16] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    const ImageResource image(13u, 2u, 2u, ImageFormat::RGBA8, pixels);
    // act
    context.draw_image(std::make_shared<const ImageResource>(14u, 2u, 2u, ImageFormat::RGBA8, pixels), Rect::from_origin_size(Point{10.0f, 20.0f}, Size{30.0f, 40.0f}), Paint{.fill = Color::rgba(1.0f, 1.0f, 1.0f, 0.5f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the texture the backend caches is keyed on the resource identifier
    EXPECT_EQ(batch.draws[0].texture, 14u);
    // the paint alpha alone modulates the sampled texel
    EXPECT_EQ(batch.draws[0].color, 0x80808080u);
    // the quad goes through the fringe: four ring vertices, then the strip pairs, then the wrap
    ASSERT_EQ(batch.vertices.size(), 14u);
    EXPECT_EQ(batch.draws[0].index_count, 30u);
    // the fringe vertex outside the top left corner clamps to the first texel
    EXPECT_NEAR(batch.vertices[5].u, 0.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[5].v, 0.0f, 0.0001f);
    // the fringe vertex outside the bottom right corner clamps to the last texel
    EXPECT_NEAR(batch.vertices[9].u, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.vertices[9].v, 1.0f, 0.0001f);
    EXPECT_EQ(image.width(), 2u);
}

TEST(AlborRenderContextChecks, RefusesAMissingOrEmptyImage) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const ImageFormat format = ImageFormat::RGBA8;
    const ImageResource blank(15u, 0u, 0u, format, std::span<const std::uint8_t>{});
    // act
    context.draw_image(nullptr, Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    context.draw_image(std::make_shared<const ImageResource>(16u, 0u, 0u, format, std::span<const std::uint8_t>{}), Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    // assert
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_TRUE(blank.pixels().empty());
}

TEST(AlborRenderContextChecks, RefusesAnImageWithoutADestination) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[4] = {255, 0, 0, 255};
    // act
    context.draw_image(std::make_shared<const ImageResource>(17u, 1u, 1u, ImageFormat::RGBA8, pixels), Rect{}, Paint{});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, CarriesTheScissorOfAClippedDraw) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 80.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    // act
    context.clip_rect(Rect::from_origin_size(Point{10.0f, 20.0f}, Size{40.0f, 20.0f}));
    context.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 80.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    const BatchScissor& scissor = batch.draws[0].scissor;
    EXPECT_TRUE(scissor.enabled);
    // the half extents are half the clip in device pixels, which the shader compares a fragment against
    EXPECT_NEAR(scissor.extent_x, 40.0f, 0.0001f);
    EXPECT_NEAR(scissor.extent_y, 20.0f, 0.0001f);
    // the extents are already device pixels, so the feather stays one device pixel wide at any device scale
    EXPECT_NEAR(scissor.scale_x, 1.0f, 0.0001f);
    EXPECT_NEAR(scissor.scale_y, 1.0f, 0.0001f);
    // the inverse maps a raster position onto the clip centre, which the extent then compares against
    const Point mapped = scissor.inverse.apply(Point{.x = 60.0f, .y = 60.0f});
    EXPECT_NEAR(mapped.x, 0.0f, 0.0001f);
    EXPECT_NEAR(mapped.y, 0.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, CutsEverythingAwayForAClipPushedUnderACollapsedTransform) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_transform(Transform::scaling(0.0f, 0.0f));
    context.clip_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}));
    context.set_transform(Transform{});
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(context.clip().empty());
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_FALSE(context.scissor().enabled);
}

TEST(AlborRenderContextChecks, CutsEverythingAwayForARoundedClipPushedUnderACollapsedTransform) {
    // arrange a rounded clip whose determinant collapses while the transform is pushed
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_transform(Transform::scaling(0.0f, 0.0f));
    context.clip_rounded_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), 8.0f);
    context.set_transform(Transform{});
    context.draw_rect(extent, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert the singular clip cuts every draw, exactly as the rectangular one does
    EXPECT_TRUE(context.clip().empty());
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_FALSE(context.scissor().enabled);
}

TEST(AlborRenderContextChecks, KeepsTheClipFrozenWhenTheTransformMovesOn) {
    // arrange a clip pushed at identity, which a later transform must not move
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    context.set_transform(Transform::translation(100.0f, 100.0f));
    context.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the scissor still maps onto the clip centre, which the moved draw sits far outside
    const BatchScissor& scissor = batch.draws[0].scissor;
    EXPECT_TRUE(scissor.enabled);
    const Point mapped = scissor.inverse.apply(Point{.x = 105.0f, .y = 105.0f});
    EXPECT_GT(std::abs(mapped.x), scissor.extent_x);
    EXPECT_GT(std::abs(mapped.y), scissor.extent_y);
}

TEST(AlborRenderContextChecks, RefusesAnImageWithoutAnIdentifier) {
    // arrange an image the factory never stamped, which carries no texture to cache
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[4] = {255, 0, 0, 255};
    // act
    context.draw_image(std::make_shared<const ImageResource>(0u, 1u, 1u, ImageFormat::RGBA8, pixels), Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, RefusesAnEmptyRoundedRectangle) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.draw_rounded_rect(Rect{}, 4.0f, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(AlborRenderContextChecks, KeepsTheStrokeWidthUnderAQuarterTurn) {
    // arrange a quarter turn, whose determinant must not collapse the stroke width
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const Transform quarter{.scale_x = 0.0f, .skew_x = -1.0f, .translate_x = 0.0f, .skew_y = 1.0f, .scale_y = 0.0f, .translate_y = 0.0f};
    // act
    context.set_transform(quarter);
    context.draw_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), .stroke = Color::rgb(1.0f, 1.0f, 1.0f), .stroke_width = 1.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // a one point stroke keeps its half width, which folds by one over the fringe
    EXPECT_NEAR(batch.draws[0].ramp, 1.0f, 0.0001f);
    // the stroke draws at full coverage, which a determinant that collapsed would have emptied
    EXPECT_EQ(batch.draws[0].color, 0xFFFFFFFFu);
}

TEST(AlborRenderContextChecks, KeepsTheStrokeWidthUnderASkewedTurn) {
    // arrange a sixty degree turn, whose determinant the skew product must carry
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const float cosine = 0.5f;
    const float sine = 0.8660254f;
    const Transform turn{.scale_x = cosine, .skew_x = -sine, .translate_x = 0.0f, .skew_y = sine, .scale_y = cosine, .translate_y = 0.0f};
    // act
    context.set_transform(turn);
    context.draw_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), .stroke = Color::rgb(1.0f, 1.0f, 1.0f), .stroke_width = 1.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // a rotation carries the unit determinant, so the width and the coverage match the unrotated stroke
    EXPECT_NEAR(batch.draws[0].ramp, 1.0f, 0.0001f);
    EXPECT_EQ(batch.draws[0].color, 0xFFFFFFFFu);
}

TEST(AlborRenderContextChecks, FoldsTheOpacityOnceOnTopOfThePaintAlpha) {
    // arrange a half transparent fill under a half opacity
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.set_opacity(0.5f);
    context.draw_rect(extent, Paint{.fill = Color::rgba(1.0f, 0.0f, 0.0f, 0.5f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the paint alpha and the opacity multiply to a quarter, which premultiplies the red to a quarter too
    EXPECT_EQ(batch.draws[0].color, 0x40000040u);
}

TEST(AlborRenderContextChecks, RecordsTheConvexityOfTheFilledShape) {
    // arrange a rectangle and an L, which differ only in their convexity
    FrameBatch rectangle_batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext rectangle_context(rectangle_batch, extent, 1.0f);
    const PathVerb verbs[7] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[6] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 10.0f}, Point{.x = 4.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 4.0f}, Point{.x = 10.0f, .y = 0.0f}};
    FrameBatch path_batch;
    AlborRenderContext path_context(path_batch, extent, 1.0f);
    // act
    rectangle_context.draw_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    path_context.draw_path(std::make_shared<const PathResource>(18u, verbs, points), Transform{}, Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(rectangle_batch.draws.size(), 1u);
    ASSERT_EQ(path_batch.draws.size(), 1u);
    EXPECT_TRUE(rectangle_batch.draws[0].convex);
    EXPECT_FALSE(path_batch.draws[0].convex);
}

TEST(AlborRenderContextChecks, FillsEveryContourBeforeItStrokesAny) {
    // arrange a path of two overlapping squares with a translucent fill and stroke
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const PathVerb verbs[9] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[7] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 5.0f, .y = 5.0f}, Point{.x = 5.0f, .y = 15.0f}, Point{.x = 15.0f, .y = 15.0f}, Point{.x = 15.0f, .y = 5.0f}};
    // act
    context.draw_path(std::make_shared<const PathResource>(19u, verbs, points), Transform{}, Paint{.fill = Color::rgba(1.0f, 0.0f, 0.0f, 0.5f), .stroke = Color::rgba(0.0f, 0.0f, 1.0f, 0.5f), .stroke_width = 1.0f});
    // assert
    ASSERT_EQ(batch.draws.size(), 3u);
    // the two contours fill as one group, so a translucent stroke never lands under a later fill (§6.4)
    EXPECT_EQ(batch.draws[0].coverage, CoverageKind::Plain);
    EXPECT_EQ(batch.draws[1].coverage, CoverageKind::Folded);
    EXPECT_EQ(batch.draws[2].coverage, CoverageKind::Folded);
    // the ranges abut, which a backend replaying them in order depends on
    EXPECT_EQ(batch.draws[1].index_begin, batch.draws[0].index_begin + batch.draws[0].index_count);
    EXPECT_EQ(batch.draws[2].index_begin, batch.draws[1].index_begin + batch.draws[1].index_count);
}

TEST(AlborRenderContextChecks, PacksTheImageTintFromThePaintAlphaAlone) {
    // arrange an image drawn with a default paint, whose fill is opaque black
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[4] = {255, 0, 0, 255};
    // act
    context.draw_image(std::make_shared<const ImageResource>(20u, 1u, 1u, ImageFormat::RGBA8, pixels), Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the sampled texel passes through untinted, which the reference does with a default paint
    EXPECT_EQ(batch.draws[0].color, 0xFFFFFFFFu);
}

TEST(AlborRenderContextChecks, PassesAnImageThroughAPaintThatDrawsNothing) {
    // arrange an image whose paint neither fills nor strokes
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[4] = {255, 0, 0, 255};
    // act
    context.draw_image(std::make_shared<const ImageResource>(21u, 1u, 1u, ImageFormat::RGBA8, pixels), Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(batch.draws[0].color, 0xFFFFFFFFu);
}

TEST(AlborRenderContextChecks, NestTwoLevelsOfState) {
    // arrange
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.save();
    context.set_opacity(0.5f);
    context.save();
    context.set_opacity(0.25f);
    context.restore();
    const float inner = context.opacity();
    context.restore();
    const float outer = context.opacity();
    // assert
    EXPECT_NEAR(inner, 0.5f, 0.0001f);
    EXPECT_NEAR(outer, 1.0f, 0.0001f);
    EXPECT_EQ(context.depth(), 0u);
}

TEST(AlborRenderContextChecks, RestoresTheClipTransformWithTheState) {
    // arrange a clip pushed at half scale, which a restore must recover
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.save();
    context.set_transform(Transform::scaling(2.0f, 2.0f));
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}));
    context.restore();
    context.clip_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{20.0f, 20.0f}));
    context.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{5.0f, 5.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the restored clip maps under the identity transform, which halves the scales
    EXPECT_NEAR(batch.draws[0].scissor.scale_x, 1.0f, 0.0001f);
    EXPECT_NEAR(batch.draws[0].scissor.extent_x, 10.0f, 0.0001f);
}

namespace
{
    // the smallest context a surface can hand out, which the backend never draws through here
    class InertRenderContext final : public RenderContext
    {
    public:
        void save() override {}
        void restore() override {}
        void set_transform(const Transform& transform) override { m_transform = transform; }
        [[nodiscard]] const Transform& transform() const override { return m_transform; }
        void clip_rect(const Rect& rect) override { m_clip = rect; }
        void clip_rounded_rect(const Rect& rect, float) override { m_clip = rect; }
        [[nodiscard]] const Rect& clip() const override { return m_clip; }
        void set_opacity(float opacity) override { m_opacity = opacity; }
        [[nodiscard]] float opacity() const override { return m_opacity; }
        void push_layer(float) override {}
        void pop_layer() override {}
        void draw_rect(const Rect&, const Paint&) override {}
        void draw_rounded_rect(const Rect&, float, const Paint&) override {}
        void draw_polyline(const std::span<const Point>&, const StrokeStyle&) override {}
        void draw_shadow(const Rect&, float, const Shadow&) override {}
        void draw_text(const TextLayout&, Point, const Paint&) override {}
        void draw_line_batch(const std::shared_ptr<const LineBatch>&, const Transform&, const StrokeStyle&) override {}
        void draw_path(const std::shared_ptr<const PathResource>&, const Transform&, const Paint&) override {}
        void draw_picture(const std::shared_ptr<const PictureResource>&, const Transform&) override {}
        void draw_image(const std::shared_ptr<const ImageResource>&, const Rect&, const Paint&) override {}
        void draw_mesh(const std::shared_ptr<const MeshResource>&, const std::shared_ptr<const ImageResource>&, const Paint&) override {}

    private:
        // the transform the context last adopted
        Transform m_transform;

        // the clip the context last adopted
        Rect m_clip;

        // the opacity the context last adopted
        float m_opacity = 1.0f;
    };

    // the smallest surface a backend can be handed, which reports itself unusable
    class UnusableRenderSurface final : public RenderSurface
    {
    public:
        // how many frames the backend began, which stays zero because it refuses stage two
        std::size_t begun = 0;

        [[nodiscard]] bool valid() const override { return false; }

        [[nodiscard]] const WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const WindowMetrics& metrics) override { m_metrics = metrics; }

        RenderContext& begin_frame() override {
            // count the frame, which proves the backend never replays onto an unusable surface
            begun++;
            return m_context;
        }

        void end_frame() override {}

    private:
        // the metrics the surface reports
        WindowMetrics m_metrics = WindowMetrics::from_logical(Size{8.0f, 8.0f}, 1.0f);

        // the context the surface hands out
        InertRenderContext m_context;
    };
} // namespace

TEST(AlborRendererBackendChecks, RefusesToResizeAnUnusableSurface) {
    // arrange
    albor::render::AlborRendererBackend backend;
    UnusableRenderSurface surface;
    const WindowMetrics resized = WindowMetrics::from_logical(Size{16.0f, 16.0f}, 1.0f);
    // act
    backend.resize_surface(surface, resized);
    // assert
    EXPECT_NE(surface.metrics(), resized);
}

TEST(AlborRendererBackendChecks, RefusesToExecuteOntoAnUnusableSurface) {
    // arrange
    albor::render::AlborRendererBackend backend;
    UnusableRenderSurface surface;
    const FrameScene scene(surface.metrics(), Color::rgb(1.0f, 0.0f, 0.0f));
    // act
    backend.execute_frame(surface, scene);
    // assert
    EXPECT_EQ(surface.begun, 0u);
}

TEST(AlborRendererBackendFactoryChecks, InstallsTheInRepoBackend) {
    // arrange
    set_renderer_backend_factory(nullptr);
    albor::render::install_albor_renderer_backend();
    // act
    const std::unique_ptr<RendererBackend> backend = create_renderer_backend();
    // assert
    ASSERT_NE(backend, nullptr);
    // the shared factory returns to empty, so no later suite inherits this backend (§6.2)
    set_renderer_backend_factory(nullptr);
}

TEST(AlborRenderContextChecks, KeepsTheInnerRadiusWhenAnOuterRoundedClipContainsIt) {
    // arrange a small rounded clip, which a larger rounded clip then contains
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rounded_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}), 4.0f);
    context.clip_rounded_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}), 30.0f);
    // assert
    EXPECT_NEAR(context.scissor().radius, 4.0f, 0.0001f);
    EXPECT_EQ(context.clip(), Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 20.0f}));
}

TEST(AlborRenderContextChecks, FallsBackToTheRectangleForOverlappingRoundedClips) {
    // arrange two rounded clips that cross without containing each other
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rounded_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{60.0f, 60.0f}), 10.0f);
    context.clip_rounded_rect(Rect::from_origin_size(Point{30.0f, 30.0f}, Size{60.0f, 60.0f}), 10.0f);
    // assert
    EXPECT_NEAR(context.scissor().radius, 0.0f, 0.0001f);
    EXPECT_EQ(context.clip(), Rect::from_origin_size(Point{30.0f, 30.0f}, Size{30.0f, 30.0f}));
}

TEST(AlborRenderContextChecks, ClampsTheRoundedClipRadiusToTheShorterSide) {
    // arrange a rounded clip whose radius exceeds half the shorter side
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    // act
    context.clip_rounded_rect(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{20.0f, 8.0f}), 40.0f);
    // assert
    EXPECT_NEAR(context.scissor().radius, 4.0f, 0.0001f);
}

TEST(AlborRenderContextChecks, ReplaysARoundedClipTheRecorderStamped) {
    // arrange a scene whose command carries a rounded clip, which the replay must round
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    std::vector<DrawCommand> commands;
    DrawCommand command = DrawCommand::rectangle(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f}), Paint{.fill = Color::rgb(1.0f, 0.0f, 0.0f)});
    command.set_clip(Rect::from_origin_size(Point{10.0f, 10.0f}, Size{40.0f, 40.0f}));
    command.set_clip_radius(12.0f);
    commands.push_back(command);
    // act
    replay_commands(commands, context, extent);
    // assert
    ASSERT_EQ(batch.draws.size(), 1u);
    // the scissor carries the radius the recorder stamped, which the shader rounds the corners by
    EXPECT_NEAR(batch.draws[0].scissor.radius, 12.0f, 0.0001f);
    EXPECT_TRUE(batch.draws[0].scissor.enabled);
}

TEST(ScreenshotBandChecks, CountsEveryPixelPastTheTolerance) {
    // arrange two reads that differ in one channel of two pixels
    Screenshot expected;
    expected.width = 2;
    expected.height = 2;
    expected.pixels = {10, 10, 10, 10, 20, 20, 20, 20, 30, 30, 30, 30, 40, 40, 40, 40};
    Screenshot actual = expected;
    actual.pixels[4] = 60;
    actual.pixels[12] = 62;
    // act
    const std::size_t count = expected.band_count(actual, 8);
    // assert
    EXPECT_EQ(count, 2u);
    EXPECT_EQ(expected.band_count(actual, 40), 0u);
}

TEST(ScreenshotBandChecks, CountsEveryPixelWhenTheExtentsDiffer) {
    // arrange two reads of different sizes, which share no pixel to compare
    Screenshot expected;
    expected.width = 2;
    expected.height = 1;
    expected.pixels = {0, 0, 0, 255, 0, 0, 0, 255};
    Screenshot actual;
    actual.width = 1;
    actual.height = 1;
    actual.pixels = {0, 0, 0, 255};
    // act
    const std::size_t count = expected.band_count(actual, 0);
    // assert
    EXPECT_EQ(count, 2u);
}

TEST(ExpandFillChecks, KeepsAConcaveNotchOutOfTheRingTriangles) {
    // arrange a U shaped contour, whose gap a fan would cover
    const PathVerb verbs[9] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 34.0f, .y = 8.0f}, Point{.x = 34.0f, .y = 34.0f}, Point{.x = 26.0f, .y = 34.0f}, Point{.x = 26.0f, .y = 16.0f}, Point{.x = 16.0f, .y = 16.0f}, Point{.x = 16.0f, .y = 34.0f}, Point{.x = 8.0f, .y = 34.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contours[0]);
    // assert
    ASSERT_GT(range.index_count, 0u);
    EXPECT_FALSE(contours[0].convex);
    // the ring carries n minus two triangles, which the fragment sees before the fringe
    const std::size_t ring_triangles = contours[0].points.size() - 2u;
    ASSERT_GE(batch.indices.size(), ring_triangles * 3u);
    // no ring triangle covers the gap between the arms, which a fan from the first corner would
    const Point gap{.x = 21.0f, .y = 26.0f};
    for (std::size_t triangle = 0; triangle < ring_triangles; triangle++) {
        // the three corners of the triangle, which the ring indices name
        const BatchVertex& a = batch.vertices[batch.indices[triangle * 3u]];
        const BatchVertex& b = batch.vertices[batch.indices[triangle * 3u + 1u]];
        const BatchVertex& c = batch.vertices[batch.indices[triangle * 3u + 2u]];
        // the cross products decide whether the gap sits inside the triangle
        const float ab = (b.x - a.x) * (gap.y - a.y) - (b.y - a.y) * (gap.x - a.x);
        const float bc = (c.x - b.x) * (gap.y - b.y) - (c.y - b.y) * (gap.x - b.x);
        const float ca = (a.x - c.x) * (gap.y - c.y) - (a.y - c.y) * (gap.x - c.x);
        // a triangle that encloses the gap is the defect this test exists for
        const bool encloses = (ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f);
        EXPECT_FALSE(encloses);
    }
}

TEST(ExpandFillChecks, TriangulatesAConcaveRingAcrossItsWholeArea) {
    // arrange an L shaped contour, whose area the triangulation must cover exactly
    const PathVerb verbs[7] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[6] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 10.0f, .y = 20.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 10.0f}, Point{.x = 20.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill(batch, contours[0]);
    // assert
    ASSERT_GT(range.index_count, 0u);
    EXPECT_FALSE(contours[0].convex);
    // the ring triangles sum to the inset area, which a fan of a concave ring would over count
    const std::size_t ring_triangles = contours[0].points.size() - 2u;
    float area = 0.0f;
    for (std::size_t triangle = 0; triangle < ring_triangles; triangle++) {
        // the three corners of the triangle, which the signed area reads
        const BatchVertex& a = batch.vertices[batch.indices[triangle * 3u]];
        const BatchVertex& b = batch.vertices[batch.indices[triangle * 3u + 1u]];
        const BatchVertex& c = batch.vertices[batch.indices[triangle * 3u + 2u]];
        // the cross of the two edges is twice the triangle area
        area += std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) * 0.5f;
    }
    // the L spans three hundred square points, less the half unit inset on the boundary
    EXPECT_GT(area, 250.0f);
    EXPECT_LT(area, 300.0f);
}

TEST(SweepFillChecks, CoversASquareBetweenItsTwoRows) {
    // arrange a square ring, whose horizontal edges span no slab
    FillRing square;
    square.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    const std::vector<FillRing> rings = {square};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    ASSERT_EQ(trapezoids.size(), 1u);
    EXPECT_FLOAT_EQ(trapezoids[0].top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].bottom, 10.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].left_top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].left_bottom, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_top, 10.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_bottom, 10.0f);
}

TEST(SweepFillChecks, CutsTheHoleOfARing) {
    // arrange a square ring with a square hole, which the opposite winding must leave unpainted
    FillRing outer;
    outer.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    FillRing hole;
    hole.points = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 8.0f}};
    hole.reversed = true;
    const std::vector<FillRing> rings = {outer, hole};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    ASSERT_EQ(trapezoids.size(), 4u);
    // the middle slab carries two trapezoids, which the hole splits that row with
    EXPECT_FLOAT_EQ(trapezoids[1].top, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].bottom, 12.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].left_top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].left_top, 12.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].right_top, 20.0f);
}

TEST(SweepFillChecks, KeepsTheOverlapOfTwoSameWoundRings) {
    // arrange two overlapping rings of one winding, whose overlap the non zero rule fills
    FillRing left;
    left.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 0.0f}};
    FillRing right;
    right.points = {Point{.x = 6.0f, .y = 0.0f}, Point{.x = 6.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    const std::vector<FillRing> rings = {left, right};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert the two rings cover one union, which a hole in the middle would leave open
    ASSERT_EQ(trapezoids.size(), 3u);
    // the spans abut, which is what makes the overlap painted once
    EXPECT_FLOAT_EQ(trapezoids[0].left_top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_top, 6.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].left_top, 6.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 14.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].left_top, 14.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].right_top, 20.0f);
}

TEST(SweepFillChecks, CutsTheOverlapOfTwoSameWoundRingsUnderEvenOdd) {
    // arrange two overlapping rings of one winding, whose overlap the even odd rule leaves open
    FillRing left;
    left.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 0.0f}};
    FillRing right;
    right.points = {Point{.x = 6.0f, .y = 0.0f}, Point{.x = 6.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    const std::vector<FillRing> rings = {left, right};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings, FillRule::EvenOdd);
    // assert the two exclusive spans stay painted and the overlap between them is cut
    ASSERT_EQ(trapezoids.size(), 2u);
    EXPECT_FLOAT_EQ(trapezoids[0].left_top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_top, 6.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].left_top, 14.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 20.0f);
}

TEST(SweepFillChecks, CutsASameWoundHoleUnderEvenOdd) {
    // arrange a square ring with a concentric ring wound the same way, which only the even odd rule leaves open
    FillRing outer;
    outer.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    FillRing inner;
    inner.points = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 8.0f}};
    const std::vector<FillRing> rings = {outer, inner};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings, FillRule::EvenOdd);
    // assert the middle slab carries two trapezoids, which the nested ring cuts that row with
    ASSERT_EQ(trapezoids.size(), 4u);
    EXPECT_FLOAT_EQ(trapezoids[1].top, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].bottom, 12.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].left_top, 0.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].left_top, 12.0f);
    EXPECT_FLOAT_EQ(trapezoids[2].right_top, 20.0f);
}

TEST(SweepFillChecks, FillsASelfIntersectingRingOnBothSidesOfTheMeeting) {
    // arrange a bow tie, whose edges meet in the middle of the only slab
    FillRing bowtie;
    bowtie.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}};
    const std::vector<FillRing> rings = {bowtie};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert the two triangles cover fifty square points, which a slab left unsplit would double
    float area = 0.0f;
    for (const FillTrapezoid& trapezoid : trapezoids) {
        const float height = trapezoid.bottom - trapezoid.top;
        const float upper = (trapezoid.right_top - trapezoid.left_top + trapezoid.right_bottom - trapezoid.left_bottom) * 0.5f;
        area += upper * height;
    }
    EXPECT_NEAR(area, 50.0f, 0.5f);
}

TEST(SweepFillChecks, InterpolatesASlopedEdgeAcrossTheSlab) {
    // arrange a triangle, whose two sloped edges leave one row narrower than the other
    FillRing triangle;
    triangle.points = {Point{.x = 8.0f, .y = 30.0f}, Point{.x = 20.0f, .y = 8.0f}, Point{.x = 32.0f, .y = 30.0f}};
    const std::vector<FillRing> rings = {triangle};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    ASSERT_EQ(trapezoids.size(), 1u);
    EXPECT_FLOAT_EQ(trapezoids[0].top, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].bottom, 30.0f);
    // the apex collapses the top edge of the trapezoid onto one point
    EXPECT_FLOAT_EQ(trapezoids[0].left_top, 20.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_top, 20.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].left_bottom, 8.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_bottom, 32.0f);
}

TEST(SweepFillChecks, SkipsAnEdgeThatLeavesTheSlab) {
    // arrange an arrow, whose sloped edges each span one slab only
    FillRing arrow;
    arrow.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 5.0f, .y = 5.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 10.0f}};
    const std::vector<FillRing> rings = {arrow};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    ASSERT_EQ(trapezoids.size(), 2u);
    EXPECT_FLOAT_EQ(trapezoids[0].right_top, 10.0f);
    EXPECT_FLOAT_EQ(trapezoids[0].right_bottom, 5.0f);
    // the upper slab meets the other sloped edge, which the lower half of the first one does not reach
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 5.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_bottom, 10.0f);
}

TEST(SweepFillChecks, DropsAZeroWidthPair) {
    // arrange two rings that share the left edge, whose first pair covers no width
    FillRing outer;
    outer.points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    FillRing touching;
    touching.points = {Point{.x = 0.0f, .y = 8.0f}, Point{.x = 0.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 12.0f}, Point{.x = 12.0f, .y = 8.0f}};
    touching.reversed = true;
    const std::vector<FillRing> rings = {outer, touching};
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    ASSERT_EQ(trapezoids.size(), 3u);
    // the shared edge cancels, which leaves the span beside it alone on that row
    EXPECT_FLOAT_EQ(trapezoids[1].left_top, 12.0f);
    EXPECT_FLOAT_EQ(trapezoids[1].right_top, 20.0f);
}

TEST(SweepFillChecks, SweepsNoRowWithoutARing) {
    // arrange no ring at all, which spans no row
    const std::vector<FillRing> rings;
    // act
    const std::vector<FillTrapezoid> trapezoids = sweep_fill(rings);
    // assert
    EXPECT_TRUE(trapezoids.empty());
}

TEST(ExpandFillGroupChecks, RefusesAGroupWithoutAContour) {
    // arrange a group of no contour
    FrameBatch batch;
    std::vector<Contour> contours;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    EXPECT_EQ(range.index_count, 0u);
    EXPECT_TRUE(batch.vertices.empty());
}

TEST(ExpandFillGroupChecks, FillsASingleConvexContourThroughTheSweep) {
    // arrange one square contour, which the group fills without a single contour shortcut
    const PathVerb verbs[5] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the square centre lies inside a fill triangle, which the sweep must still cover
    const Point centre{.x = 5.0f, .y = 5.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the batch indices name
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the centre sits inside
        const float ab = (b.x - a.x) * (centre.y - a.y) - (b.y - a.y) * (centre.x - a.x);
        const float bc = (c.x - b.x) * (centre.y - b.y) - (c.y - b.y) * (centre.x - b.x);
        const float ca = (a.x - c.x) * (centre.y - c.y) - (a.y - c.y) * (centre.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_TRUE(covered);
}

TEST(ExpandFillGroupChecks, CutsTheCounterOfASelfOverlappingContour) {
    // arrange one contour whose bar is crossed by its own stroke, which leaves the pocket below the bar at winding zero
    const PathVerb verbs[17] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[16] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 22.0f, .y = 2.0f}, Point{.x = 22.0f, .y = 22.0f}, Point{.x = 2.0f, .y = 22.0f}, Point{.x = 2.0f, .y = 12.0f}, Point{.x = 18.0f, .y = 12.0f}, Point{.x = 18.0f, .y = 8.0f}, Point{.x = 2.0f, .y = 8.0f}, Point{.x = 2.0f, .y = 6.0f}, Point{.x = 4.0f, .y = 6.0f}, Point{.x = 4.0f, .y = 16.0f}, Point{.x = 20.0f, .y = 16.0f}, Point{.x = 20.0f, .y = 5.0f}, Point{.x = 6.0f, .y = 5.0f}, Point{.x = 6.0f, .y = 10.0f}, Point{.x = 2.0f, .y = 10.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    // the normalization reverses the ring, which the winding signs below depend on
    EXPECT_TRUE(contours[0].reversed);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the pocket lies outside every fill triangle, which a simple ring triangulation paints
    const Point pocket{.x = 12.0f, .y = 13.0f};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the batch indices name
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the pocket sits inside
        const float ab = (b.x - a.x) * (pocket.y - a.y) - (b.y - a.y) * (pocket.x - a.x);
        const float bc = (c.x - b.x) * (pocket.y - b.y) - (c.y - b.y) * (pocket.x - b.x);
        const float ca = (a.x - c.x) * (pocket.y - c.y) - (a.y - c.y) * (pocket.x - c.x);
        // a triangle that encloses the pocket is the defect this test exists for
        EXPECT_FALSE((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f));
    }
    // a point inside the bar fills, which the winding keeps painted off the slab rows
    const Point bar{.x = 10.0f, .y = 11.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the bar point is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the bar point sits inside
        const float ab = (b.x - a.x) * (bar.y - a.y) - (b.y - a.y) * (bar.x - a.x);
        const float bc = (c.x - b.x) * (bar.y - b.y) - (c.y - b.y) * (bar.x - b.x);
        const float ca = (a.x - c.x) * (bar.y - c.y) - (a.y - c.y) * (bar.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_TRUE(covered);
}

TEST(ExpandFillGroupChecks, CutsTheCounterOfASelfOverlappingContourUnderEvenOdd) {
    // arrange the same crossed contour, whose even odd winding leaves the pocket bare as well
    const PathVerb verbs[17] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[16] = {Point{.x = 2.0f, .y = 2.0f}, Point{.x = 22.0f, .y = 2.0f}, Point{.x = 22.0f, .y = 22.0f}, Point{.x = 2.0f, .y = 22.0f}, Point{.x = 2.0f, .y = 12.0f}, Point{.x = 18.0f, .y = 12.0f}, Point{.x = 18.0f, .y = 8.0f}, Point{.x = 2.0f, .y = 8.0f}, Point{.x = 2.0f, .y = 6.0f}, Point{.x = 4.0f, .y = 6.0f}, Point{.x = 4.0f, .y = 16.0f}, Point{.x = 20.0f, .y = 16.0f}, Point{.x = 20.0f, .y = 5.0f}, Point{.x = 6.0f, .y = 5.0f}, Point{.x = 6.0f, .y = 10.0f}, Point{.x = 2.0f, .y = 10.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours, FillRule::EvenOdd);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the pocket and the bar answer the rule, which one pass over the triangles reads
    const Point probes[2] = {Point{.x = 12.0f, .y = 14.0f}, Point{.x = 10.0f, .y = 11.0f}};
    bool covered[2] = {false, false};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which both probes are tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        for (int probe = 0; probe < 2; probe++) {
            // the three edge crosses decide whether this probe sits inside
            const float ab = (b.x - a.x) * (probes[probe].y - a.y) - (b.y - a.y) * (probes[probe].x - a.x);
            const float bc = (c.x - b.x) * (probes[probe].y - b.y) - (c.y - b.y) * (probes[probe].x - b.x);
            const float ca = (a.x - c.x) * (probes[probe].y - c.y) - (a.y - c.y) * (probes[probe].x - c.x);
            if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
                covered[probe] = true;
        }
    }
    // the pocket stays bare, which a simple ring triangulation paints
    EXPECT_FALSE(covered[0]);
    // the bar fills, because its crossing count is odd under either rule
    EXPECT_TRUE(covered[1]);
}

TEST(ExpandFillGroupChecks, FillsAStarWhoseCentreWindsTwice) {
    // arrange a pentagram, whose centre winds twice and whose five valleys wind zero
    const PathVerb verbs[6] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[5] = {Point{.x = 20.0f, .y = 2.0f}, Point{.x = 30.58f, .y = 34.56f}, Point{.x = 2.88f, .y = 14.44f}, Point{.x = 37.12f, .y = 14.44f}, Point{.x = 9.42f, .y = 34.56f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the centre, one tip and one valley tell a winding fill apart from a fan, which one pass reads
    const Point probes[3] = {Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 6.0f}, Point{.x = 11.0f, .y = 13.0f}};
    bool covered[3] = {false, false, false};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which all three probes are tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        for (int probe = 0; probe < 3; probe++) {
            // the three edge crosses decide whether this probe sits inside
            const float ab = (b.x - a.x) * (probes[probe].y - a.y) - (b.y - a.y) * (probes[probe].x - a.x);
            const float bc = (c.x - b.x) * (probes[probe].y - b.y) - (c.y - b.y) * (probes[probe].x - b.x);
            const float ca = (a.x - c.x) * (probes[probe].y - c.y) - (a.y - c.y) * (probes[probe].x - c.x);
            if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
                covered[probe] = true;
        }
    }
    // the centre fills, because a non zero rule reads a winding of two as filled
    EXPECT_TRUE(covered[0]);
    // the tip fills, because the star runs through it
    EXPECT_TRUE(covered[1]);
    // the valley stays bare, which a fan from the first tip would paint
    EXPECT_FALSE(covered[2]);
}

TEST(ExpandFillGroupChecks, CutsTheHoleOfANestedContour) {
    // arrange a square path with a square hole, which one group fill must cut
    const PathVerb verbs[10] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 8.0f}, Point{.x = 16.0f, .y = 16.0f}, Point{.x = 24.0f, .y = 16.0f}, Point{.x = 24.0f, .y = 24.0f}, Point{.x = 16.0f, .y = 24.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 2u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the hole centre lies outside every fill triangle, which a per contour fill would paint
    const Point hole{.x = 20.0f, .y = 20.0f};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the batch indices name
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the hole centre sits inside
        const float ab = (b.x - a.x) * (hole.y - a.y) - (b.y - a.y) * (hole.x - a.x);
        const float bc = (c.x - b.x) * (hole.y - b.y) - (c.y - b.y) * (hole.x - b.x);
        const float ca = (a.x - c.x) * (hole.y - c.y) - (a.y - c.y) * (hole.x - c.x);
        // a triangle that encloses the centre is the defect this test exists for
        EXPECT_FALSE((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f));
    }
    // a point between the two rings fills, which the sweep still covers
    const Point band{.x = 12.0f, .y = 20.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the band point is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the band point sits inside
        const float ab = (b.x - a.x) * (band.y - a.y) - (b.y - a.y) * (band.x - a.x);
        const float bc = (c.x - b.x) * (band.y - b.y) - (c.y - b.y) * (band.x - b.x);
        const float ca = (a.x - c.x) * (band.y - c.y) - (a.y - c.y) * (band.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_TRUE(covered);
}

TEST(ExpandFillGroupChecks, CutsASameWoundHoleUnderEvenOdd) {
    // arrange a square path with a square of the same winding, which the even odd rule must still cut
    const PathVerb verbs[10] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 8.0f}, Point{.x = 16.0f, .y = 16.0f}, Point{.x = 16.0f, .y = 24.0f}, Point{.x = 24.0f, .y = 24.0f}, Point{.x = 24.0f, .y = 16.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 2u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours, FillRule::EvenOdd);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the hole centre lies outside every fill triangle, which a non zero fill of this winding would paint
    const Point hole{.x = 20.0f, .y = 20.0f};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the batch indices name
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the hole centre sits inside
        const float ab = (b.x - a.x) * (hole.y - a.y) - (b.y - a.y) * (hole.x - a.x);
        const float bc = (c.x - b.x) * (hole.y - b.y) - (c.y - b.y) * (hole.x - b.x);
        const float ca = (a.x - c.x) * (hole.y - c.y) - (a.y - c.y) * (hole.x - c.x);
        // a triangle that encloses the centre is the defect this test exists for
        EXPECT_FALSE((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f));
    }
}

TEST(ExpandFillGroupChecks, FillsASingleContourThroughTheSweepUnderEvenOdd) {
    // arrange one square contour, which the even odd rule fills through the same winding sweep
    const PathVerb verbs[5] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[4] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours, FillRule::EvenOdd);
    // assert the square centre sits inside one of the sweep triangles
    ASSERT_GT(range.index_count, 0u);
    const Point centre{.x = 5.0f, .y = 5.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the centre is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the centre sits inside
        const float ab = (b.x - a.x) * (centre.y - a.y) - (b.y - a.y) * (centre.x - a.x);
        const float bc = (c.x - b.x) * (centre.y - b.y) - (c.y - b.y) * (centre.x - b.x);
        const float ca = (a.x - c.x) * (centre.y - c.y) - (a.y - c.y) * (centre.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_TRUE(covered);
}

TEST(ExpandFillGroupChecks, RampsTheFringeOfAHoleTowardsTheCut) {
    // arrange the same ring, whose hole fringe must fade into the hole rather than out of it
    const PathVerb verbs[10] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 8.0f, .y = 8.0f}, Point{.x = 8.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 32.0f}, Point{.x = 32.0f, .y = 8.0f}, Point{.x = 16.0f, .y = 16.0f}, Point{.x = 24.0f, .y = 16.0f}, Point{.x = 24.0f, .y = 24.0f}, Point{.x = 16.0f, .y = 24.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    bool ring_filled = false;
    bool mirror_bare = false;
    for (const BatchVertex& vertex : batch.vertices) {
        // a vertex a half pixel outside the hole corner is the ring side of the hole fringe
        if (vertex.lateral == 1.0f && vertex.x > 15.0f && vertex.x < 16.0f && vertex.y > 15.0f && vertex.y < 16.0f)
            ring_filled = true;
        // a vertex a half pixel inside the hole corner is the bare side of it
        if (vertex.lateral == 0.0f && vertex.x > 16.0f && vertex.x < 17.0f && vertex.y > 16.0f && vertex.y < 17.0f)
            mirror_bare = true;
    }
    EXPECT_TRUE(ring_filled);
    EXPECT_TRUE(mirror_bare);
}

TEST(ExpandFillGroupChecks, FillsAnIslandInsideAHole) {
    // arrange a ring inside a hole, whose even nesting depth fills it again
    const PathVerb verbs[15] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[12] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 30.0f}, Point{.x = 30.0f, .y = 30.0f}, Point{.x = 30.0f, .y = 0.0f}, Point{.x = 5.0f, .y = 5.0f}, Point{.x = 25.0f, .y = 5.0f}, Point{.x = 25.0f, .y = 25.0f}, Point{.x = 5.0f, .y = 25.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 10.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 3u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the points of the three depths, which the nesting parity decides
    const Point outer_band{.x = 2.0f, .y = 15.0f};
    const Point hole_band{.x = 7.0f, .y = 15.0f};
    const Point island{.x = 15.0f, .y = 15.0f};
    bool covers_outer = false;
    bool covers_hole = false;
    bool covers_island = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the three probes are tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the edge crosses are read once per probe, which shares the triangle
        for (int probe = 0; probe < 3; probe++) {
            // the probe this pass tests, which the depth decides the coverage of
            const Point& point = probe == 0 ? outer_band : (probe == 1 ? hole_band : island);
            // the three edge crosses decide whether the probe sits inside
            const float ab = (b.x - a.x) * (point.y - a.y) - (b.y - a.y) * (point.x - a.x);
            const float bc = (c.x - b.x) * (point.y - b.y) - (c.y - b.y) * (point.x - b.x);
            const float ca = (a.x - c.x) * (point.y - c.y) - (a.y - c.y) * (point.x - c.x);
            // a triangle that encloses the probe is the coverage it reports
            if (!((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f)))
                continue;
            if (probe == 0)
                covers_outer = true;
            if (probe == 1)
                covers_hole = true;
            if (probe == 2)
                covers_island = true;
        }
    }
    EXPECT_TRUE(covers_outer);
    EXPECT_FALSE(covers_hole);
    EXPECT_TRUE(covers_island);
}

TEST(ExpandFillGroupChecks, SkipsAContourWithoutARing) {
    // arrange a square beside an open two point contour, which spans no area
    const PathVerb verbs[7] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo};
    const Point points[6] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 50.0f, .y = 50.0f}, Point{.x = 60.0f, .y = 60.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 2u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert
    ASSERT_GT(range.index_count, 0u);
    // the open contour contributes no geometry, which a swept two point ring would emit
    for (const BatchVertex& vertex : batch.vertices)
        EXPECT_LT(vertex.x, 40.0f);
}

TEST(DrawTextChecks, SkipsALineWithoutATypeface) {
    // arrange a run whose one line carries no typeface, which no platform can hand an outline for
    ShapedRun::Line line;
    line.glyphs.push_back(ShapedGlyph{.id = 1u, .position = Point{.x = 0.0f, .y = 0.0f}, .cluster = 0u});
    TextLayout layout;
    layout.run = ShapedRun::make({line}, 16.0f);
    ASSERT_FALSE(layout.empty());
    FrameBatch batch;
    AlborRenderContext context(batch, Rect::from_origin_size(Point{0.0f, 0.0f}, Size{40.0f, 40.0f}), 1.0f);
    // act
    context.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, Paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}

TEST(ExpandFillGroupChecks, PaintsTheOverlapOfTwoSameWoundContours) {
    // arrange a path of two overlapping squares of one winding, whose overlap the reference fills
    const PathVerb verbs[10] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[8] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 20.0f}, Point{.x = 14.0f, .y = 0.0f}, Point{.x = 6.0f, .y = 0.0f}, Point{.x = 6.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 2u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert the overlap fills, which a fill rule that cuts every second ring would leave open
    ASSERT_GT(range.index_count, 0u);
    const Point overlap{.x = 10.0f, .y = 10.0f};
    bool covered = false;
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the overlap point is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the overlap sits inside
        const float ab = (b.x - a.x) * (overlap.y - a.y) - (b.y - a.y) * (overlap.x - a.x);
        const float bc = (c.x - b.x) * (overlap.y - b.y) - (c.y - b.y) * (overlap.x - b.x);
        const float ca = (a.x - c.x) * (overlap.y - c.y) - (a.y - c.y) * (overlap.x - c.x);
        if ((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f))
            covered = true;
    }
    EXPECT_TRUE(covered);
}

TEST(ExpandFillGroupChecks, ClampsTheRingOfANeedleCorner) {
    // arrange a square beside a needle sliver, whose tip would spike the ring past the miter limit
    const PathVerb verbs[9] = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close};
    const Point points[7] = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 0.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 20.0f}, Point{.x = 20.0f, .y = 0.0f}, Point{.x = 30.0f, .y = 10.0f}, Point{.x = 70.0f, .y = 11.0f}, Point{.x = 30.0f, .y = 12.0f}};
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 2u);
    FrameBatch batch;
    // act
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert the needle tip was emitted at all, which is what the ring below measures
    ASSERT_GT(range.index_count, 0u);
    // assert the ring of the needle tip stays inside the miter limit, which an unclamped normal exceeds
    float nearest = 1000.0f;
    for (const BatchVertex& vertex : batch.vertices)
        nearest = std::min(nearest, std::hypot(vertex.x - 70.0f, vertex.y - 11.0f));
    EXPECT_LT(nearest, FILL_MITER_LIMIT * FRINGE + 0.01f);
}

namespace
{
    // the font double whose one glyph is a square with a counter, which a mesh check draws (§6.4)
    class SquareFontFace final : public FontFace
    {
    public:
        // the identity every mesh check keys the glyph under (§15, AD-34)
        [[nodiscard]] std::uint64_t hash() const override { return 0x5eedu; }

        // the double carries no bytes, because the outline below is all a check reads (§9.1)
        [[nodiscard]] std::span<const std::uint8_t> bytes() const override { return {}; }

        // the one glyph is an outer square and a counter wound the other way, which the group fill cuts open (§6.4)
        [[nodiscard]] GlyphOutlineData outline(std::uint32_t, float) const override {
            // every walk is counted, so a check can prove the mesh answered instead of the face (§6.4)
            m_outlines++;
            // the outer ring runs one way and the counter runs the other, which the nonzero rule cuts open (§6.4)
            return GlyphOutlineData{
                .verbs = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close, PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close},
                .points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 10.0f}, Point{.x = 3.0f, .y = 3.0f}, Point{.x = 3.0f, .y = 7.0f}, Point{.x = 7.0f, .y = 7.0f}, Point{.x = 7.0f, .y = 3.0f}},
            };
        }

        // how often the face was asked for the outline, which a mesh check asserts on (§6.4)
        [[nodiscard]] std::size_t outline_calls() const { return m_outlines; }

    private:
        // the walks a check counts, which a mutable field lets the const outline report (§6.4)
        mutable std::size_t m_outlines = 0;
    };
} // namespace

TEST(DrawTextChecks, ReplaysATranslatedGlyphFromItsMesh) {
    // arrange a run whose one glyph the square face outlines, and the per frame expansion it must match
    const std::shared_ptr<SquareFontFace> face = std::make_shared<SquareFontFace>();
    const FontHandle handle = FontHandle::from_face(face);
    ShapedRun::Line line;
    line.font = handle;
    line.glyphs.push_back(ShapedGlyph{.id = 1u, .position = Point{.x = 0.0f, .y = 0.0f}, .cluster = 0u});
    TextLayout layout;
    layout.run = ShapedRun::make({line}, 16.0f, handle.font_hash());
    ASSERT_FALSE(layout.empty());
    const Rect extent = Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, Size{40.0f, 40.0f});
    const Paint paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)};
    FrameBatch direct_batch;
    AlborRenderContext direct(direct_batch, extent, 1.0f);
    direct.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, paint);
    ASSERT_FALSE(direct_batch.draws.empty());
    // act the first cached frame expands the glyph into a mesh at the origin (§6.4, AD-06)
    GlyphPathCache paths;
    GlyphMeshCache meshes;
    FrameBatch first_batch;
    AlborRenderContext first(first_batch, extent, 1.0f, &paths, &meshes);
    first.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, paint);
    // assert the mesh expansion carries exactly what the per frame expansion carried, so the cache changes no pixel (§6.4)
    EXPECT_EQ(meshes.count(), 1u);
    ASSERT_EQ(first_batch.vertices.size(), direct_batch.vertices.size());
    ASSERT_EQ(first_batch.indices, direct_batch.indices);
    for (std::size_t index = 0; index < first_batch.vertices.size(); index++) {
        EXPECT_FLOAT_EQ(first_batch.vertices[index].x, direct_batch.vertices[index].x);
        EXPECT_FLOAT_EQ(first_batch.vertices[index].y, direct_batch.vertices[index].y);
        EXPECT_FLOAT_EQ(first_batch.vertices[index].lateral, direct_batch.vertices[index].lateral);
        EXPECT_FLOAT_EQ(first_batch.vertices[index].longitudinal, direct_batch.vertices[index].longitudinal);
    }
    // act a later frame draws the same glyph at another origin through a fresh path cache (§6.4)
    GlyphPathCache other_paths;
    FrameBatch second_batch;
    AlborRenderContext second(second_batch, extent, 1.0f, &other_paths, &meshes);
    second.draw_text(layout, Point{.x = 5.0f, .y = 7.0f}, paint);
    // assert the mesh answered, so the face was walked by the direct and first cached frames only (§6.4)
    EXPECT_EQ(face->outline_calls(), 2u);
    EXPECT_EQ(other_paths.count(), 0u);
    // assert the replay is the same mesh shifted onto the new origin, which a translation alone places (AD-27)
    ASSERT_EQ(second_batch.vertices.size(), first_batch.vertices.size());
    for (std::size_t index = 0; index < second_batch.vertices.size(); index++) {
        EXPECT_FLOAT_EQ(second_batch.vertices[index].x, first_batch.vertices[index].x + 5.0f);
        EXPECT_FLOAT_EQ(second_batch.vertices[index].y, first_batch.vertices[index].y + 7.0f);
        EXPECT_FLOAT_EQ(second_batch.vertices[index].lateral, first_batch.vertices[index].lateral);
        EXPECT_FLOAT_EQ(second_batch.vertices[index].longitudinal, first_batch.vertices[index].longitudinal);
    }
    EXPECT_EQ(second_batch.indices, first_batch.indices);
}

TEST(DrawTextChecks, BasesTheGlyphIndicesAtTheVertexItsMeshStartsAt) {
    // arrange a frame that already carries a rectangle before the glyph (§6.3)
    const std::shared_ptr<SquareFontFace> face = std::make_shared<SquareFontFace>();
    const FontHandle handle = FontHandle::from_face(face);
    ShapedRun::Line line;
    line.font = handle;
    line.glyphs.push_back(ShapedGlyph{.id = 1u, .position = Point{.x = 0.0f, .y = 0.0f}, .cluster = 0u});
    TextLayout layout;
    layout.run = ShapedRun::make({line}, 16.0f, handle.font_hash());
    const Rect extent = Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, Size{40.0f, 40.0f});
    const Paint paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)};
    GlyphPathCache paths;
    GlyphMeshCache meshes;
    FrameBatch batch;
    AlborRenderContext context(batch, extent, 1.0f, &paths, &meshes);
    context.draw_rect(Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, Size{4.0f, 4.0f}), paint);
    const std::uint32_t vertex_begin = static_cast<std::uint32_t>(batch.vertices.size());
    // act
    context.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, paint);
    // assert the text is the draw after the rectangle, and its vertices start where the rectangle left off (§6.3)
    ASSERT_EQ(batch.draws.size(), 2u);
    EXPECT_EQ(batch.draws[1].base_vertex, vertex_begin);
    EXPECT_GT(batch.draws[1].index_count, 0u);
    // assert the indices it carries are the mesh's own, which a batch base vertex shifts onto the glyph (§6.4, AD-06)
    const std::uint32_t mesh_vertices = static_cast<std::uint32_t>(batch.vertices.size()) - vertex_begin;
    for (std::uint32_t index = batch.draws[1].index_begin; index < batch.draws[1].index_begin + batch.draws[1].index_count; index++)
        EXPECT_LT(batch.indices[index], mesh_vertices);
}

TEST(DrawTextChecks, FallsBackToAPerFrameExpansionUnderAScale) {
    // arrange a scene transform that scales, which a cached mesh cannot replay by translation alone (AD-27)
    const std::shared_ptr<SquareFontFace> face = std::make_shared<SquareFontFace>();
    const FontHandle handle = FontHandle::from_face(face);
    ShapedRun::Line line;
    line.font = handle;
    line.glyphs.push_back(ShapedGlyph{.id = 1u, .position = Point{.x = 0.0f, .y = 0.0f}, .cluster = 0u});
    TextLayout layout;
    layout.run = ShapedRun::make({line}, 16.0f, handle.font_hash());
    const Rect extent = Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, Size{40.0f, 40.0f});
    const Paint paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)};
    GlyphMeshCache meshes;
    FrameBatch batch;
    AlborRenderContext context(batch, extent, 1.0f, nullptr, &meshes);
    context.set_transform(Transform::scaling(2.0f, 2.0f));
    // act
    context.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, paint);
    // assert the glyph draws and no mesh is kept, because a scaled glyph is expanded at its own scale (AD-27)
    EXPECT_EQ(meshes.count(), 0u);
    EXPECT_EQ(batch.draws.size(), 1u);
    EXPECT_FALSE(batch.vertices.empty());
}

TEST(DrawTextChecks, AReplayedEmbeddedPictureDrawsOutlines) {
    // arrange an embedded run whose line carries no typeface, which a raw text replay would skip (§9.1, AD-34)
    ShapedRun::Line line;
    line.glyphs.push_back(ShapedGlyph{.id = 1u, .position = Point{.x = 0.0f, .y = 0.0f}, .cluster = 0u});
    const std::shared_ptr<const ShapedRun> run = ShapedRun::make({line}, 16.0f, 0x5eedu);
    TextLayout layout;
    layout.run = run;
    layout.size = Size{10.0f, 10.0f};
    // the resolver builds the square the replay draws, which is what the picture retains (§6.2, AD-34)
    const std::shared_ptr<const GlyphOutline> outline = std::make_shared<const GlyphOutline>(0x5eedu, 1u, 16.0f, GlyphOutlineData{.verbs = {PathVerb::MoveTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::LineTo, PathVerb::Close}, .points = {Point{.x = 0.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 0.0f}, Point{.x = 10.0f, .y = 10.0f}, Point{.x = 0.0f, .y = 10.0f}}});
    std::size_t resolved = 0u;
    PictureRecorder recorder;
    // the resolver answers the key the run carries, which is how the recorder reaches the outline (§6.2)
    recorder.set_outline_resolver([outline, &resolved](const GlyphOutlineKey& key) {
        // every request is counted, because a picture that recorded no outline would prove nothing (§6.2)
        resolved++;
        // only the embedded run's own glyph is answered, which keeps the identity exact (§15)
        return key.font_hash == 0x5eedu && key.glyph_id == 1u ? outline : nullptr;
    });
    // act the embedded run is recorded and the picture is replayed into the gpu batch (§6.2, §6.3)
    recorder.draw_text(layout, Point{.x = 0.0f, .y = 0.0f}, Paint{.fill = Color::rgb(0.0f, 0.0f, 0.0f)});
    ResourceFactory factory;
    const std::shared_ptr<const PictureResource> picture = factory.create_picture(recorder);
    ASSERT_NE(picture, nullptr);
    FrameBatch batch;
    AlborRenderContext context(batch, Rect::from_origin_size(Point{.x = 0.0f, .y = 0.0f}, Size{40.0f, 40.0f}), 1.0f);
    context.draw_picture(picture, Transform{});
    // assert the picture reached the batch as outline geometry, which a raw text command would skip (§9.1, AD-34)
    EXPECT_EQ(resolved, 1u);
    EXPECT_FALSE(batch.draws.empty());
    EXPECT_FALSE(batch.vertices.empty());
}

TEST(GlyphMeshCacheChecks, AnswersAMeshItExpanded) {
    // arrange an empty cache and the identity of one outline at one device scale (§6.4)
    GlyphMeshCache cache;
    const GlyphMeshKey key{.path = GlyphPathKey{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f}, .device_scale = 2.0f};
    // act nothing was ever expanded under that identity (§6.4)
    EXPECT_EQ(cache.find(key), nullptr);
    // act one mesh is expanded and stored under it (§6.4)
    const std::shared_ptr<const GlyphMesh> mesh = std::make_shared<const GlyphMesh>();
    cache.store(key, mesh);
    // assert the stored mesh answers its own identity, which is what keeps a frame from sweeping it again (§6.4, AD-06)
    EXPECT_EQ(cache.find(key), mesh);
    EXPECT_EQ(cache.count(), 1u);
}

TEST(GlyphMeshCacheChecks, SeparatesTheScaleTheFringeLandsAt) {
    // arrange one expanded mesh at one device scale (§6.4, AD-27)
    const GlyphPathKey outline{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f};
    const GlyphMeshKey expanded{.path = outline, .device_scale = 1.0f};
    GlyphMeshCache cache;
    cache.store(expanded, std::make_shared<const GlyphMesh>());
    // act the same outline is asked for at another scale (§9.1, AD-27)
    const GlyphMeshKey other_scale{.path = outline, .device_scale = 2.0f};
    // assert it answers nothing, because the fringe is measured in device pixels (§6.4, AD-27)
    EXPECT_EQ(cache.find(other_scale), nullptr);
    // assert the original scale still answers, so the miss above is the scale and not the outline (§6.4)
    EXPECT_NE(cache.find(expanded), nullptr);
}

TEST(GlyphMeshCacheChecks, DropsAMeshNoDrawReached) {
    // arrange one expanded mesh stored at a frame of its own (§6.4, AD-06)
    const GlyphMeshKey key{.path = GlyphPathKey{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f}, .device_scale = 1.0f};
    GlyphMeshCache cache;
    cache.begin_frame(10u);
    cache.store(key, std::make_shared<const GlyphMesh>());
    // act the cache is aged to the limit of that store, which is the last frame the store alone survives (§6.4, AD-06)
    cache.begin_frame(10u + GlyphMeshCache::IDLE_FRAMES);
    // assert the mesh is still answered, because a draw inside the limit must find it (§6.4)
    EXPECT_NE(cache.find(key), nullptr);
    // act the cache is aged to the limit of that draw, which only a re-stamped entry survives (§6.4, AD-06)
    cache.begin_frame(10u + 2u * GlyphMeshCache::IDLE_FRAMES);
    // assert the mesh is still answered, because the draw above stamped it as reached again (§6.4)
    EXPECT_NE(cache.find(key), nullptr);
    // act the cache is aged past the limit from that draw, which is a frame nothing drew the glyph in (§6.4)
    cache.begin_frame(10u + 3u * GlyphMeshCache::IDLE_FRAMES + 1u);
    // assert the mesh is gone, because a mesh no draw reached is memory a frame cannot use (§6.4, AD-06)
    EXPECT_EQ(cache.find(key), nullptr);
    EXPECT_EQ(cache.count(), 0u);
}

TEST(GlyphPathCacheChecks, AnswersAPathItAlreadyWalked) {
    // arrange an empty cache and the identity of one font glyph at one size (§6.4)
    GlyphPathCache cache;
    const GlyphPathKey key{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f};
    // act nothing was ever walked under that identity (§6.4)
    EXPECT_EQ(cache.find(key), nullptr);
    // act one path is walked and stored under it (§6.4)
    const std::shared_ptr<const GlyphPath> walked = std::make_shared<const GlyphPath>();
    cache.store(key, walked);
    // assert the stored path answers its own identity, which is what keeps a frame from walking it again (§6.4, AD-06)
    EXPECT_EQ(cache.find(key), walked);
    EXPECT_EQ(cache.count(), 1u);
}

TEST(GlyphPathCacheChecks, AnswersNothingForAnotherIdentity) {
    // arrange one walked path beside the identities it must not answer (§6.4)
    const GlyphPathKey walked{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f};
    GlyphPathCache cache;
    cache.store(walked, std::make_shared<const GlyphPath>());
    // act another glyph of the same font at the same size is asked for (§6.4)
    const GlyphPathKey other_glyph{.font_hash = 0x5eedu, .glyph_id = 4u, .font_size = 16.0f};
    // assert it answers nothing, because the identity carries the glyph (§6.4)
    EXPECT_EQ(cache.find(other_glyph), nullptr);
    // act the same glyph of the same font at another size is asked for (§9.1, AD-27)
    const GlyphPathKey other_size{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 20.0f};
    // assert it answers nothing, because the identity carries the size (§9.1, AD-27)
    EXPECT_EQ(cache.find(other_size), nullptr);
    // act the same glyph and size of another font is asked for (§15, AD-34)
    const GlyphPathKey other_typeface{.font_hash = 0xfeedu, .glyph_id = 3u, .font_size = 16.0f};
    // assert it answers nothing, because the identity carries the font content (§15, AD-34)
    EXPECT_EQ(cache.find(other_typeface), nullptr);
}

TEST(GlyphPathCacheChecks, DropsAPathNoDrawReached) {
    // arrange one walked path stored at a frame of its own (§6.4, AD-06)
    const GlyphPathKey key{.font_hash = 0x5eedu, .glyph_id = 3u, .font_size = 16.0f};
    GlyphPathCache cache;
    cache.begin_frame(10u);
    cache.store(key, std::make_shared<const GlyphPath>());
    // act the cache is aged to the limit of that store, which is the last frame the store alone survives (§6.4, AD-06)
    cache.begin_frame(10u + GlyphPathCache::IDLE_FRAMES);
    // assert the path is still answered, because a draw inside the limit must find it (§6.4)
    EXPECT_NE(cache.find(key), nullptr);
    // act the cache is aged to the limit of that draw, which only a re-stamped entry survives (§6.4, AD-06)
    cache.begin_frame(10u + 2u * GlyphPathCache::IDLE_FRAMES);
    // assert the path is still answered, because the draw above stamped it as reached again (§6.4)
    EXPECT_NE(cache.find(key), nullptr);
    // act the cache is aged past the limit from that draw, which is a frame nothing drew the glyph in (§6.4)
    cache.begin_frame(10u + 3u * GlyphPathCache::IDLE_FRAMES + 1u);
    // assert the path is gone, because a path no draw reached is memory a frame cannot use (§6.4, AD-06)
    EXPECT_EQ(cache.find(key), nullptr);
    EXPECT_EQ(cache.count(), 0u);
}

TEST(GlyphPathCacheChecks, DropsTheColdestSliceWhenItFills) {
    // arrange a cache filled to its limit, with one entry drawn again at a later frame (§6.4, AD-06)
    GlyphPathCache cache;
    cache.begin_frame(0u);
    for (std::uint32_t index = 0u; index < GlyphPathCache::MAXIMUM_CACHED_PATHS; index++)
        cache.store(GlyphPathKey{.font_hash = 0x5eedu, .glyph_id = index, .font_size = 16.0f}, std::make_shared<const GlyphPath>());
    // act one entry is drawn again at a later frame, which is what makes it the warmest of them (§6.4)
    cache.begin_frame(5u);
    const GlyphPathKey warm{.font_hash = 0x5eedu, .glyph_id = 0u, .font_size = 16.0f};
    EXPECT_NE(cache.find(warm), nullptr);
    // act one more path arrives, which the full cache answers by dropping its coldest slice (§6.4)
    const GlyphPathKey fresh{.font_hash = 0x5eedu, .glyph_id = 99999u, .font_size = 16.0f};
    cache.store(fresh, std::make_shared<const GlyphPath>());
    // assert a slice is gone rather than all of them, because a rebuilt path is not free (§6.4, AD-06)
    EXPECT_EQ(cache.count(), GlyphPathCache::MAXIMUM_CACHED_PATHS - GlyphPathCache::MAXIMUM_CACHED_PATHS / 8u + 1u);
    // assert the warm entry survived, because the slice takes the coldest entries first (§6.4)
    EXPECT_NE(cache.find(warm), nullptr);
    // assert the new path is held, because the frame that walked it is the warmest there is (§6.4)
    EXPECT_NE(cache.find(fresh), nullptr);
}

TEST(ExpandFillGroupChecks, FillsAStarburstWhoseEdgesMeetInsideOneSlab) {
    // arrange forty alternating radii whose edges all pass near the centre, which is the fan a slab split cannot exhaust (§6.2)
    std::vector<PathVerb> verbs;
    std::vector<Point> points;
    verbs.push_back(PathVerb::MoveTo);
    for (int index = 0; index < 40; index++) {
        // every other vertex pinches to the centre, so consecutive edges meet inside the same slab (§6.2)
        const float angle = static_cast<float>(index) * 0.15707963f;
        const float radius = index % 2 == 0 ? 10.0f : 0.05f;
        points.push_back(Point{.x = 20.0f + radius * std::cos(angle), .y = 20.0f + radius * std::sin(angle)});
        // every vertex after the first is a line, which keeps the ring closed by the verb that follows (§6.2)
        if (index > 0)
            verbs.push_back(PathVerb::LineTo);
    }
    verbs.push_back(PathVerb::Close);
    std::vector<Contour> contours = build_contours(verbs, points);
    ASSERT_EQ(contours.size(), 1u);
    FrameBatch batch;
    // act the group fills a contour whose crossings the sweep cannot separate in one slab (§6.2)
    const EmittedRange range = expand_fill_group(batch, contours);
    // assert a range was emitted, which the fallback must still produce (§6.2)
    ASSERT_GT(range.index_count, 0u);
    // assert every vertex is a finite position, which a degenerate split would not produce (§6.2)
    for (const BatchVertex& vertex : batch.vertices) {
        EXPECT_TRUE(std::isfinite(vertex.x));
        EXPECT_TRUE(std::isfinite(vertex.y));
    }
    // assert a point outside the starburst stays outside, which a mis-paired crossing would paint (§6.2)
    const Point outside{.x = 200.0f, .y = 200.0f};
    for (std::size_t index = 0; index + 2 < batch.indices.size(); index += 3) {
        // the three corners of the triangle, which the outside point is tested against
        const BatchVertex& a = batch.vertices[batch.indices[index]];
        const BatchVertex& b = batch.vertices[batch.indices[index + 1]];
        const BatchVertex& c = batch.vertices[batch.indices[index + 2]];
        // the three edge crosses decide whether the point sits inside
        const float ab = (b.x - a.x) * (outside.y - a.y) - (b.y - a.y) * (outside.x - a.x);
        const float bc = (c.x - b.x) * (outside.y - b.y) - (c.y - b.y) * (outside.x - b.x);
        const float ca = (a.x - c.x) * (outside.y - c.y) - (a.y - c.y) * (outside.x - c.x);
        EXPECT_FALSE((ab <= 0.0f && bc <= 0.0f && ca <= 0.0f) || (ab >= 0.0f && bc >= 0.0f && ca >= 0.0f));
    }
}

TEST(AlborRenderContextChecks, ExpandsARetainedMeshIntoOneDraw) {
    // arrange a triangle whose vertices carry a colour and a texture coordinate (§6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}, .uv = Point{.x = 0.0f, .y = 0.0f}, .color = Color::rgba(1.0f, 0.0f, 0.0f, 0.5f)}, {.position = Point{.x = 10.0f, .y = 0.0f}, .uv = Point{.x = 1.0f, .y = 0.0f}, .color = Color::rgb(0.0f, 1.0f, 0.0f)}, {.position = Point{.x = 0.0f, .y = 10.0f}, .uv = Point{.x = 0.0f, .y = 1.0f}, .color = Color::rgb(0.0f, 0.0f, 1.0f)}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    const std::uint8_t pixels[4] = {255u, 255u, 255u, 255u};
    const std::shared_ptr<const ImageResource> texture = std::make_shared<const ImageResource>(31u, 1u, 1u, ImageFormat::RGBA8, pixels);
    // act
    context.draw_mesh(std::make_shared<const MeshResource>(32u, vertices, indices), texture, Paint{.fill = Color::rgba(1.0f, 1.0f, 1.0f, 0.5f)});
    // assert the mesh appended three vertices and three zero based indices as one draw (§6.4, AD-06)
    ASSERT_EQ(batch.draws.size(), 1u);
    ASSERT_EQ(batch.vertices.size(), 3u);
    ASSERT_EQ(batch.indices.size(), 3u);
    EXPECT_EQ(batch.indices, (std::vector<std::uint32_t>{0u, 1u, 2u}));
    EXPECT_EQ(batch.draws[0].texture, 31u);
    EXPECT_EQ(batch.draws[0].index_begin, 0u);
    EXPECT_EQ(batch.draws[0].index_count, 3u);
    EXPECT_EQ(batch.draws[0].base_vertex, 0u);
    EXPECT_EQ(batch.draws[0].coverage, CoverageKind::Plain);
    // assert the paint alpha alone tints the mesh, which the reference does too (§6.4)
    EXPECT_EQ(batch.draws[0].color, 0x80808080u);
    // assert every vertex packed its premultiplied colour, which the shader multiplies through (§6.4)
    EXPECT_EQ(batch.vertices[0].color, 0x80000080u);
    EXPECT_EQ(batch.vertices[1].color, 0xFF00FF00u);
    EXPECT_EQ(batch.vertices[2].color, 0xFFFF0000u);
    // assert the uv reached the vertex, which the backend samples the texture with (§6.4)
    EXPECT_FLOAT_EQ(batch.vertices[1].u, 1.0f);
    EXPECT_FLOAT_EQ(batch.vertices[2].v, 1.0f);
    EXPECT_FLOAT_EQ(batch.vertices[0].lateral, 1.0f);
    EXPECT_FLOAT_EQ(batch.vertices[0].longitudinal, 1.0f);
}

TEST(AlborRenderContextChecks, PlacesMeshVerticesUnderTheDeviceTransform) {
    // arrange a mesh drawn at double density under a translation (§6.4, AD-27)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 2.0f);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    context.set_transform(Transform::translation(5.0f, 6.0f));
    // act
    context.draw_mesh(std::make_shared<const MeshResource>(33u, vertices, indices), nullptr, Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    // assert every vertex landed in device pixels, which the rasterizer reads (§6.3)
    ASSERT_EQ(batch.vertices.size(), 3u);
    EXPECT_FLOAT_EQ(batch.vertices[0].x, 10.0f);
    EXPECT_FLOAT_EQ(batch.vertices[0].y, 12.0f);
    EXPECT_FLOAT_EQ(batch.vertices[1].x, 30.0f);
    EXPECT_FLOAT_EQ(batch.vertices[1].y, 12.0f);
    EXPECT_FLOAT_EQ(batch.vertices[2].x, 10.0f);
    EXPECT_FLOAT_EQ(batch.vertices[2].y, 32.0f);
}

TEST(AlborRenderContextChecks, SharesAMeshTextureWithAnImageUpload) {
    // arrange a texture the frame draws as an image first (§6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const std::uint8_t pixels[4] = {255u, 0u, 0u, 255u};
    const std::shared_ptr<const ImageResource> image = std::make_shared<const ImageResource>(34u, 1u, 1u, ImageFormat::RGBA8, pixels);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    // act
    context.draw_image(image, Rect::from_origin_size(Point{0.0f, 0.0f}, Size{10.0f, 10.0f}), Paint{});
    context.draw_mesh(std::make_shared<const MeshResource>(35u, vertices, indices), image, Paint{});
    // assert the frame uploads the texture once, because both draws share its identifier (§6.4, AD-06)
    ASSERT_EQ(batch.uploads.size(), 1u);
    EXPECT_EQ(batch.uploads[0].id, 34u);
    ASSERT_EQ(batch.draws.size(), 2u);
    EXPECT_EQ(batch.draws[1].texture, 34u);
}

TEST(AlborRenderContextChecks, SkipsAMeshTriangleThatNamesNoVertex) {
    // arrange a hand-built mesh whose second triangle names a vertex the run does not hold (§6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[6] = {0u, 1u, 2u, 0u, 1u, 9u};
    // act
    context.draw_mesh(std::make_shared<const MeshResource>(36u, vertices, indices), nullptr, Paint{.fill = Color::rgb(1.0f, 1.0f, 1.0f)});
    // assert only the whole in range triangle joined the batch (§6.4)
    ASSERT_EQ(batch.indices.size(), 3u);
    EXPECT_EQ(batch.indices, (std::vector<std::uint32_t>{0u, 1u, 2u}));
    ASSERT_EQ(batch.draws.size(), 1u);
    EXPECT_EQ(batch.draws[0].index_count, 3u);
}

TEST(AlborRenderContextChecks, RefusesAMissingOrEmptyMesh) {
    // arrange a mesh with no triangle, which a hand-built resource can carry (§6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    // act
    context.draw_mesh(nullptr, nullptr, Paint{});
    context.draw_mesh(std::make_shared<const MeshResource>(37u, vertices, std::span<const std::uint32_t>()), nullptr, Paint{});
    // assert neither draw appended geometry or a draw record (§6.4)
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_TRUE(batch.vertices.empty());
    EXPECT_TRUE(batch.indices.empty());
}

TEST(AlborRenderContextChecks, RefusesAMeshWithATransparentPaint) {
    // arrange a valid triangle and a context (§6.4)
    FrameBatch batch;
    const Rect extent = Rect::from_origin_size(Point{0.0f, 0.0f}, Size{100.0f, 100.0f});
    AlborRenderContext context(batch, extent, 1.0f);
    const MeshVertex vertices[3] = {{.position = Point{.x = 0.0f, .y = 0.0f}}, {.position = Point{.x = 10.0f, .y = 0.0f}}, {.position = Point{.x = 0.0f, .y = 10.0f}}};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    // act the paint has no visible channel, so no vertex is expanded (§6.1)
    context.draw_mesh(std::make_shared<const MeshResource>(38u, vertices, indices), nullptr, Paint{.fill = Color::rgba(0.0f, 0.0f, 0.0f, 0.0f)});
    // assert
    EXPECT_TRUE(batch.draws.empty());
    EXPECT_TRUE(batch.vertices.empty());
    // act a zero opacity leaves no ink either (§6.1)
    context.set_opacity(0.0f);
    context.draw_mesh(std::make_shared<const MeshResource>(39u, vertices, indices), nullptr, Paint{});
    // assert
    EXPECT_TRUE(batch.draws.empty());
}
