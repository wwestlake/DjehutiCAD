// Advanced Sketching Order 2: sketch entities to OCCT edges, and closed loops to planar faces with holes.
//
// Profile rules (docs/SKETCH_PROFILES.md):
//  - Lines, Bezier curves, arcs and splines are chained end to end (positions within 1e-7 mm) into closed wires; circles and
//    ellipses are closed loops on their own. Construction geometry and points are never profile geometry.
//  - Loops are nested by containment in the sketch plane. A loop inside an even number of other loops is an outer boundary and
//    becomes a face; one inside an odd number is a hole of the smallest loop that contains it. A loop inside a hole is a new
//    outer boundary again (an island).
//  - Loops that cross each other without containing each other stay separate faces and are united by the feature, as before.
//  - A loop that touches the loop it sits in, a loop that crosses itself, and open chains are errors that name the entities.
#include "CadSketchGeometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BezierCurve.hxx>
#include <ShapeFix_Face.hxx>
#include <TColStd_HArray1OfBoolean.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TColgp_Array1OfVec.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>
#include <gp_Pln.hxx>

namespace djehuti::cad
{
namespace sketchgeom
{
bool makeSegmentEdge(const CadSketchEntity& entity, const CadSketchFrame& frame, TopoDS_Edge& edge, juce::String& error)
{
    const auto point = [&](double u, double v) { return frame.origin.Translated(gp_Vec(frame.u) * u + gp_Vec(frame.v) * v); };
    try
    {
        if (entity.type == "bezier")
        {
            TColgp_Array1OfPnt poles(1, 4);
            poles(1) = point(entity.x1, entity.y1); poles(2) = point(entity.cx1, entity.cy1); poles(3) = point(entity.cx2, entity.cy2); poles(4) = point(entity.x2, entity.y2);
            edge = BRepBuilderAPI_MakeEdge(Handle(Geom_BezierCurve)(new Geom_BezierCurve(poles))).Edge();
        }
        else if (entity.type == "arc")
        {
            const double radius = std::hypot(entity.x1 - entity.cx1, entity.y1 - entity.cy1);
            if (radius < 1.0e-9) { error = "Arc " + entity.id + " has no radius."; return false; }
            const gp_Dir axis = frame.u.Crossed(frame.v);   // counter-clockwise in the sketch's own u,v axes
            const gp_Circ circle(gp_Ax2(point(entity.cx1, entity.cy1), axis, frame.u), radius);
            BRepBuilderAPI_MakeEdge maker(circle, point(entity.x1, entity.y1), point(entity.x2, entity.y2));
            if (!maker.IsDone()) { error = "Arc " + entity.id + " could not be built."; return false; }
            edge = maker.Edge();
        }
        else if (entity.type == "spline")
        {
            const auto fit = splinePoints(entity);
            Handle(TColgp_HArray1OfPnt) points = new TColgp_HArray1OfPnt(1, (Standard_Integer) fit.size());
            for (size_t i = 0; i < fit.size(); ++i) points->SetValue((Standard_Integer) i + 1, point(fit[i].first, fit[i].second));
            GeomAPI_Interpolate interpolation(points, Standard_False, 1.0e-7);
            const bool startTangent = entity.cx1 != 0.0 || entity.cy1 != 0.0, endTangent = entity.cx2 != 0.0 || entity.cy2 != 0.0;
            if (startTangent || endTangent)
            {
                // An end made explicit by a tangent constraint: the curve leaves/arrives along the stored direction (scaled to the parametrisation).
                const auto n = (Standard_Integer) fit.size();
                TColgp_Array1OfVec tangents(1, n); Handle(TColStd_HArray1OfBoolean) flags = new TColStd_HArray1OfBoolean(1, n);
                for (Standard_Integer i = 1; i <= n; ++i) { tangents(i) = gp_Vec(0, 0, 0); flags->SetValue(i, Standard_False); }
                const auto vec = [&](double a, double b) { return gp_Vec(frame.u) * a + gp_Vec(frame.v) * b; };
                if (startTangent) { tangents(1) = vec(entity.cx1, entity.cy1); flags->SetValue(1, Standard_True); }
                if (endTangent) { tangents(n) = vec(entity.cx2, entity.cy2); flags->SetValue(n, Standard_True); }
                interpolation.Load(tangents, flags, Standard_True);
            }
            interpolation.Perform();
            if (!interpolation.IsDone()) { error = "Spline " + entity.id + " could not be fitted through its points (check for repeated or doubled-back points)."; return false; }
            edge = BRepBuilderAPI_MakeEdge(interpolation.Curve()).Edge();
        }
        else
        {
            if (std::hypot(entity.x2 - entity.x1, entity.y2 - entity.y1) < 1.0e-9) { error = "Line " + entity.id + " has no length."; return false; }
            edge = BRepBuilderAPI_MakeEdge(point(entity.x1, entity.y1), point(entity.x2, entity.y2)).Edge();
        }
    }
    catch (const Standard_Failure&) { error = describeEntity(entity) + " could not be built as a curve."; return false; }
    return !edge.IsNull();
}

bool splineEndTangents(const CadSketchEntity& entity, double out[4])
{
    CadSketchEntity natural = entity; natural.cx1 = natural.cy1 = natural.cx2 = natural.cy2 = 0.0;
    TopoDS_Edge edge; juce::String ignored; CadSketchFrame identity;
    if (!makeSegmentEdge(natural, identity, edge, ignored)) return false;
    BRepAdaptor_Curve curve(edge);
    gp_Pnt p; gp_Vec a, b;
    curve.D1(curve.FirstParameter(), p, a); curve.D1(curve.LastParameter(), p, b);
    if (a.Magnitude() < 1.0e-12 || b.Magnitude() < 1.0e-12) return false;
    a.Normalize(); b.Normalize();
    out[0] = a.X(); out[1] = a.Y(); out[2] = b.X(); out[3] = b.Y();
    return true;
}

std::vector<std::pair<double, double>> splineOutline(const CadSketchEntity& entity, int segments)
{
    std::vector<std::pair<double, double>> out;
    TopoDS_Edge edge; juce::String ignored;
    if (!makeSegmentEdge(entity, CadSketchFrame(), edge, ignored)) { return splinePoints(entity); }
    BRepAdaptor_Curve curve(edge);
    for (int k = 0; k <= segments; ++k) { const auto p = curve.Value(curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * k / segments); out.push_back({ p.X(), p.Y() }); }
    return out;
}
}

namespace
{
struct Loop
{
    TopoDS_Wire wire;
    juce::StringArray ids;
    std::vector<std::pair<double, double>> polygon;   // in the sketch's (u, v) axes, in wire order
};

bool pointInside(const std::vector<std::pair<double, double>>& polygon, double u, double v)
{
    bool in = false;
    for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++)
    {
        const auto& a = polygon[i]; const auto& b = polygon[j];
        if ((a.second > v) != (b.second > v) && u < (b.first - a.first) * (v - a.second) / (b.second - a.second) + a.first) in = !in;
    }
    return in;
}

double distanceToPolygon(const std::vector<std::pair<double, double>>& polygon, double u, double v)
{
    double best = 1.0e300;
    for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++)
    {
        const double ax = polygon[j].first, ay = polygon[j].second, dx = polygon[i].first - ax, dy = polygon[i].second - ay, q = dx * dx + dy * dy;
        const double t = q > 0.0 ? std::clamp(((u - ax) * dx + (v - ay) * dy) / q, 0.0, 1.0) : 0.0;
        best = std::min(best, std::hypot(u - (ax + t * dx), v - (ay + t * dy)));
    }
    return best;
}

