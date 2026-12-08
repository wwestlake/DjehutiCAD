#pragma once
#include "CadDocument.h"

// Simultaneous numerical solver for 2D sketch constraints, and the diagnostics that go with it.
//
// Every coordinate of every (non-derived) entity is an unknown; every constraint contributes one or more equations. The solver is Gauss-Newton with
// minimum-norm steps from the sketch's current configuration, so the answer is the nearest valid configuration and the result does not depend on the
// order of the constraints. Equations are solved per connected cluster of unknowns. Analysis (degrees of freedom, redundant and conflicting constraints)
// reduces the equations' gradient rows in constraint order and explains a dependent row by the earlier rows it follows from.
//
// Equations (all lengths in mm, in the sketch's own plane):
//   horizontal / vertical   y2 - y1 = 0, x2 - x1 = 0
//   length / distance       |p2 - p1| = value                       (lines)
//   radius / diameter       r = value, r = value / 2                  (circles)
//   coincident              the two named points are equal            (":p1", ":p2", ":c1", ":c2", or the entity id for its first point / centre)
//   fixed                   every coordinate of the entity is held where it is
//   parallel / perpendicular / collinear   two lines (collinear: parallel and the second passes through the first)
//   tangent                 line-circle/arc: distance of the centre = radius; circle/arc-circle/arc: centre distance = r1 + r2 or |r1 - r2| (as drawn);
//                           spline end - line / circle / arc / spline end: the stored unit end direction is parallel to the line, perpendicular to the radius, parallel
//   concentric / equalLength / equalRadius, midpoint (point at the middle of a line), symmetric (two points about a line, "axis:x" or "axis:y")
//   angle                   line against the horizontal, directed angle between two lines, or the sweep of an arc, in degrees
//   hdistance / vdistance   x2 - x1 = +-value, y2 - y1 = +-value       (two points; the direction they were drawn in is kept)
//   pdistance               |p2 - p1| = value                          (two points, aligned)
//   linedistance            signed distance of a point from a line = +-value   (first: point, second: line; the side it was drawn on is kept)
//   pointOn                 point on a line (infinite), circle or arc (its full circle), ellipse, or Bezier curve
// plus, implicitly, the three right angles of a Rectangle-tool group (four lines sharing a groupId).
namespace djehuti::cad
{
struct CadSketchDiagnostic
{
    juce::String kind;                // "redundant", "conflict", "degenerate" or "unsatisfied"
    juce::StringArray constraintIds;  // the implicated constraints, the offending one first
    juce::StringArray entityIds;      // the geometry those constraints act on
    juce::String message;
};

struct CadSketchSolveReport
{
    // "fullyConstrained", "underConstrained", "redundant" (consistent, but some constraints add nothing), "conflicting" (no configuration satisfies them)
    juce::String state = "underConstrained";
    int variables = 0, rank = 0, degreesOfFreedom = 0;
    std::vector<CadSketchDiagnostic> redundant, conflicts;
    // Geometry whose every coordinate is determined by the constraints (fully constrained) and geometry that can still move.
    juce::StringArray constrainedEntities, freeEntities;
    juce::String summary() const;     // one plain sentence for status lines
    juce::var toVar() const;
};

namespace sketchsolver
{
struct Options
{
    // The sketch as it was before the edit in progress. Coordinates the edit changed are what the user asked for and are held; points a new or changed
    // constraint names first are held as its anchor (the solver moves the rest). Without it nothing is held except Fixed geometry.
    const CadSketch* baseline = nullptr;
};

// Brings the sketch's geometry to the nearest configuration that satisfies every constraint. The sketch is changed only on success. On failure
// `error` names the implicated constraints; `report`, when given, carries the same diagnostics.
bool solve(CadSketch& sketch, const Options& options, juce::String& error, CadSketchSolveReport* report = nullptr);

// Degrees of freedom and constraint diagnostics of the sketch as it is. Never changes it.
CadSketchSolveReport analyze(const CadSketch& sketch);

// True for the Order 3 geometric relations (parallel, perpendicular, collinear, tangent, concentric, equalLength, equalRadius, midpoint, symmetric, angle, pointOn).
bool isGeometricType(const juce::String& type);

// True for the driving dimension types: length / distance (a line), radius, diameter, angle, hdistance / vdistance (between two points, along the sketch
// axes), pdistance (aligned, between two points) and linedistance (a point to a line, perpendicular).
bool isDimensionType(const juce::String& type);

// The value a dimension has in the sketch as it is now (millimetres, or degrees for angle), without changing anything. Used for reference dimensions and to
// start a new driving dimension at the current size. False with a reason when the named geometry cannot take that dimension.
bool measure(const CadSketch& sketch, const CadSketchConstraint& dimension, double& value, juce::String& error);

// "Length 25 mm on line-5 (constraint-7)"
juce::String describe(const CadSketchConstraint& constraint);
}
}
