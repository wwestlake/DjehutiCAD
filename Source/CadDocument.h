#pragma once

#include <JuceHeader.h>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TDocStd_Application.hxx>
#include <TDocStd_Document.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include "CadExpression.h"
#include "CadMechanics.h"
#include "CadConstruction.h"
#include "CadMaterials.h"
#include "CadManufacturing.h"
#include "CadPresentation.h"
#include "CadSheetStock.h"
#include "CadEngineeringCatalog.h"
#include "CadAnalysisCases.h"
#include "CadComponents.h"
#include "CadExport.h"
#include "CadCraftKit.h"

#include <cstdint>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace djehuti::cad
{
// Millimetres: comfortably above OCCT confusion, without imposing a screen-size minimum.
inline constexpr double minimumSketchCircleRadius = 1.0e-6;
// Construction origins of the faces of an evaluated shape: each face carries tokens "<featureId>/<role>" naming
// the feature that generated it and its role there (box "top", extrude "end", "side:<sketch entity>", ...).
// Tokens follow faces through Booleans and placements via OCCT's modified/deleted history; they are how a
// face is named persistently. Derived on every rebuild, never stored as geometry.
using CadFaceOrigins = std::vector<std::pair<TopoDS_Shape, juce::StringArray>>;

struct CadRevolveParameters
{
    juce::String axisType = "sketchV";
    std::array<double, 3> origin { 0, 0, 0 }, direction { 0, 1, 0 };
    double angleDegrees = 360.0;
    bool reverse = false;
    juce::StringArray entities; // Explicit contour membership; empty preserves legacy whole-sketch Revolve.
    juce::String axisSketch, axisEntity;
};
juce::var revolveParametersToJson(const CadRevolveParameters&);
bool readRevolveParameters(const juce::var&, CadRevolveParameters&, juce::String& error);
juce::var latheProfileFromText(const juce::String& outer, const juce::String& inner, juce::String& error);
juce::String latheStationsText(const juce::var& stations);

struct CadHoleParameters
{
    juce::String face, style = "plain";
    // Optional sketch-driven centre (Order 6): a point/circle/arc/ellipse entity of `sketch`. When set, U/V are derived from it at regeneration.
    juce::String sketch, sketchEntity;
    double u = 0, v = 0, diameter = 6, depth = 10;
    bool throughAll = false;
    double headDiameter = 12, headDepth = 3, countersinkAngleDegrees = 90;
};
juce::var holeParametersToJson(const CadHoleParameters&);
bool readHoleParameters(const juce::var&, CadHoleParameters&, juce::String& error);
inline bool isReplicationType(const juce::String& type) { return type=="mirror"||type=="linearPattern"||type=="circularPattern"; }
juce::var replicationDefaults(const juce::String& type);
bool validateReplication(const juce::String& type, const juce::var&, juce::String& error);
juce::StringArray replicationDependencies(const juce::var&);
inline bool isSurfaceType(const juce::String& type) { return juce::StringArray{"surface","surface_trim","surface_extend","surface_split","surface_split_region","surface_sew","surface_solidify","surface_thicken","surface_offset","surface_hollow"}.contains(type); }
// "gear": parametric gear solid (CadGear.h), stored and edited through the same modeling command boundary.
inline bool isModelingType(const juce::String& type) { return type=="sweep"||type=="loft"||type=="mill"||type=="gear"||type=="din_rail"||type=="din_bottom"||type=="din_clip"||type=="din_screw"||type=="tslot_rail"||type=="tslot_half"||type=="text"||isSurfaceType(type); }
namespace gear { struct PairPlan; }
juce::var surfaceDefaults(const juce::String&);
bool validateSurface(const juce::String&,const juce::var&,juce::String&);
juce::var surfaceTopology(const TopoDS_Shape&);
juce::String modelingLabel(const juce::String&);
juce::var modelingDefaults(const juce::String& type);
bool validateModeling(const juce::String& type,const juce::var&,juce::String& error);
juce::StringArray modelingDependencies(const juce::var&);

struct CadFeature
{
    juce::String id, name, type;
    juce::String firstOperand, secondOperand;
    juce::String sketchId, targetFeatureId;
    double width = 10.0, depth = 10.0, height = 10.0, radius = 5.0;
    bool reverse = false, throughAll = false;
    double x = 0.0, y = 0.0, z = 0.0, rx = 0.0, ry = 0.0, rz = 0.0;
    bool visible = true;
    juce::StringArray edges;  // for fillet: persistent edge reference tokens
    CadRevolveParameters revolve;
    bool lathe = false; // Lathe workflow; the editable source sketch remains the profile authority.
    CadHoleParameters hole;
    juce::var replication; // Structured, versioned Mirror/Pattern definition; OCAF is authoritative.
    juce::var modeling; // Sweep/Loft/Router definitions, persisted through the same OCAF command boundary.
    TopoDS_Shape shape;
    CadFaceOrigins faceOrigins;   // derived with shape
};

// type "line": p1 = (x1, y1), p2 = (x2, y2). type "circle": centre (x1, y1), radius.
// type "bezier": cubic Bezier from p1 to p2 with control points c1 = (cx1, cy1) and c2 = (cx2, cy2); an OCCT
// Geom_BezierCurve edge in profiles. Endpoints are referenced as "<id>:p1" / "<id>:p2", controls as ":c1" / ":c2".
// Endpoints are not shared objects: connections are coincident constraints (see docs/SKETCH_EDITING_ARCHITECTURE.md).
struct CadSketchEntity
{
    juce::String id, type, groupId, mirrorOwner;
    bool construction=false;
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0, radius = 1.0;
    double cx1 = 0.0, cy1 = 0.0, cx2 = 0.0, cy2 = 0.0;
    // Ellipse semiaxes and local rotation in radians; circles keep their original representation.
    double radiusY = 1.0, angle = 0.0;
    // type "point": x1,y1. "arc": start x1,y1, end x2,y2, centre cx1,cy1, radius, counter-clockwise from start to end.
    // "spline": fit-point spline through x1,y1, the interior points `fit` (x,y pairs) and x2,y2. cx1,cy1 / cx2,cy2 hold the unit end tangent
    // at the first / last point once a tangent constraint made that end explicit ((0,0) = the end follows the fit points).
    std::vector<double> fit;
};

struct CadSketchConstraint
{
    // Types: coincident, horizontal, vertical, fixed, length/distance, radius/diameter (Order 1); parallel, perpendicular, collinear, tangent, concentric,
    // equalLength, equalRadius, midpoint, symmetric, angle, pointOn (Order 3, see docs/SKETCH_GEOMETRY_CONSTRAINTS.md). `thirdEntity` is the axis of a
    // symmetric constraint ("line-3" or "axis:x" / "axis:y"); `value` is the angle in degrees for angle constraints.
    juce::String id, type, firstEntity, secondEntity, thirdEntity;
    double value = 0.0;
    // Order 4: a dimension (length, distance, radius, diameter, angle, hdistance, vdistance, pdistance, linedistance) may be driven by an expression over
    // the document's named parameters; `value` is then its last evaluated result (mm, or degrees for angle) and the expression is the authority.
    // labelU / labelV place the annotation as an offset (sketch units) from its default position; labelSet is false until the user moves it.
    juce::String expression;
    double labelU = 0.0, labelV = 0.0;
    bool labelSet = false;
};

// A named document-level parameter (Order 4). `expression` is the authority ("3 mm", "wallThickness * 2"); the evaluated value is derived.
struct CadParameter
{
    juce::String name, expression, description;
};

// A feature property driven by an expression (Order 5): the feature keeps its evaluated numeric value, the expression is the authority.
// property names: extrude/cut "depth"; revolve "angle"; hole "diameter" "depth" "headDiameter" "headDepth" "countersinkAngle" "u" "v";
// linearPattern "count1" "count2" "spacing1" "spacing2"; circularPattern "count" "angle".
struct CadFeatureExpression
{
    juce::String feature, property, expression;
};

// How quantities are shown. Never affects stored geometry (always millimetres) or the meaning of any expression.
struct CadDisplaySettings
{
    juce::String lengthUnit = "mm", angleUnit = "deg";
    int lengthDecimals = 3, angleDecimals = 2;
    bool isDefault() const { return lengthUnit == "mm" && angleUnit == "deg" && lengthDecimals == 3 && angleDecimals == 2; }
};

struct CadSketchMirror
{
    juce::String id,axis="both",axisEntity;
    juce::StringArray sources;
    double cx=0,cy=0;
    bool live=false;
};
struct CadSketch
{
    // 1: before the simultaneous constraint solver (Fixed meant "first point at the origin"); 2: Fixed holds the geometry where it is. Absent in a stored sketch = 1.
    int schema = 2;
    juce::String id, plane = "XY";    // "XY", "XZ", "YZ", or "FACE" for a sketch attached to a model face
    double offset = 0.0;
    // Planes beyond the three origin planes. "CUSTOM": the frame below, placed once (free, or aligned once to something;
    // alignedTo says what, and the plane does not follow it). "REF": follows the construction plane/cs planeReference
    // (associative). "FACE" and "REF" take offset (along the normal) and planeSpin (degrees about the normal).
    std::array<double, 9> frame { 0, 0, 0, 1, 0, 0, 0, 0, 1 };   // CUSTOM: origin, +u, normal
    juce::String planeReference, alignedTo;
    double planeSpin = 0.0;
    // Face attachment: the planar face named by its construction token on supportFeature (see CadFaceOrigins).
    juce::String supportFeature, supportFace;
    bool onFace() const { return supportFeature.isNotEmpty(); }
    bool usesSchema3() const
    {
        if (plane == "CUSTOM" || plane == "REF" || planeSpin != 0.0 || (plane == "FACE" && offset != 0.0)) return true;
        for (const auto& e : entities) if (e.type == "point" || e.type == "arc" || e.type == "spline") return true;
        if (!referenceDimensions.empty()) return true;
        for (const auto& c : constraints)
            if (c.expression.isNotEmpty() || c.labelSet) return true;
        for (const auto& c : constraints)
            if (c.type != "coincident" && c.type != "horizontal" && c.type != "vertical" && c.type != "fixed" && c.type != "length" && c.type != "distance" && c.type != "radius" && c.type != "diameter") return true;
        return false;
    }
    std::vector<CadSketchEntity> entities;
    std::vector<CadSketchConstraint> constraints;
    // Order 4: reference (non-driving) dimensions. They measure the geometry and never take part in the solve; their value is always measured on demand.
    std::vector<CadSketchConstraint> referenceDimensions;
    juce::String symmetryMode="off";double symmetryX=0,symmetryY=0;
    std::vector<CadSketchMirror> mirrors;
    // Display only: features, other sketches and assembly instances shown as background references while this
    // sketch is edited. Empty for a new sketch. Never part of the geometry signature, so changing it rebuilds nothing.
    juce::StringArray references;
};

struct CadMesh
{
    juce::String featureId;
    bool doubleSided = false;
    int faceIndex = -1;   // face of the feature's shape in TopExp order (transient render index)
    std::vector<float> vertices;
    std::vector<std::uint32_t> indices;
};

// A polyline in feature coordinates: a model edge (edgeIndex in the feature's unique-edge order) or a sketch outline.
struct CadPolyline
{
    juce::String featureId;
    int edgeIndex = -1;
    std::vector<float> points;   // x, y, z triples
};

struct CadLocalFrame
{
    juce::String id, name;
    std::array<float,16> matrix {};
};

struct CadRenderSnapshot
{
    std::uint64_t revision = 0;
    std::uint64_t documentInstance = 0;   // which document (New/Open) the meshes belong to
    std::vector<CadMesh> meshes;
    std::vector<CadLocalFrame> localFrames;
    std::vector<CadPolyline> edges;           // model edges, for edge picking and highlighting
    std::vector<CadPolyline> sketchOutlines;  // visible sketches drawn in their resolved 3-D plane
};

// A face of a feature resolved for display, picking and automation.
struct CadFaceInfo
{
    juce::String featureId, token;   // token empty: the face has no persistent name and cannot support a sketch
    int faceIndex = -1;
    bool planar = false;
    gp_Pnt centre;
    gp_Dir normal { 0, 0, 1 };
    double area = 0.0;
};

// Resolved local frame of a sketch: world points are origin + u * U + v * V; normal is the sketch normal.
struct CadSketchFrame
{
    gp_Pnt origin;
    gp_Dir u { 1, 0, 0 }, v { 0, 1, 0 }, normal { 0, 0, 1 };
};

struct CadPersistentReference
{
    juce::String ownerFeatureId;
    juce::String topologyKind;
    juce::String semanticRole;
};

// Joint authoring input in document units: world millimetres for the joint origin, a world direction for the
// joint +Z axis, both at the reference configuration; coordinates and limits in radians or metres.
struct CadJointRequest
{
    juce::String name, type, parentInstance, childInstance;
    double originX = 0.0, originY = 0.0, originZ = 0.0, axisX = 0.0, axisY = 0.0, axisZ = 1.0;
    double reference = 0.0;
    bool hasLimits = false;
    double lower = 0.0, upper = 0.0;
};

class CadDocument
{
public:
    CadDocument();

    void clear();
    bool createBox(double width, double depth, double height, juce::String& id, juce::String& error);
    bool createCylinder(double radius, double height, juce::String& id, juce::String& error);
    bool createSketch(const juce::String& plane, double offset, juce::String& id, juce::String& error);
    // Sketch on the planar face of featureId named by faceToken (from listFaces/describeFace).
    bool createFaceSketch(const juce::String& featureId, const juce::String& faceToken, juce::String& id, juce::String& error);
    bool listFaces(const juce::String& featureId, std::vector<CadFaceInfo>& faces, juce::String& error) const;
    bool describeFace(const juce::String& featureId, int faceIndex, CadFaceInfo& face, juce::String& error) const;
    bool describeEdge(const juce::String& featureId, int edgeIndex, juce::String& description, juce::String& error) const;
    bool sketchFrame(const juce::String& sketchId, CadSketchFrame& frame) const;
    juce::var sketchSymmetryState(const juce::String&) const;
    bool sketchSymmetryCommand(const juce::String&,const juce::var&,juce::String&);
    // Replaces the sketch's background reference list (one undoable command; unchanged lists are not recorded).
    bool setSketchReferences(const juce::String& sketchId, const juce::StringArray& ids, juce::String& error);
    bool addSketchLine(const juce::String& sketchId, double x1, double y1, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {});
    bool addSketchRectangle(const juce::String& sketchId, double x, double y, double width, double height, juce::String& groupId, juce::String& error);
    bool addSketchCircle(const juce::String& sketchId, double x, double y, double radius, juce::String& entityId, juce::String& error);
    // Order 2 geometry (CadSketchShapes.cpp). Each call is one undoable command.
    bool addSketchPoint(const juce::String& sketchId, double x, double y, juce::String& entityId, juce::String& error);
    // Circular arc by centre, start point and end point (counter-clockwise from start to end; the radius is the start distance).
    bool addSketchArc(const juce::String& sketchId, double cx, double cy, double startX, double startY, double endX, double endY, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {});
    // Arc through three points (start, a point on it, end).
    bool addSketchArcThrough(const juce::String& sketchId, double x1, double y1, double xm, double ym, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {});
    // Regular polygon: `sides` lines in one group, joined by coincident constraints. circumradius is centre to vertex; rotation in degrees.
    bool addSketchPolygon(const juce::String& sketchId, double cx, double cy, int sides, double circumradius, double rotationDegrees, juce::String& groupId, juce::String& error);
    // Straight slot: two parallel lines closed by two semicircular arcs, between end-arc centres (x1,y1) and (x2,y2).
    bool addSketchSlot(const juce::String& sketchId, double x1, double y1, double x2, double y2, double width, juce::String& groupId, juce::String& error);
    // Fit-point spline through at least two points (a cubic through all of them; the ends are the first and last point).
    bool addSketchSpline(const juce::String& sketchId, const std::vector<std::pair<double, double>>& points, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {});
    // Moves one fit point of a spline (index 0 is the first point).
    bool moveSketchSplinePoint(const juce::String& sketchId, const juce::String& splineId, int index, double x, double y, juce::String& error);
    bool setSketchConstruction(const juce::String& sketchId, const juce::StringArray& entityIds, bool construction, juce::String& error);
    // Sketch planes (CadSketchPlanes.cpp). spec: { mode: "free"|"align"|"through-points"|"reference", ... } (see docs/SKETCH_PLANES.md).
    bool createSketchPlane(const juce::var& spec, juce::String& id, juce::String& error);
    bool setSketchPlane(const juce::String& sketchId, const juce::var& spec, juce::String& error);
    juce::var sketchPlaneInfo(const juce::String& sketchId) const;
    bool editSketchGeometry(const juce::String& sketchId, const juce::StringArray& selection,
                            const juce::String& operation, const juce::var& parameters,
                            juce::StringArray& resultIds, juce::String& error);
    // Removes entities and their constraints atomically; dependent rebuild failures roll back.
    bool deleteSketchEntities(const juce::String& sketchId, const juce::StringArray& entityIds, juce::String& error);
    bool setSketchEntityDimension(const juce::String& sketchId, const juce::String& entityId, double value, juce::String& error);
    bool setSketchEntityPosition(const juce::String& sketchId, const juce::String& entityId, double x, double y, juce::String& error);
    bool addSketchConstraint(const juce::String& sketchId, const juce::String& type, const juce::String& firstEntity, const juce::String& secondEntity, double value, juce::String& constraintId, juce::String& error, const juce::String& thirdEntity = {});
    // Order 3: constraint editing. A constraint is removed, or given a new value (length, distance, radius, diameter, angle), as one undoable command; the
    // sketch is re-solved and an edit that cannot be satisfied is refused with nothing changed.
    bool deleteSketchConstraint(const juce::String& sketchId, const juce::String& constraintId, juce::String& error);
    bool setSketchConstraintValue(const juce::String& sketchId, const juce::String& constraintId, double value, juce::String& error);
    // Every constraint with its description, state ("ok", "redundant" or "conflict") and the geometry it acts on, plus the sketch's solve report.
    bool sketchConstraintList(const juce::String& sketchId, juce::var& list, juce::String& error) const;

    // ---- Order 4: parametric dimensions, named parameters and expressions (CadParameters.cpp, docs/SKETCH_PARAMETRIC_DIMENSIONS.md) ----
    // Every call is one undoable command; evaluation, solving and the rebuild of dependent solids are one transaction, so a failure changes nothing.
    const std::vector<CadParameter>& namedParameters() const { return parameters; }
    const CadDisplaySettings& displaySettings() const { return display; }
    bool addParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error);
    bool setParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error);
    bool renameParameter(const juce::String& name, const juce::String& newName, juce::String& error);      // expressions that use it are rewritten
    bool deleteParameter(const juce::String& name, juce::String& error);                                   // refused while anything uses it
    bool setDisplaySettings(const CadDisplaySettings& settings, juce::String& error);
    // { parameters: [{ name, expression, description, value, kind, text, error, usedBy: [...] }], display, ok }. Never changes the document.
    juce::var parameterReport() const;
    // Evaluates an expression against the current parameters without storing it: { ok, value (mm / rad / number), kind, text, error, references }.
    juce::var evaluateExpression(const juce::String& expression, const juce::String& as = {}) const;
    // Adds a dimension. `expression` empty = the current measured value; driving dimensions join the solve, reference ones only measure.
    bool addSketchDimension(const juce::String& sketchId, const juce::String& type, const juce::String& first, const juce::String& second, const juce::String& expression, bool reference, juce::String& dimensionId, juce::String& error);
    bool setDimensionExpression(const juce::String& sketchId, const juce::String& dimensionId, const juce::String& expression, juce::String& error);
    bool setDimensionMode(const juce::String& sketchId, const juce::String& dimensionId, bool driving, juce::String& error);
    bool deleteSketchDimension(const juce::String& sketchId, const juce::String& dimensionId, juce::String& error);
    bool setDimensionLabel(const juce::String& sketchId, const juce::String& dimensionId, double offsetU, double offsetV, juce::String& error);
    // Driving and reference dimensions of a sketch with their current values, expressions, states and display text.
    bool sketchDimensionList(const juce::String& sketchId, juce::var& list, juce::String& error) const;
    // Which dimension kind a pick suggests: "length", "radius", "angle", "pdistance", "linedistance", or empty. `entities` are constraint tokens.
    juce::String suggestDimension(const juce::String& sketchId, const juce::StringArray& tokens) const;
    // Feature properties driven by expressions (Order 5). An empty expression releases the property; featurePropertyList lists what a feature offers.
    bool setFeatureExpression(const juce::String& featureId, const juce::String& property, const juce::String& expression, juce::String& error);
    // Several properties of one feature in ONE transaction (one undo step; any failure rolls all of them back).
    bool setFeatureExpressions(const juce::String& featureId, const std::vector<std::pair<juce::String, juce::String>>& edits, juce::String& error);
    juce::var featurePropertyList(const juce::String& featureId, juce::String& error) const;
    // Degrees of freedom and constraint state of a sketch: { state: fullyConstrained | underConstrained | redundant | conflicting, degreesOfFreedom, redundant: [...], conflicts: [...], summary }.
    bool sketchSolveStatus(const juce::String& sketchId, juce::var& status, juce::String& error) const;
    // Interactive editing; each call is one undoable command.
    // Position and dimension of an entity together (the entity panel's Apply).
    bool editSketchEntity(const juce::String& sketchId, const juce::String& entityId, bool move, double x, double y, bool resize, double value, juce::String& error);
    // Atomically edits both line endpoints, carries their joins, updates an existing length driver and
    // rejects incompatible constraints. Length/direction editors derive these same sketch-local endpoints.
    bool setSketchLineGeometry(const juce::String& sketchId, const juce::String& entityId, double x1, double y1, double x2, double y2, juce::String& error);
    // Moves a point "<entity>:p1|p2|c1|c2". An endpoint carries every endpoint joined to it (coincident constraints,
    // transitively, and endpoints at exactly the same position) and a Bezier endpoint carries its control point;
    // a rectangle corner reshapes the rectangle about the opposite corner. Refused if constraints cannot hold.
    bool moveSketchPoint(const juce::String& sketchId, const juce::String& pointRef, double x, double y, juce::String& error);
    // Splits a line at the point of it nearest (x, y): the line keeps its id up to the new vertex, a new line
    // continues to the old end, joined by a coincident constraint. The split line's own orientation/length
    // constraints are removed and named in `removed`; a split rectangle becomes a polygon.
    bool insertSketchVertex(const juce::String& sketchId, const juce::String& lineId, double x, double y, juce::String& newLineId, juce::StringArray& removed, juce::String& error);
    bool addSketchBezier(const juce::String& sketchId, double x1, double y1, double cx1, double cy1, double cx2, double cy2, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {});
    // Tangent (G1) join at one end of a Bezier: its control point at that end is turned onto the direction of the
    // segment connected there, keeping the handle length. A one-time edit, not a persistent constraint.
    bool smoothSketchJoint(const juce::String& sketchId, const juce::String& bezierId, const juce::String& end, juce::String& error);
    bool createExtrude(const juce::String& sketchId, double depth, bool reverse, juce::String& id, juce::String& error);
    bool createRevolve(const juce::String& sketchId, const CadRevolveParameters&, juce::String& id, juce::String& error);
    bool updateRevolve(const juce::String& id, const juce::String& sketchId, const CadRevolveParameters&, juce::String& error);
    juce::var latheCommand(const juce::var& args);
    juce::var latheContours(const juce::String& sketchId) const;
    std::shared_ptr<const CadRenderSnapshot> lathePreview(const juce::var&, juce::var& result, juce::String& error) const;
    bool revolveAxis(const juce::String& sketchId, const CadRevolveParameters&, gp_Pnt&, gp_Dir&, juce::String& error) const;
    juce::var chamferCommand(const juce::var& args);
    juce::var holeCommand(const juce::var& args);
    juce::var replicationCommand(const juce::String& type, const juce::var& args);
    juce::var modelingCommand(const juce::String& type,const juce::var& args);
    std::shared_ptr<const CadRenderSnapshot> modelingPreview(const juce::String& type,const juce::var&,juce::var& result,juce::String& error) const;
    std::shared_ptr<const CadRenderSnapshot> replicationPreview(const juce::String& type, const juce::var&, juce::var& result, juce::String& error) const;
    // Parametric gears (CadGearCommands.cpp). cad_gear: one gear feature through modelingCommand("gear") plus
    // derived dimensions and pair status. cad_gear_pair: plan/preview/create/update/check/couple/unpair a
    // compatible external spur pair; create and update are single undoable transactions.
    juce::var gearCommand(const juce::var& args);
    juce::var gearPairCommand(const juce::var& args);
    // Parametric DIN-rail system (CadDinCommands.cpp): rail, module bottom, clip and friction screw features, and modules.
    juce::var dinCommand(const juce::var& args);
    // Parametric T-slot structural system (CadTSlotCommands.cpp): rails, connectors and their materials.
    juce::var tslotCommand(const juce::var& args);
    // Construction references (CadConstruction.cpp): document-owned points, axes, coordinate systems and planes, plus
    // reference-based move/rotate/align/mirror/scale. Each mutation is one undoable command.
    const std::vector<CadConstructionRef>& constructionData() const { return constructionRefs; }
    const CadConstructionRef* findConstruction(const juce::String& id) const;
    CadResolvedRef resolveConstruction(const juce::String& id) const;
    juce::var constructionToJson(const CadConstructionRef&) const;
    juce::var referenceCommand(const juce::var& args);
    juce::var transformCommand(const juce::var& args);
    std::vector<CadSnapPoint> snapPoints(const juce::String& bodyId) const;   // body or occurrence id, world millimetres
    bool transformBody(const juce::String& id, const gp_Trsf& delta, juce::String& error);   // rigid placement change of a body or occurrence
    juce::var gearPairStatus(const juce::String& gearId) const;
    // Current pair definition (cad_gear_pair parameters) of the pair containing gearId; void when unpaired.
    juce::var gearPairParameters(const juce::String& gearId) const;
    std::shared_ptr<const CadRenderSnapshot> gearPairPreview(const juce::var& args, juce::var& result, juce::String& error) const;
    std::shared_ptr<const CadRenderSnapshot> chamferPreview(const juce::var& args, juce::var& result, juce::String& error) const;
    bool createCut(const juce::String& sketchId, const juce::String& targetFeatureId, double depth, bool throughAll, bool reverse, juce::String& id, juce::String& error);
    bool createFillet(const juce::String& targetFeatureId, const std::vector<int>& edgeIndices, double radius, juce::String& id, juce::String& error);
    bool updateFillet(const juce::String& id, const juce::String& targetFeatureId, const std::vector<int>& edgeIndices, double radius, juce::String& error);
    std::vector<int> filletEdgeIndices(const juce::String& id) const;
    bool setPlacement(const juce::String& id, double x, double y, double z, double rx, double ry, double rz, juce::String& error);
    bool setDimensions(const juce::String& id, double width, double depth, double height, double radius, juce::String& error);
    bool booleanOp(const juce::String& kind, const juce::String& first, const juce::String& second, juce::String& id, juce::String& error);
    bool rename(const juce::String& id, const juce::String& name, juce::String& error);
    bool setVisible(const juce::String& id, bool visible, juce::String& error);
    bool setVisibility(const juce::StringArray& ids, bool visible, juce::String& error);   // several features, one undoable command
    bool isolateFeatures(const juce::StringArray& keep, juce::String& error);   // show these, hide all others, one undoable command
    bool remove(const juce::String& id, juce::String& error);
    bool createInstance(const juce::String& featureId, const juce::String& name, juce::String& id, juce::String& error);
    bool setInstancePlacement(const juce::String& id, const CadFrame& placement, juce::String& error);
    bool removeInstance(const juce::String& id, juce::String& error);
    bool renameMechanical(const juce::String& id, const juce::String& name, juce::String& error);
    bool createJoint(const CadJointRequest& request, juce::String& id, juce::String& error);
    bool updateJoint(const juce::String& id, const CadJointRequest& request, juce::String& error);
    bool removeJoint(const juce::String& id, juce::String& error);
    bool setJointMapping(const CadSignalMapping& mapping, juce::String& error);
    bool removeJointMapping(const juce::String& jointId, juce::String& error);
    bool setInstanceGrounded(const juce::String& id, bool grounded, juce::String& error);
    bool setJointRole(const juce::String& jointId, const juce::String& role, double lockValue, bool enforceLimits, juce::String& error);
    bool createCoupling(const CadCoupling& coupling, juce::String& id, juce::String& error);
    bool updateCoupling(const juce::String& id, const CadCoupling& coupling, juce::String& error);
    bool removeCoupling(const juce::String& id, juce::String& error);
    // IK task definitions are authored data: one undoable transaction each. Targets without an id get one.
    bool createIkTask(const CadIkTask& task, juce::String& id, juce::String& error);
    bool updateIkTask(const juce::String& id, const CadIkTask& task, juce::String& error);
    bool removeIkTask(const juce::String& id, juce::String& error);
    // Physical materials (CadMaterials.h). Each call is one undoable document command; none changes geometry.
    bool createMaterial(const CadMaterial& definition, juce::String& id, juce::String& error);
    bool updateMaterial(const juce::String& id, const CadMaterial& definition, juce::String& error);   // id kept, revision advances
    bool removeMaterial(const juce::String& id, bool clearAssignments, juce::String& error);            // refused while assigned unless clearAssignments
    bool assignMaterial(const juce::String& featureId, const juce::String& materialId, juce::String& error);
    bool clearMaterialAssignment(const juce::String& featureId, juce::String& error);
    // Appearance colour (default colour of a CAD part; independent of its material) and the manufacturing layout
    // (mfg:: records, separate from the CAD model). Each call is one undoable command that does not rebuild geometry.
    bool setAppearanceColour(const juce::String& featureId, std::optional<juce::uint32> argb, juce::String& error);   // empty clears
    // Several appearance changes as ONE undoable command (an empty optional clears that part's colour).
    bool setAppearanceColours(const std::map<juce::String, std::optional<juce::uint32>>& changes, juce::String& error);
    bool setManufacturingLayout(const mfg::Layout& layout, juce::String& error);
    // Presentation (exploded views): authored display data in its own container; one undoable command per change,
    // no geometry rebuild, never alters placements, joints or exports.
    bool setPresentation(const pres::PresentationData& next, juce::String& error);
    const pres::PresentationData& presentationData() const { return presentation; }
    std::uint64_t presentationRevision() const { return presentationSerial; }
    const mfg::ManufacturingData& manufacturingData() const { return manufacturing; }
    std::uint64_t manufacturingRevision() const { return manufacturingSerial; }   // advances on every colour or layout change, undo, redo and load
    bool createStock(const CadSheetStock&, juce::String& id, juce::String& error);
    bool updateStock(const juce::String& id, const CadSheetStock&, juce::String& error);
    bool removeStock(const juce::String& id, juce::String& error);
    bool setDefaultStock(const juce::String& id, juce::String& error); // empty clears
    bool importMaterial(const CadMaterial&, const juce::String& featureId, juce::String& id, juce::String& error);
    bool importStock(const CadSheetStock&, const CadMaterial&, bool selectDefault, juce::String& id, juce::String& error);
    // Structural analysis cases (CadAnalysisCases.h): definitions only, one undoable command each. Create and update
    // refuse cases whose references do not resolve now; later breakage is reported by analysis::referenceProblems.
    bool createAnalysisCase(const CadAnalysisCase& definition, juce::String& id, juce::String& error);
    bool updateAnalysisCase(const juce::String& id, const CadAnalysisCase& definition, juce::String& error);   // id kept, revision advances
    bool removeAnalysisCase(const juce::String& id, juce::String& error);
    bool undo(juce::String& error);
    bool redo(juce::String& error);
    bool save(const juce::File& file, juce::String& error);
    bool load(const juce::File& file, juce::String& error);
    bool exportJson(const juce::File& file, juce::String& error) const;
    bool makeRepresentativeReference(const juce::String& featureId, CadPersistentReference& reference, juce::String& error);
    bool resolveReference(const CadPersistentReference& reference, juce::String& error) const;
    bool referenceWorld(const juce::String& instanceId, gp_Trsf& world, juce::String& error) const;

    // Fixtures may explicitly display a referenced hidden body without changing source visibility.
    std::shared_ptr<const CadRenderSnapshot> snapshot(bool includeHidden = false) const;
    // Maps a body's evaluated shape (which already carries its authored placement) onto an instance of it whose
    // frame is instanceWorld. Shared by the runtime pose and export so each placement is applied exactly once.
    gp_Trsf instanceShapeTransform(const juce::String& featureId, const gp_Trsf& instanceWorld) const;
    const std::vector<CadFeature>& features() const { return items; }
    const CadFeature* find(const juce::String& id) const;
    const CadSketch* findSketch(const juce::String& id) const;
    const std::vector<CadSketch>& sketchData() const { return sketches; }
    const CadMechanics& mechanicsData() const { return mechanics; }
    const CadMaterials& materialsData() const { return materials; }
    const CadSheetStocks& stocksData() const { return sheetStocks; }
    const CadAnalysisCases& analysisData() const { return analysisCases; }
    const std::optional<kit::CadCraftKitMetadata>& kitData() const { return kitMetadata; }
    bool setKitMetadata(const kit::CadCraftKitMetadata& meta, juce::String& error);
    // Djehuti Engine asset ids linked to glTF/GLB export scopes (CadEngineAsset.h). One undoable command each; an
    // empty assetId removes the link. Exports read these in exporting::plan; nothing else changes.
    const CadEngineAssetLinks& engineAssetLinksData() const { return engineAssetLinks; }
    bool setEngineAssetLink(const juce::String& scope, const juce::String& assetId, juce::String& error);
    juce::var componentData() const;
    const juce::var* componentFor(const juce::String& feature) const;
    bool insertComponent(const juce::var& record,const CadFrame& placement,juce::String& instance,juce::String& error);
    // Multi-part component: one definition and occurrence per part, the first (or joint parent) part grounded, and the
    // record's joint between parts, all in one undoable transaction. instance is the grounded part's occurrence.
    bool insertComponentAssembly(const juce::var& record,const CadFrame& placement,juce::String& instance,juce::String& error);
    bool updateCraftStock(const juce::String& feature, const juce::var& geometry, juce::String& error);
    bool addCraftCut(const juce::String& feature, const juce::var& cutSpec, juce::String& error);
    bool clearCraftCuts(const juce::String& feature, juce::String& error);
    bool alignInstances(const juce::String& targetInstance, const juce::String& sourceInstance, const juce::String& alignType, const juce::var& options, juce::String& error);
    bool createAssemblyGroup(const juce::String& name, const std::vector<juce::String>& instanceIds, juce::String& groupId, juce::String& error);
    bool addToAssemblyGroup(const juce::String& groupId, const std::vector<juce::String>& instanceIds, juce::String& error);
    bool removeFromAssemblyGroup(const juce::String& groupId, const std::vector<juce::String>& instanceIds, juce::String& error);
    bool moveAssemblyGroup(const juce::String& groupId, const CadFrame& deltaPlacement, juce::String& error);
    bool createBondedJoint(const CadBondedJoint& spec, juce::String& jointId, juce::String& error);
    bool updateBondedJoint(const juce::String& jointId, const CadBondedJoint& spec, juce::String& error);
    bool removeBondedJoint(const juce::String& jointId, juce::String& error);
    bool reevaluateBondedJoints(juce::String& error);
    bool moveBondedGroup(const juce::String& instanceId, const CadFrame& deltaPlacement, juce::String& error);
    juce::var adhesiveBom() const;
    juce::var generateCutList() const;
    std::uint64_t revision() const { return documentRevision; }
    // Changes on every New and Open (never reused within a process), unlike revision numbers that undo can restore.
    std::uint64_t documentInstance() const { return instanceId; }
    bool modified() const { return dirty; }
    void markSaved() { savedState = serialize(); dirty = false; }
    void setFile(const juce::File& file) { documentFile = file; }
    juce::File file() const { return documentFile; }