std::vector<std::pair<double, double>> sampleWire(const TopoDS_Wire& wire, const CadSketchFrame& frame)
{
    std::vector<std::pair<double, double>> polygon;
    const auto add = [&](const gp_Pnt& p)
    {
        const gp_Vec d(frame.origin, p);
        polygon.push_back({ d.Dot(gp_Vec(frame.u)), d.Dot(gp_Vec(frame.v)) });
    };
    for (BRepTools_WireExplorer ex(wire); ex.More(); ex.Next())
    {
        BRepAdaptor_Curve curve(ex.Current());
        const bool straight = curve.GetType() == GeomAbs_Line;
        const int steps = straight ? 1 : 128;
        const double first = curve.FirstParameter(), last = curve.LastParameter();
        for (int k = 0; k < steps; ++k)   // the end point is the next edge's start
        {
            const double t = ex.Orientation() == TopAbs_REVERSED ? last - (last - first) * k / steps : first + (last - first) * k / steps;
            add(curve.Value(t));
        }
    }
    return polygon;
}
}

bool CadDocument::sketchProfiles(const CadSketch& sketch, const CadSketchFrame& frame, std::vector<TopoDS_Face>& faces, juce::String& error, std::vector<std::pair<TopoDS_Shape, juce::String>>* edgeEntities) const
{
    using namespace sketchgeom;
    const auto point = [&](double u, double v) { return frame.origin.Translated(gp_Vec(frame.u) * u + gp_Vec(frame.v) * v); };
    const auto here = [](double x, double y) { return "(" + juce::String(x, 3) + ", " + juce::String(y, 3) + ")"; };
    std::map<juce::String, TopoDS_Edge> curveEdges;   // arcs and splines, for naming face edges after them
    const auto bezierCurve = [&](const CadSketchEntity& e) { TColgp_Array1OfPnt poles(1, 4); poles(1) = point(e.x1, e.y1); poles(2) = point(e.cx1, e.cy1); poles(3) = point(e.cx2, e.cy2); poles(4) = point(e.x2, e.y2); return Handle(Geom_Curve)(new Geom_BezierCurve(poles)); };

    // Profile edges are named by the sketch entity they come from, so extruded side faces get stable names.
    const auto nameEdges = [&](const TopoDS_Face& face)
    {
        if (edgeEntities == nullptr) return;
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next())
        {
            BRepAdaptor_Curve curve(TopoDS::Edge(ex.Current()));
            const auto mid = curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter()));
            for (const auto& entity : sketch.entities)
            {
                if (entity.construction || entity.type == "point") continue;
                bool on = false;
                if (entity.type == "circle") on = std::abs(mid.Distance(point(entity.x1, entity.y1)) - entity.radius) < 1.0e-6;
                else if (entity.type == "ellipse") { const gp_Vec delta(point(entity.x1, entity.y1), mid); const auto u = delta.Dot(gp_Vec(frame.u)), v = delta.Dot(gp_Vec(frame.v)), c = std::cos(entity.angle), sn = std::sin(entity.angle); on = std::abs(std::pow((u * c + v * sn) / entity.radius, 2) + std::pow((-u * sn + v * c) / entity.radiusY, 2) - 1) < 1e-6; }
                else if (entity.type == "bezier") { GeomAPI_ProjectPointOnCurve projection(mid, bezierCurve(entity)); on = projection.NbPoints() > 0 && projection.LowerDistance() < 1.0e-6; }
                else if (entity.type == "arc" || entity.type == "spline")
                {
                    auto found = curveEdges.find(entity.id);
                    if (found == curveEdges.end()) { TopoDS_Edge built; juce::String ignored; makeSegmentEdge(entity, frame, built, ignored); found = curveEdges.emplace(entity.id, built).first; }
                    if (!found->second.IsNull()) { BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(mid).Vertex(), found->second); on = distance.IsDone() && distance.Value() < 1.0e-6; }
                }
                else { const auto a = point(entity.x1, entity.y1), b = point(entity.x2, entity.y2); const gp_Vec ab(a, b), am(a, mid); const auto t = juce::jlimit(0.0, 1.0, ab.SquareMagnitude() > 0 ? am.Dot(ab) / ab.SquareMagnitude() : 0.0); on = mid.Distance(a.Translated(ab * t)) < 1.0e-6; }
                if (on) { edgeEntities->push_back({ ex.Current(), entity.id }); break; }
            }
        }
    };

    // ---- 1. Closed loops
    std::vector<Loop> loops;
    std::vector<bool> used(sketch.entities.size(), false);
    for (size_t i = 0; i < sketch.entities.size(); ++i)
    {
        const auto& entity = sketch.entities[i];
        if (entity.construction) continue;
        if (entity.type == "ellipse")
        {
            try
            {
                auto a = entity.angle; auto major = entity.radius, minor = entity.radiusY;
                if (minor > major) { std::swap(major, minor); a += juce::MathConstants<double>::halfPi; }
                const gp_Dir direction(frame.u.X() * std::cos(a) + frame.v.X() * std::sin(a), frame.u.Y() * std::cos(a) + frame.v.Y() * std::sin(a), frame.u.Z() * std::cos(a) + frame.v.Z() * std::sin(a));
                const gp_Elips ellipse(gp_Ax2(point(entity.x1, entity.y1), frame.normal, direction), major, minor);
                Loop loop; loop.wire = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(ellipse).Edge()).Wire(); loop.ids.add(entity.id); loops.push_back(std::move(loop));
            }
            catch (const Standard_Failure&) { error = "Unable to build ellipse profile " + entity.id + "."; return false; }
            continue;
        }
        if (entity.type == "circle")
        {
            try { const gp_Circ circle(gp_Ax2(point(entity.x1, entity.y1), frame.normal, frame.u), entity.radius); Loop loop; loop.wire = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(circle).Edge()).Wire(); loop.ids.add(entity.id); loops.push_back(std::move(loop)); }
            catch (const Standard_Failure&) { error = "Unable to build circle profile " + entity.id + "."; return false; }
            continue;
        }
        if (!isSegment(entity) || used[i]) continue;
        std::vector<size_t> chain { i }; used[i] = true;
        double startX = entity.x1, startY = entity.y1, currentX = entity.x2, currentY = entity.y2;
        for (size_t count = 1; count <= sketch.entities.size(); ++count)
        {
            if (std::hypot(currentX - startX, currentY - startY) < 1.0e-7) break;
            size_t next = sketch.entities.size(); bool reverse = false;
            for (size_t j = 0; j < sketch.entities.size(); ++j)
                if (!used[j] && isSegment(sketch.entities[j]))
                {
                    const auto& candidate = sketch.entities[j];
                    if (std::hypot(candidate.x1 - currentX, candidate.y1 - currentY) < 1.0e-7) { next = j; break; }
                    if (std::hypot(candidate.x2 - currentX, candidate.y2 - currentY) < 1.0e-7) { next = j; reverse = true; break; }
                }
            if (next == sketch.entities.size()) break;
            used[next] = true; chain.push_back(next);
            const auto& candidate = sketch.entities[next]; currentX = reverse ? candidate.x1 : candidate.x2; currentY = reverse ? candidate.y1 : candidate.y2;
        }
        if (std::hypot(currentX - startX, currentY - startY) >= 1.0e-7)
        {
            juce::StringArray names; for (const auto k : chain) names.add(sketch.entities[k].id);
            error = "Sketch profile is open: " + names.joinIntoString(", ") + " do not form a closed loop (the chain ends at " + here(currentX, currentY) + " mm, which meets no other curve). Connect all endpoints before creating a solid, or mark the geometry as construction.";
            return false;
        }
        try
        {
            BRepBuilderAPI_MakeWire wire; Loop loop;
            for (const auto k : chain)
            {
                TopoDS_Edge edge; if (!makeSegmentEdge(sketch.entities[k], frame, edge, error)) return false;
                wire.Add(edge);
                if (!wire.IsDone()) { error = "Unable to join sketch segment " + sketch.entities[k].id + " into the profile."; return false; }
                loop.ids.add(sketch.entities[k].id);
            }
            loop.wire = wire.Wire(); loops.push_back(std::move(loop));
        }
        catch (const Standard_Failure&) { error = "Unable to build closed sketch profile."; return false; }
    }

    // ---- 2. Nesting
    for (auto& loop : loops) loop.polygon = sampleWire(loop.wire, frame);
    const size_t n = loops.size();
    // contains[a][b]: loop b lies entirely inside loop a
    std::vector<std::vector<char>> contains(n, std::vector<char>(n, 0));
    for (size_t a = 0; a < n; ++a)
        for (size_t b = 0; b < n; ++b)
        {
            if (a == b || loops[a].polygon.size() < 3 || loops[b].polygon.empty()) continue;
            size_t in = 0, out = 0, on = 0;
            for (const auto& p : loops[b].polygon)
            {
                if (distanceToPolygon(loops[a].polygon, p.first, p.second) < 1.0e-6) { ++on; continue; }   // on the boundary: neither in nor out
                (pointInside(loops[a].polygon, p.first, p.second) ? in : out)++;
            }
            if (out > 0 || in + on == 0) continue;   // crosses, or lies outside: not nested
            if (on > 0)
            {
                if (in > 0) { error = "Profile " + loops[b].ids.joinIntoString(", ") + " touches the profile around it (" + loops[a].ids.joinIntoString(", ") + "); leave a gap so the hole has a wall."; return false; }
                continue;   // lies along the boundary only (a duplicate loop): leave it to the feature
            }
            contains[a][b] = 1;
        }
    std::vector<int> depth(n, 0), parent(n, -1);
    for (size_t b = 0; b < n; ++b) for (size_t a = 0; a < n; ++a) if (contains[a][b]) ++depth[b];
    for (size_t b = 0; b < n; ++b)
        for (size_t a = 0; a < n; ++a)
            if (contains[a][b] && depth[a] == depth[b] - 1) parent[b] = (int) a;

    // ---- 3. Faces
    const gp_Pln plane(frame.origin, frame.normal);
    for (size_t a = 0; a < n; ++a)
    {
        if (depth[a] % 2 != 0) continue;   // a hole, added to its outer boundary
        try
        {
            BRepBuilderAPI_MakeFace maker(plane, loops[a].wire, Standard_True);
            if (!maker.IsDone()) { error = "The closed sketch profile " + loops[a].ids.joinIntoString(", ") + " could not be turned into a planar face (check for self-intersecting curves)."; return false; }
            bool holes = false;
            for (size_t b = 0; b < n; ++b) if (parent[b] == (int) a && depth[b] % 2 == 1) { maker.Add(loops[b].wire); holes = true; }
            TopoDS_Face face = maker.Face();
            if (holes) { ShapeFix_Face fix(face); fix.FixOrientation(); fix.Perform(); face = TopoDS::Face(fix.Face()); }
            if (!BRepCheck_Analyzer(face, true).IsValid()) { error = "The sketch profile " + loops[a].ids.joinIntoString(", ") + (holes ? " with its holes" : "") + " is not a valid face; it crosses itself or one of its holes."; return false; }
            faces.push_back(face); nameEdges(face);
        }
        catch (const Standard_Failure&) { error = "Unable to build closed sketch profile " + loops[a].ids.joinIntoString(", ") + "."; return false; }
    }
    return true;
}
}
