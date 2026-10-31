#pragma once

#include "CadDocument.h"

#include <TopoDS_Edge.hxx>
#include <cmath>
#include <utility>
#include <vector>

// Shared helpers for the sketch entity types added in Advanced Sketching Order 2 (point, arc, spline), and the single place
// that turns a sketch entity into an OCCT edge.
namespace djehuti::cad::sketchgeom
{
constexpr double kPi = 3.14159265358979323846;

// A segment is a curve with two ends that chains into a profile loop.
inline bool isSegmentType(const juce::String& type) { return type == "line" || type == "bezier" || type == "arc" || type == "spline"; }
inline bool isSegment(const CadSketchEntity& e) { return !e.construction && isSegmentType(e.type); }

// Arcs run counter-clockwise (in the sketch's own u,v axes) from (x1,y1) to (x2,y2) about (cx1,cy1).
inline double arcStartAngle(const CadSketchEntity& e) { return std::atan2(e.y1 - e.cy1, e.x1 - e.cx1); }
inline double arcSweep(const CadSketchEntity& e)
{
    double sweep = std::atan2(e.y2 - e.cy1, e.x2 - e.cx1) - arcStartAngle(e);
    while (sweep <= 1.0e-12) sweep += 2.0 * kPi;
    while (sweep > 2.0 * kPi + 1.0e-12) sweep -= 2.0 * kPi;
    return sweep;
}
inline std::pair<double, double> arcPoint(const CadSketchEntity& e, double t)   // t in [0,1] along the sweep
{
    const double a = arcStartAngle(e) + t * arcSweep(e);
    return { e.cx1 + e.radius * std::cos(a), e.cy1 + e.radius * std::sin(a) };
}

// Centre of the circle through three points; false when they are (nearly) collinear.
inline bool circleThrough(double x1, double y1, double x2, double y2, double x3, double y3, double& cx, double& cy)
{
    const double d = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2));
    if (std::abs(d) < 1.0e-12) return false;
    const double a = x1 * x1 + y1 * y1, b = x2 * x2 + y2 * y2, c = x3 * x3 + y3 * y3;
    cx = (a * (y2 - y3) + b * (y3 - y1) + c * (y1 - y2)) / d;
    cy = (a * (x3 - x2) + b * (x1 - x3) + c * (x2 - x1)) / d;
    return std::isfinite(cx) && std::isfinite(cy);
}

// All fit points of a spline in order, ends included.
inline std::vector<std::pair<double, double>> splinePoints(const CadSketchEntity& e)
{
    std::vector<std::pair<double, double>> points { { e.x1, e.y1 } };
    for (size_t i = 0; i + 1 < e.fit.size(); i += 2) points.push_back({ e.fit[i], e.fit[i + 1] });
    points.push_back({ e.x2, e.y2 });
    return points;
}

// The OCCT edge of a line, Bezier, arc or spline entity in the frame (the same curve whatever the end order, so loops can chain
// either way round). Returns false with a message for a degenerate entity.
bool makeSegmentEdge(const CadSketchEntity& entity, const CadSketchFrame& frame, TopoDS_Edge& edge, juce::String& error);

// The unit tangents (x1,y1 / x2,y2 of out) a spline has at its first and last point when it follows only its fit points. False when it cannot be fitted.
bool splineEndTangents(const CadSketchEntity& entity, double out[4]);

// The fitted curve of a spline sampled in the sketch's (u, v) axes (the same curve the solid is built from).
std::vector<std::pair<double, double>> splineOutline(const CadSketchEntity& entity, int segments);

// Short readable name for messages: "arc arc-7".
inline juce::String describeEntity(const CadSketchEntity& e) { return e.type + " " + e.id; }
}