public:
    struct CadTopologyEvolution
    {
        juce::String featureId;
        std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> generated;
        std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> modified;
        std::vector<TopoDS_Shape> deleted;
    };

private:
    bool mutate(std::function<bool(juce::String&)> action, juce::String& error);
    bool mutateManufacturing(std::function<bool(mfg::ManufacturingData&, juce::String&)> action, juce::String& error);
    bool restoreManufacturingFromOCAF(juce::String& error);
    bool restorePresentationFromOCAF(juce::String& error);
    bool rebuild(juce::String& error);
    TopoDS_Shape evaluate(const juce::String& id, juce::String& error, juce::StringArray& active, CadFaceOrigins* origins = nullptr);
    TopoDS_Shape place(const TopoDS_Shape& source, const CadFeature& feature, CadFaceOrigins* origins = nullptr) const;
    gp_Trsf placement(const CadFeature& feature) const;
    bool resolveSketchFrame(const CadSketch& sketch, CadSketchFrame& frame, juce::String& error, juce::StringArray& active);
    // CadSketchPlanes.cpp: the frame of a placed plane (CUSTOM / REF); adjustFrame applies the offset and spin of a FACE or REF sketch.
    bool resolvePlacedFrame(const CadSketch& sketch, CadSketchFrame& frame, juce::String& error) const;
    static void adjustFrame(CadSketchFrame& frame, double offset, double spinDegrees);
    // CadSketchPlanes.cpp: the plane a specification describes, as a new sketch's plane fields (nothing is created).
    bool planeFromSpec(const juce::var& spec, CadSketch& plane, juce::String& error);
    bool supportFace(const CadFeature& feature, const juce::String& token, TopoDS_Face& face, juce::String& error) const;
    juce::String serialize() const;
    bool deserialize(const juce::String& json, juce::String& error);
    juce::String serializeSketches() const;
    juce::String serializeParameters() const;
    bool deserializeParameters(const juce::var& data, juce::String& error);
    bool restoreParametersFromOCAF(juce::String& error);
    // Evaluates every parameter in dependency order (a parameter is evaluated after everything it uses; ties keep definition order).
    struct ParameterValue { expr::Quantity quantity; bool ok = false; juce::String error; };
    bool evaluateParameters(const std::vector<CadParameter>& list, std::map<juce::String, ParameterValue>& values, juce::StringArray& order) const;
    // Re-evaluates every dimension expression with the current parameters and re-solves the sketches whose values changed. Used inside mutate().
    bool applyParameters(juce::String& error);
    bool applyFeatureExpressions(const std::map<juce::String, ParameterValue>& values, juce::String& error);
    // Numeric edits through the older feature commands replace the number, so the expression of any property they changed is released (inside mutate).
    void releaseEditedFeatureExpressions(const CadFeature& before);
    bool evaluateDimension(const CadSketchConstraint& c, const std::map<juce::String, ParameterValue>& values, double& value, juce::String& error) const;
    bool deserializeSketches(const juce::String& json, juce::String& error);
    bool restoreMechanicsFromOCAF(juce::String& error);
    bool restoreMaterialsFromOCAF(juce::String& error);
    bool restoreStocksFromOCAF(juce::String& error);
    bool restoreAuthoredFromOCAF(juce::String& error);
    bool restoreAnalysisFromOCAF(juce::String& error);
    bool restoreKitFromOCAF(juce::String& error);
    bool restoreEngineAssetsFromOCAF(juce::String& error);
    bool readComponentData(const juce::var&,juce::String& error);
    bool restoreComponentsFromOCAF(juce::String& error);
    void writeComponentsToOCAF();
    bool materialAssignmentsResolve(juce::String& error) const;
    bool loadFile(const juce::File& file, juce::String& error);
    bool jointFramesFromRequest(const CadJointRequest& request, CadJoint& joint, juce::String& error) const;
    CadSketch* mutableSketch(const juce::String& id);
    void registerSketchSymmetry(CadSketch&,const juce::StringArray&);
    bool updateSketchMirrors(CadSketch&,juce::String&) const;
    bool solveSketch(CadSketch& sketch, juce::String& error) const;
    // The sketches as they were when the edit in progress began (set by mutate), so the solver can tell what the edit moved.
    const std::vector<CadSketch>* sketchBaseline = nullptr;
    bool validateSketch(const CadSketch& sketch, juce::String& error) const;
    bool sketchProfiles(const CadSketch& sketch, const CadSketchFrame& frame, std::vector<TopoDS_Face>& faces, juce::String& error, std::vector<std::pair<TopoDS_Shape, juce::String>>* edgeEntities = nullptr) const;
    TopoDS_Shape extrudeSketch(const CadSketch& sketch, const CadSketchFrame& frame, double depth, bool reverse, juce::String& error, CadFaceOrigins* origins = nullptr, const juce::String& owner = {}) const;
    TopoDS_Shape revolveSketch(const CadFeature&, const CadSketch&, const CadSketchFrame&, CadFaceOrigins&, juce::String& error);
    // Order 6: face-local (u,v) of the sketch entity a hole references, via the solved sketch and the hole support frame.
    bool holeSketchCentre(const CadHoleParameters& p, const CadSketchFrame& support, double& u, double& v, juce::String& error, juce::StringArray& active);
    bool holeSupport(const juce::String& target, const juce::String& face, CadSketchFrame&, TopoDS_Face&, juce::String& error, juce::StringArray& active);
    TopoDS_Shape drillShape(const CadFeature&, const TopoDS_Shape& target, const CadFaceOrigins&, CadFaceOrigins&, juce::String& error, juce::StringArray& active);
    TopoDS_Shape replicateShape(const CadFeature&, CadFaceOrigins&, juce::String& error, juce::StringArray& active);
    bool replicationEdge(const CadFeature&, const juce::String& reference, gp_Pnt& origin, gp_Dir& direction, bool axis, juce::String& error) const;
    bool modelingEdge(const CadFeature&,const juce::String&,TopoDS_Edge&,juce::String& error) const;
    TopoDS_Wire modelingPath(const juce::var&,const CadSketchFrame* overrideFrame,juce::String&,juce::StringArray& active);
    bool modelingSection(const juce::String&,TopoDS_Face&,CadSketchFrame&,juce::String&,juce::StringArray& active);
    TopoDS_Shape evaluateModeling(const CadFeature&,CadFaceOrigins&,juce::String&,juce::StringArray& active,bool surfaceOutput=false);
    TopoDS_Shape evaluateText(const CadFeature&,CadFaceOrigins&,juce::String&,juce::StringArray& active);
    TopoDS_Shape evaluateSurface(const CadFeature&,CadFaceOrigins&,juce::String&,juce::StringArray& active);
    bool surfaceCutTool(const juce::var& reference,TopoDS_Shape& shape,CadFaceOrigins& names,juce::String& error,juce::StringArray& active);
    bool splitRegionAnchors(const juce::var& parameters,juce::Array<juce::var>& anchors,juce::String& error) const;
    bool modelingProfile(const juce::String&,TopoDS_Wire&,CadSketchFrame&,juce::String&,juce::StringArray&);
    juce::var gearPairRequest(const CadFeature& a, const CadFeature& b) const;
    bool constructionSource(const juce::String& id, gp_Trsf& frame, gp_Trsf& shapeTransform, const CadFeature*& feature, juce::String& why) const;
    CadResolvedRef resolveConstructionImpl(const CadConstructionRef&, juce::StringArray visiting) const;
    bool buildConstruction(const juce::var& definition, const CadConstructionRef* existing, CadConstructionRef& out, juce::String& error) const;
    bool applyRigidDelta(const juce::String& id, const gp_Trsf& delta, juce::String& error);
    bool restoreConstructionFromOCAF(juce::String& error);
    std::vector<CadConstructionRef> constructionRefs;
    bool applyGearPair(const gear::PairPlan&, const juce::String& existingA, const juce::String& existingB, juce::var& reply, juce::String& error);
    bool gearShaft(const CadFeature& gearFeature, const juce::String& instanceId, gp_Pnt& origin, gp_Dir& axis) const;
    bool surfaceInput(const juce::String&,const juce::String&,TopoDS_Shape&,CadFaceOrigins&,juce::String&,juce::StringArray&);
    static CadSketchFrame originPlaneFrame(const CadSketch& sketch);
    void initializeOCAF();
    bool syncOCAFFromItems(juce::String& error);
    // Reads the feature definitions back from OCAF (authoritative). When every definition equals one in
    // `evaluated` (same order), that evaluated geometry and its face names are reused instead of rebuilding.
    bool syncItemsFromOCAF(juce::String& error, const std::vector<CadFeature>* evaluated = nullptr);
    bool saveNative(const juce::File& file, juce::String& error);
    bool loadNative(const juce::File& file, juce::String& error);
    void invalidate();
    static juce::String newId(const char* prefix, int number);

    std::vector<CadFeature> items;
    std::vector<CadSketch> sketches;
    std::map<juce::String, CadSketchFrame> sketchFrames;   // derived on rebuild
    CadMechanics mechanics;
    CadMaterials materials;
    mfg::ManufacturingData manufacturing;
    std::uint64_t manufacturingSerial = 0;
    pres::PresentationData presentation;
    std::uint64_t presentationSerial = 0;
    std::vector<CadParameter> parameters;
    std::vector<CadFeatureExpression> featureExpressions;
    juce::String forcedSketch;   // applyParameters re-solves this sketch even when no expression value changed
    CadDisplaySettings display;
    CadSheetStocks sheetStocks;
    CadAnalysisCases analysisCases;
    std::optional<kit::CadCraftKitMetadata> kitMetadata;
    CadEngineAssetLinks engineAssetLinks;
    std::vector<CadComponentDefinition> componentDefinitions;
    static constexpr int componentContainerTag=9;
    std::vector<CadPersistentReference> references;
    std::vector<CadTopologyEvolution> operationHistory;
    Handle(TDocStd_Application) ocafApplication;
    Handle(TDocStd_Document) ocafDocument;
    std::uint64_t documentRevision = 0;
    std::uint64_t instanceId = 0;
    int nextNumber = 1;
    juce::String savedState;
    bool dirty = false;
    juce::File documentFile;
    mutable std::shared_ptr<CadRenderSnapshot> cachedSnapshot;
    mutable std::uint64_t cachedRevision = 0;
    // Results of the rebuild pass in progress (feature id -> placed shape and face origins). Each feature is
    // evaluated once per pass however many features consume it; null outside rebuild().
    struct EvaluatedFeature { TopoDS_Shape shape; CadFaceOrigins origins; };
    std::map<juce::String, EvaluatedFeature>* evaluationPass = nullptr;
    // Evaluated features kept across rebuilds. An entry is reused only while its signature (the feature's exact
    // definition plus, recursively, its operands, the sketches it uses and face-sketch supports) is unchanged, so
    // any upstream edit invalidates every dependent. Derived data only; OCAF stays authoritative.
    struct CachedFeature { juce::String signature; TopoDS_Shape shape; CadFaceOrigins origins; std::vector<CadTopologyEvolution> history; };
    std::map<juce::String, CachedFeature> geometryCache;
    std::map<juce::String, juce::String>* signaturePass = nullptr;
    juce::String geometrySignature(const juce::String& id, juce::StringArray& visiting) const;
    juce::String sketchSignature(const juce::String& sketchId, juce::StringArray& visiting) const;
};

class CadCommandService
{
public:
    bool sketchSymmetryCommand(const juce::String& id,const juce::var& args,juce::String& error){return model.sketchSymmetryCommand(id,args,error);}
    juce::var sketchSymmetryState(const juce::String& id) const{return model.sketchSymmetryState(id);}
    bool setSketchReferences(const juce::String& sketchId,const juce::StringArray& ids,juce::String& error){return model.setSketchReferences(sketchId,ids,error);}
    CadDocument& document() { return model; }
    const CadDocument& document() const { return model; }
    bool newDocument();
    bool createBox(double w, double d, double h, juce::String& id, juce::String& error);
    bool createCylinder(double radius, double height, juce::String& id, juce::String& error);
    bool createSketch(const juce::String& plane, double offset, juce::String& id, juce::String& error) { return model.createSketch(plane, offset, id, error); }
    bool createFaceSketch(const juce::String& featureId, const juce::String& faceToken, juce::String& id, juce::String& error) { return model.createFaceSketch(featureId, faceToken, id, error); }
    bool listFaces(const juce::String& featureId, std::vector<CadFaceInfo>& faces, juce::String& error) const { return model.listFaces(featureId, faces, error); }
    bool describeFace(const juce::String& featureId, int faceIndex, CadFaceInfo& face, juce::String& error) const { return model.describeFace(featureId, faceIndex, face, error); }
    bool describeEdge(const juce::String& featureId, int edgeIndex, juce::String& description, juce::String& error) const { return model.describeEdge(featureId, edgeIndex, description, error); }
    // [{ index, name (persistent face token, or "" if none), planar, normal [x,y,z], centre [x,y,z] mm, area mm2 }]
    bool listFacesJson(const juce::String& featureId, juce::String& json, juce::String& error) const;
    bool addSketchLine(const juce::String& sketchId, double x1, double y1, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {}) { return model.addSketchLine(sketchId, x1, y1, x2, y2, entityId, error, firstConnection, secondConnection); }
    bool addSketchRectangle(const juce::String& sketchId, double x, double y, double width, double height, juce::String& groupId, juce::String& error) { return model.addSketchRectangle(sketchId, x, y, width, height, groupId, error); }
    bool addSketchCircle(const juce::String& sketchId, double x, double y, double radius, juce::String& entityId, juce::String& error) { return model.addSketchCircle(sketchId, x, y, radius, entityId, error); }
    bool deleteSketchEntities(const juce::String& sketchId, const juce::StringArray& entityIds, juce::String& error) { return model.deleteSketchEntities(sketchId, entityIds, error); }
    bool setSketchEntityDimension(const juce::String& sketchId, const juce::String& entityId, double value, juce::String& error) { return model.setSketchEntityDimension(sketchId, entityId, value, error); }
    bool setSketchEntityPosition(const juce::String& sketchId, const juce::String& entityId, double x, double y, juce::String& error) { return model.setSketchEntityPosition(sketchId, entityId, x, y, error); }
    bool addSketchConstraint(const juce::String& sketchId, const juce::String& type, const juce::String& firstEntity, const juce::String& secondEntity, double value, juce::String& constraintId, juce::String& error, const juce::String& thirdEntity = {}) { return model.addSketchConstraint(sketchId, type, firstEntity, secondEntity, value, constraintId, error, thirdEntity); }
    bool deleteSketchConstraint(const juce::String& sketchId, const juce::String& constraintId, juce::String& error) { return model.deleteSketchConstraint(sketchId, constraintId, error); }
    bool setSketchConstraintValue(const juce::String& sketchId, const juce::String& constraintId, double value, juce::String& error) { return model.setSketchConstraintValue(sketchId, constraintId, value, error); }
    bool sketchConstraintList(const juce::String& sketchId, juce::var& list, juce::String& error) const { return model.sketchConstraintList(sketchId, list, error); }
    // Order 4: parameters, expressions and dimensions (see CadDocument)
    const std::vector<CadParameter>& namedParameters() const { return model.namedParameters(); }
    const CadDisplaySettings& displaySettings() const { return model.displaySettings(); }
    bool addParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error) { return model.addParameter(name, expression, description, error); }
    bool setParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error) { return model.setParameter(name, expression, description, error); }
    bool renameParameter(const juce::String& name, const juce::String& newName, juce::String& error) { return model.renameParameter(name, newName, error); }
    bool deleteParameter(const juce::String& name, juce::String& error) { return model.deleteParameter(name, error); }
    bool setDisplaySettings(const CadDisplaySettings& settings, juce::String& error) { return model.setDisplaySettings(settings, error); }
    juce::var parameterReport() const { return model.parameterReport(); }
    juce::var evaluateExpression(const juce::String& expression, const juce::String& as = {}) const { return model.evaluateExpression(expression, as); }
    bool addSketchDimension(const juce::String& sketchId, const juce::String& type, const juce::String& first, const juce::String& second, const juce::String& expression, bool reference, juce::String& dimensionId, juce::String& error) { return model.addSketchDimension(sketchId, type, first, second, expression, reference, dimensionId, error); }
    bool setDimensionExpression(const juce::String& sketchId, const juce::String& dimensionId, const juce::String& expression, juce::String& error) { return model.setDimensionExpression(sketchId, dimensionId, expression, error); }
    bool setDimensionMode(const juce::String& sketchId, const juce::String& dimensionId, bool driving, juce::String& error) { return model.setDimensionMode(sketchId, dimensionId, driving, error); }
    bool deleteSketchDimension(const juce::String& sketchId, const juce::String& dimensionId, juce::String& error) { return model.deleteSketchDimension(sketchId, dimensionId, error); }
    bool setDimensionLabel(const juce::String& sketchId, const juce::String& dimensionId, double offsetU, double offsetV, juce::String& error) { return model.setDimensionLabel(sketchId, dimensionId, offsetU, offsetV, error); }
    bool sketchDimensionList(const juce::String& sketchId, juce::var& list, juce::String& error) const { return model.sketchDimensionList(sketchId, list, error); }
    juce::String suggestDimension(const juce::String& sketchId, const juce::StringArray& tokens) const { return model.suggestDimension(sketchId, tokens); }
    bool setFeatureExpression(const juce::String& featureId, const juce::String& property, const juce::String& expression, juce::String& error) { return model.setFeatureExpression(featureId, property, expression, error); }
    bool setFeatureExpressions(const juce::String& featureId, const std::vector<std::pair<juce::String, juce::String>>& edits, juce::String& error) { return model.setFeatureExpressions(featureId, edits, error); }
    juce::var featurePropertyList(const juce::String& featureId, juce::String& error) const { return model.featurePropertyList(featureId, error); }
    bool sketchSolveStatus(const juce::String& sketchId, juce::var& status, juce::String& error) const { return model.sketchSolveStatus(sketchId, status, error); }
    bool addSketchPoint(const juce::String& s, double x, double y, juce::String& id, juce::String& error) { return model.addSketchPoint(s, x, y, id, error); }
    bool addSketchArc(const juce::String& s, double cx, double cy, double x1, double y1, double x2, double y2, juce::String& id, juce::String& error) { return model.addSketchArc(s, cx, cy, x1, y1, x2, y2, id, error); }
    bool addSketchArcThrough(const juce::String& s, double x1, double y1, double xm, double ym, double x2, double y2, juce::String& id, juce::String& error) { return model.addSketchArcThrough(s, x1, y1, xm, ym, x2, y2, id, error); }
    bool addSketchPolygon(const juce::String& s, double cx, double cy, int sides, double radius, double rotation, juce::String& group, juce::String& error) { return model.addSketchPolygon(s, cx, cy, sides, radius, rotation, group, error); }
    bool addSketchSlot(const juce::String& s, double x1, double y1, double x2, double y2, double width, juce::String& group, juce::String& error) { return model.addSketchSlot(s, x1, y1, x2, y2, width, group, error); }
    bool addSketchSpline(const juce::String& s, const std::vector<std::pair<double, double>>& points, juce::String& id, juce::String& error) { return model.addSketchSpline(s, points, id, error); }
    bool moveSketchSplinePoint(const juce::String& s, const juce::String& spline, int index, double x, double y, juce::String& error) { return model.moveSketchSplinePoint(s, spline, index, x, y, error); }
    bool setSketchConstruction(const juce::String& s, const juce::StringArray& ids, bool construction, juce::String& error) { return model.setSketchConstruction(s, ids, construction, error); }
    bool createSketchPlane(const juce::var& spec, juce::String& id, juce::String& error) { return model.createSketchPlane(spec, id, error); }
    bool setSketchPlane(const juce::String& s, const juce::var& spec, juce::String& error) { return model.setSketchPlane(s, spec, error); }
    juce::var sketchPlaneInfo(const juce::String& s) const { return model.sketchPlaneInfo(s); }
    bool editSketchEntity(const juce::String& sketchId, const juce::String& entityId, bool move, double x, double y, bool resize, double value, juce::String& error) { return model.editSketchEntity(sketchId, entityId, move, x, y, resize, value, error); }
    bool setSketchLineGeometry(const juce::String& sketchId, const juce::String& entityId, double x1, double y1, double x2, double y2, juce::String& error) { return model.setSketchLineGeometry(sketchId, entityId, x1, y1, x2, y2, error); }
    bool moveSketchPoint(const juce::String& sketchId, const juce::String& pointRef, double x, double y, juce::String& error) { return model.moveSketchPoint(sketchId, pointRef, x, y, error); }
    bool insertSketchVertex(const juce::String& sketchId, const juce::String& lineId, double x, double y, juce::String& newLineId, juce::StringArray& removed, juce::String& error) { return model.insertSketchVertex(sketchId, lineId, x, y, newLineId, removed, error); }
    bool addSketchBezier(const juce::String& sketchId, double x1, double y1, double cx1, double cy1, double cx2, double cy2, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection = {}, const juce::String& secondConnection = {}) { return model.addSketchBezier(sketchId, x1, y1, cx1, cy1, cx2, cy2, x2, y2, entityId, error, firstConnection, secondConnection); }
    bool smoothSketchJoint(const juce::String& sketchId, const juce::String& bezierId, const juce::String& end, juce::String& error) { return model.smoothSketchJoint(sketchId, bezierId, end, error); }
    bool createExtrude(const juce::String& sketchId, double depth, bool reverse, juce::String& id, juce::String& error) { return model.createExtrude(sketchId, depth, reverse, id, error); }
    bool createRevolve(const juce::String& sketchId, const CadRevolveParameters& p, juce::String& id, juce::String& error) { return model.createRevolve(sketchId, p, id, error); }
    bool updateRevolve(const juce::String& id, const juce::String& sketchId, const CadRevolveParameters& p, juce::String& error) { return model.updateRevolve(id, sketchId, p, error); }
    juce::var revolveCommand(const juce::var& args);
    juce::var latheCommand(const juce::var& args) { return model.latheCommand(args); }
    juce::var chamferCommand(const juce::var& args) { return model.chamferCommand(args); }
    juce::var holeCommand(const juce::var& args) { return model.holeCommand(args); }
    juce::var replicationCommand(const juce::String& type, const juce::var& args) { return model.replicationCommand(type,args); }
    juce::var modelingCommand(const juce::String& type,const juce::var& args) { return model.modelingCommand(type,args); }
    juce::var gearCommand(const juce::var& args) { return model.gearCommand(args); }
    juce::var dinCommand(const juce::var& args) { return model.dinCommand(args); }
    juce::var tslotCommand(const juce::var& args) { return model.tslotCommand(args); }
    juce::var gearPairCommand(const juce::var& args) { return model.gearPairCommand(args); }
    juce::var referenceCommand(const juce::var& args) { return model.referenceCommand(args); }
    juce::var transformCommand(const juce::var& args) { return model.transformCommand(args); }
    bool createCut(const juce::String& sketchId, const juce::String& targetFeatureId, double depth, bool throughAll, bool reverse, juce::String& id, juce::String& error) { return model.createCut(sketchId, targetFeatureId, depth, throughAll, reverse, id, error); }
    bool createFillet(const juce::String& targetFeatureId, const std::vector<int>& edgeIndices, double radius, juce::String& id, juce::String& error) { return model.createFillet(targetFeatureId, edgeIndices, radius, id, error); }
    bool updateFillet(const juce::String& id, const juce::String& targetFeatureId, const std::vector<int>& edgeIndices, double radius, juce::String& error) { return model.updateFillet(id, targetFeatureId, edgeIndices, radius, error); }
    std::vector<int> filletEdgeIndices(const juce::String& id) const { return model.filletEdgeIndices(id); }
    bool setPlacement(const juce::String& id, double x, double y, double z, double rx, double ry, double rz, juce::String& error);
    bool setDimensions(const juce::String& id, double w, double d, double h, double radius, juce::String& error);
    bool booleanOp(const juce::String& kind, const juce::String& a, const juce::String& b, juce::String& id, juce::String& error);
    bool rename(const juce::String& id, const juce::String& name, juce::String& error) { return model.rename(id, name, error); }
    bool setVisible(const juce::String& id, bool value, juce::String& error) { return model.setVisible(id, value, error); }
    bool setVisibility(const juce::StringArray& ids, bool value, juce::String& error) { return model.setVisibility(ids, value, error); }
    bool isolateFeatures(const juce::StringArray& keep, juce::String& error) { return model.isolateFeatures(keep, error); }
    bool remove(const juce::String& id, juce::String& error) { return model.remove(id, error); }
    bool createInstance(const juce::String& featureId, const juce::String& name, juce::String& id, juce::String& error) { return model.createInstance(featureId, name, id, error); }
    bool setInstancePlacement(const juce::String& id, const CadFrame& placement, juce::String& error) { return model.setInstancePlacement(id, placement, error); }
    bool addCraftCut(const juce::String& feature, const juce::var& cutSpec, juce::String& error) { return model.addCraftCut(feature, cutSpec, error); }
    bool clearCraftCuts(const juce::String& feature, juce::String& error) { return model.clearCraftCuts(feature, error); }
    bool alignInstances(const juce::String& targetInstance, const juce::String& sourceInstance, const juce::String& alignType, const juce::var& options, juce::String& error) { return model.alignInstances(targetInstance, sourceInstance, alignType, options, error); }
    bool createAssemblyGroup(const juce::String& name, const std::vector<juce::String>& instanceIds, juce::String& groupId, juce::String& error) { return model.createAssemblyGroup(name, instanceIds, groupId, error); }
    bool addToAssemblyGroup(const juce::String& groupId, const std::vector<juce::String>& instanceIds, juce::String& error) { return model.addToAssemblyGroup(groupId, instanceIds, error); }
    bool removeFromAssemblyGroup(const juce::String& groupId, const std::vector<juce::String>& instanceIds, juce::String& error) { return model.removeFromAssemblyGroup(groupId, instanceIds, error); }
    bool moveAssemblyGroup(const juce::String& groupId, const CadFrame& deltaPlacement, juce::String& error) { return model.moveAssemblyGroup(groupId, deltaPlacement, error); }
    juce::var generateCutList() const { return model.generateCutList(); }
    bool createBondedJoint(const CadBondedJoint& spec, juce::String& jointId, juce::String& error) { return model.createBondedJoint(spec, jointId, error); }
    bool updateBondedJoint(const juce::String& jointId, const CadBondedJoint& spec, juce::String& error) { return model.updateBondedJoint(jointId, spec, error); }
    bool removeBondedJoint(const juce::String& jointId, juce::String& error) { return model.removeBondedJoint(jointId, error); }
    bool reevaluateBondedJoints(juce::String& error) { return model.reevaluateBondedJoints(error); }
    bool moveBondedGroup(const juce::String& instanceId, const CadFrame& deltaPlacement, juce::String& error) { return model.moveBondedGroup(instanceId, deltaPlacement, error); }
    juce::var adhesiveBom() const { return model.adhesiveBom(); }
    bool removeInstance(const juce::String& id, juce::String& error) { return model.removeInstance(id, error); }
    bool renameMechanical(const juce::String& id, const juce::String& name, juce::String& error) { return model.renameMechanical(id, name, error); }
    bool createJoint(const CadJointRequest& request, juce::String& id, juce::String& error) { return model.createJoint(request, id, error); }
    bool updateJoint(const juce::String& id, const CadJointRequest& request, juce::String& error) { return model.updateJoint(id, request, error); }
    bool removeJoint(const juce::String& id, juce::String& error) { return model.removeJoint(id, error); }
    bool setJointMapping(const CadSignalMapping& mapping, juce::String& error) { return model.setJointMapping(mapping, error); }
    bool removeJointMapping(const juce::String& jointId, juce::String& error) { return model.removeJointMapping(jointId, error); }
    bool setInstanceGrounded(const juce::String& id, bool grounded, juce::String& error) { return model.setInstanceGrounded(id, grounded, error); }
    bool setJointRole(const juce::String& jointId, const juce::String& role, double lockValue, bool enforceLimits, juce::String& error) { return model.setJointRole(jointId, role, lockValue, enforceLimits, error); }
    bool createCoupling(const CadCoupling& coupling, juce::String& id, juce::String& error) { return model.createCoupling(coupling, id, error); }
    bool updateCoupling(const juce::String& id, const CadCoupling& coupling, juce::String& error) { return model.updateCoupling(id, coupling, error); }
    bool removeCoupling(const juce::String& id, juce::String& error) { return model.removeCoupling(id, error); }
    bool createIkTask(const CadIkTask& task, juce::String& id, juce::String& error) { return model.createIkTask(task, id, error); }
    bool updateIkTask(const juce::String& id, const CadIkTask& task, juce::String& error) { return model.updateIkTask(id, task, error); }
    bool removeIkTask(const juce::String& id, juce::String& error) { return model.removeIkTask(id, error); }
    bool createMaterial(const CadMaterial& definition, juce::String& id, juce::String& error) { return model.createMaterial(definition, id, error); }
    bool updateMaterial(const juce::String& id, const CadMaterial& definition, juce::String& error) { return model.updateMaterial(id, definition, error); }
    bool removeMaterial(const juce::String& id, bool clearAssignments, juce::String& error) { return model.removeMaterial(id, clearAssignments, error); }
    bool assignMaterial(const juce::String& featureId, const juce::String& materialId, juce::String& error) { return model.assignMaterial(featureId, materialId, error); }
    bool clearMaterialAssignment(const juce::String& featureId, juce::String& error) { return model.clearMaterialAssignment(featureId, error); }
    // Material library and assignment tools (cad_material_list/create/update/delete/assign/clear) for the agent
    // and the local API: arguments use explicit unit names; the reply is { ok, error?, id?, ... }.
    juce::var materialCommand(const juce::String& tool, const juce::var& args);
    juce::var stockCommand(const juce::var& args);
    juce::var catalogCommand(const juce::var& args);
    juce::var componentCommand(const juce::var& args);
    void setComponentLibraryFile(const juce::File& file) { componentLibrary.setFile(file); }
    void setCatalogFile(const juce::File& file) { engineeringCatalog.setFile(file); }
    // Analysis-case tools (cad_analysis_list/create/update/delete); each listed case carries status and problems.
    juce::var analysisCommand(const juce::String& tool, const juce::var& args);
    // cad_engine_asset: list, get, set or clear the Djehuti Engine asset id linked to a glTF/GLB export scope.
    juce::var engineAssetCommand(const juce::var& args);
    bool undo(juce::String& error) { return model.undo(error); }
    bool redo(juce::String& error) { return model.redo(error); }
    bool makeRepresentativeReference(const juce::String& id, CadPersistentReference& reference, juce::String& error) { return model.makeRepresentativeReference(id, reference, error); }
    bool resolveReference(const CadPersistentReference& reference, juce::String& error) const { return model.resolveReference(reference, error); }
    bool save(const juce::File& file, juce::String& error) { return model.save(file, error); }
    bool load(const juce::File& file, juce::String& error) { return model.load(file, error); }
    std::shared_ptr<const CadRenderSnapshot> snapshot() const { return model.snapshot(); }
    // Manufacturing export (3MF, binary STL, STEP). planExport reads the document on the message thread and
    // copies the geometry; runExport works only on those copies, so it may run on a worker thread.
    bool planExport(const CadExportSettings& settings, CadExportPlan& plan, juce::String& error) const { return exporting::plan(model, settings, plan, error); }
    juce::var meshCommand(const juce::var& args);   // mesh report for one or several quality levels (CadExport.cpp)
    static CadExportResult runExport(const CadExportPlan& plan, const std::function<bool(double, const juce::String&)>& progress = {}) { return exporting::run(plan, progress); }

private:
    CadDocument model;
    CadEngineeringCatalog engineeringCatalog;
    CadComponentLibrary componentLibrary;
};
}
