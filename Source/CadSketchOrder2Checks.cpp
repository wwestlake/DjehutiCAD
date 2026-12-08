#include "CadDocument.h"
#include "CadSketchGeometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <GeomAbs_CurveType.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <cmath>

// Focused checks for Advanced Sketching Order 2 (--cad-sketch-order2-check): the new sketch geometry, nested profiles with holes, and sketch
// planes anywhere in 3D space, each through the same CadCommandService calls the application and its API use.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
juce::var vec(double x, double y, double z) { juce::Array<juce::var> a; a.add(x); a.add(y); a.add(z); return juce::var(a); }
bool near2(double a, double b, double tolerance = 1.0e-6) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance; }
bool nearRel(double a, double b, double relative = 1.0e-4) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= relative * std::max(1.0, std::abs(b)); }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
gp_Pnt centreOf(const TopoDS_Shape& s) { if (s.IsNull()) return gp_Pnt(1.0e9, 1.0e9, 1.0e9); GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.CentreOfMass(); }
int faceCount(const TopoDS_Shape& s) { int n = 0; for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) ++n; return n; }
gp_Vec readVec(const juce::var& v) { return gp_Vec((double) v[0], (double) v[1], (double) v[2]); }
constexpr double kPi = 3.14159265358979323846;
}

bool runCadSketchOrder2Check(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-order2-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto sketchOf = [&](const juce::String& id) -> const CadSketch& { return *service->document().findSketch(id); };
    const auto entityOf = [&](const juce::String& sketch, const juce::String& id) -> const CadSketchEntity& { for (const auto& entity : sketchOf(sketch).entities) if (entity.id == id) return entity; static CadSketchEntity none; return none; };
    const auto shapeOf = [&](const juce::String& id) -> TopoDS_Shape { const auto* f = service->document().find(id); return f != nullptr ? f->shape : TopoDS_Shape(); };
    const auto frameOf = [&](const juce::String& sketch) { CadSketchFrame f; service->document().sketchFrame(sketch, f); return f; };
    const auto extrude = [&](const juce::String& sketch, double depth, juce::String& solid, juce::String& err) { return service->createExtrude(sketch, depth, false, solid, err); };
    const auto faceToken = [&](const juce::String& feature, const gp_Dir& normal) -> juce::String
    {
        std::vector<CadFaceInfo> faces; juce::String err; service->listFaces(feature, faces, err);
        for (const auto& f : faces) if (f.planar && f.token.isNotEmpty() && f.normal.Dot(normal) > 0.99) return f.token;
        return {};
    };
    const auto plane = [&](const juce::String& json, juce::String& id, juce::String& err) { return service->createSketchPlane(juce::JSON::parse(json), id, err); };

    // ======== 1. New sketch geometry: create and edit each type ========
    juce::String sk, id, id2, group, cid; service->createSketch("XY", 0, sk, e);
    check(service->addSketchPoint(sk, 3, 4, id, e) && entityOf(sk, id).type == "point" && near2(entityOf(sk, id).x1, 3) && entityOf(sk, id).construction, "a sketch point is created and is reference geometry", e);
    check(service->setSketchEntityPosition(sk, id, 7, 8, e) && near2(entityOf(sk, id).x1, 7) && near2(entityOf(sk, id).y1, 8), "and is moved by position", e);
    check(!service->addSketchPoint(sk, std::nan(""), 0, id2, e) && e.isNotEmpty(), "a non-finite point is refused with a message", e);

    juce::String arc; service->createSketch("XY", 0, sk, e);
    check(service->addSketchArc(sk, 0, 0, 10, 0, 0, 20, arc, e) && near2(entityOf(sk, arc).radius, 10) && near2(entityOf(sk, arc).x2, 0) && near2(entityOf(sk, arc).y2, 10), "an arc by centre, start and end: the end is placed on the circle through the start", e);
    {
        const auto& a = entityOf(sk, arc);
        check(near2(sketchgeom::arcSweep(a), kPi / 2) && near2(sketchgeom::arcPoint(a, 0.5).first, 10 * std::cos(kPi / 4)), "it runs counter-clockwise (a quarter turn here) through the expected mid point");
    }
    juce::String arc3;
    check(service->addSketchArcThrough(sk, 10, 0, 10 * std::cos(kPi / 4), 10 * std::sin(kPi / 4), 0, 10, arc3, e) && near2(entityOf(sk, arc3).cx1, 0) && near2(entityOf(sk, arc3).cy1, 0) && near2(entityOf(sk, arc3).radius, 10), "an arc through three points finds its centre and radius", e);
    juce::String arc4;
    check(service->addSketchArcThrough(sk, 0, 10, 10 * std::cos(kPi / 4), 10 * std::sin(kPi / 4), 10, 0, arc4, e) && near2(entityOf(sk, arc4).x1, 10) && near2(entityOf(sk, arc4).y2, 10), "listing the three points the other way round still gives the counter-clockwise arc", e);
    check(!service->addSketchArcThrough(sk, 0, 0, 5, 5, 10, 10, id2, e) && e.contains("one line"), "three collinear points are refused with a message", e);
    check(!service->addSketchArc(sk, 0, 0, 0, 0, 5, 5, id2, e) && !service->addSketchArc(sk, 0, 0, 5, 0, 9, 0, id2, e) && e.contains("coincide"), "a zero radius and a full-turn arc are refused", e);

    juce::String arcSketch; service->createSketch("XY", 0, arcSketch, e); juce::String edit;
    service->addSketchArc(arcSketch, 0, 0, 10, 0, 0, 10, edit, e);
    juce::var status; service->sketchSolveStatus(arcSketch, status, e);
    check(status["state"].toString() == "underConstrained" && (int) status["degreesOfFreedom"] == 5, "a lone arc has five degrees of freedom (two angles, a radius, a centre)", juce::JSON::toString(status));
    check(service->setSketchEntityDimension(arcSketch, edit, 15, e) && near2(entityOf(arcSketch, edit).radius, 15) && near2(std::hypot(entityOf(arcSketch, edit).x1 - entityOf(arcSketch, edit).cx1, entityOf(arcSketch, edit).y1 - entityOf(arcSketch, edit).cy1), 15) && near2(std::hypot(entityOf(arcSketch, edit).x2 - entityOf(arcSketch, edit).cx1, entityOf(arcSketch, edit).y2 - entityOf(arcSketch, edit).cy1), 15) && near2(entityOf(arcSketch, edit).x1, 10), "a radius dimension on an arc keeps both ends on the circle and the start where it was", e);
    service->addSketchArc(arcSketch, 50, 0, 60, 0, 50, 10, id2, e);
    check(service->moveSketchPoint(arcSketch, id2 + ":p2", 40, 5, e) && near2(std::hypot(entityOf(arcSketch, id2).x2 - entityOf(arcSketch, id2).cx1, entityOf(arcSketch, id2).y2 - entityOf(arcSketch, id2).cy1), entityOf(arcSketch, id2).radius), "dragging an arc end keeps it on the arc's circle", e);
    {
        juce::String fixedId; service->addSketchConstraint(arcSketch, "fixed", id2, {}, 0, fixedId, e);
        check(!fixedId.isEmpty() && !service->moveSketchPoint(arcSketch, id2 + ":p1", 70, 70, e) && e.contains("Fixed"), "Fixed holds a whole arc and a drag of its end is refused", e);
    }
    {
        juce::String line1, line2;
        service->addSketchLine(arcSketch, 100, 0, 110, 10, line1, e);
        service->document().addSketchArc(arcSketch, 100, 20, 110, 10, 100, 30, line2, e, line1 + ":p2", {});
        check(near2(entityOf(arcSketch, line2).x1, entityOf(arcSketch, line1).x2) && near2(entityOf(arcSketch, line2).y1, entityOf(arcSketch, line1).y2), "an arc start joined to a line end shares its position", e);
        service->moveSketchPoint(arcSketch, line1 + ":p2", 112, 12, e);
        check(near2(entityOf(arcSketch, line2).x1, 112) && near2(entityOf(arcSketch, line2).y1, 12) && near2(std::hypot(entityOf(arcSketch, line2).x1 - entityOf(arcSketch, line2).cx1, entityOf(arcSketch, line2).y1 - entityOf(arcSketch, line2).cy1), entityOf(arcSketch, line2).radius), "the joined arc follows an endpoint move and stays an arc", e);
    }

    juce::String poly, polySketch; service->createSketch("XY", 0, polySketch, e);
    check(service->addSketchPolygon(polySketch, 0, 0, 6, 10, 0, poly, e) && sketchOf(polySketch).entities.size() == 7 && sketchOf(polySketch).constraints.size() == 17, "a hexagon is six lines joined by six coincident constraints, plus (Order 3) a construction circle with six point-on and five equal-length constraints", e);
    juce::String polyExtrude;
    check(extrude(polySketch, 5, polyExtrude, e) && nearRel(volumeOf(shapeOf(polyExtrude)), 1.5 * std::sqrt(3.0) * 100 * 5), "the hexagon extrudes to the exact hexagonal prism", e);
    check(!service->addSketchPolygon(polySketch, 0, 0, 2, 10, 0, id2, e) && !service->addSketchPolygon(polySketch, 0, 0, 5, 0, 0, id2, e), "a polygon with two sides or no radius is refused", e);
    check(service->setSketchEntityDimension(polySketch, sketchOf(polySketch).entities[0].id, 12, e) && near2(std::hypot(sketchOf(polySketch).entities[0].x2 - sketchOf(polySketch).entities[0].x1, sketchOf(polySketch).entities[0].y2 - sketchOf(polySketch).entities[0].y1), 12.0) && service->document().find(polyExtrude)->shape.IsNull() == false, "a side of the polygon can be given a length and the solid regenerates", e);

    juce::String slotSketch, slotGroup, slotSolid; service->createSketch("XY", 0, slotSketch, e);
    check(service->addSketchSlot(slotSketch, 0, 0, 30, 0, 10, slotGroup, e) && sketchOf(slotSketch).entities.size() == 4, "a slot is two lines and two arcs", e);
    check(extrude(slotSketch, 4, slotSolid, e) && nearRel(volumeOf(shapeOf(slotSolid)), (30.0 * 10 + kPi * 25) * 4), "the slot extrudes to length x width plus a full circle", e);
    {
        juce::StringArray all, result; for (const auto& s : sketchOf(slotSketch).entities) all.add(s.id);
        const auto moved = service->document().editSketchGeometry(slotSketch, all, "translate", obj({ { "x", 7.0 }, { "y", -3.0 } }), result, e);
        check(moved && nearRel(volumeOf(shapeOf(slotSolid)), (30.0 * 10 + kPi * 25) * 4) && near2(centreOf(shapeOf(slotSolid)).X(), 22.0, 1e-4), "translating a slot keeps it a slot and moves the solid", e);
    }
    check(!service->addSketchSlot(slotSketch, 0, 0, 0, 0, 10, id2, e) && !service->addSketchSlot(slotSketch, 0, 0, 5, 0, 0, id2, e), "a slot with no length or no width is refused", e);

    juce::String splineSketch, spline, closing, splineSolid; service->createSketch("XY", 0, splineSketch, e);
    check(service->addSketchSpline(splineSketch, { { 0, 0 }, { 10, 8 }, { 20, 8 }, { 30, 0 } }, spline, e) && entityOf(splineSketch, spline).fit.size() == 4 && near2(entityOf(splineSketch, spline).x2, 30), "a fit-point spline keeps its two ends and the points between", e);
    service->addSketchLine(splineSketch, 30, 0, 0, 0, closing, e, spline + ":p2", spline + ":p1");
    check(extrude(splineSketch, 2, splineSolid, e) && volumeOf(shapeOf(splineSolid)) > 1.0, "a spline closed by a line extrudes through the exact curve", e);
    {
        const double before = volumeOf(shapeOf(splineSolid));
        check(service->moveSketchSplinePoint(splineSketch, spline, 1, 10, 12, e) && near2(entityOf(splineSketch, spline).fit[1], 12) && std::abs(volumeOf(shapeOf(splineSolid)) - before) > 1e-3, "moving a fit point reshapes the curve and the solid", e);
        check(service->moveSketchSplinePoint(splineSketch, spline, 3, 33, 2, e) && near2(entityOf(splineSketch, closing).x1, 33) && near2(entityOf(splineSketch, closing).y1, 2), "moving the last point carries the line joined to it", e);
        check(!service->moveSketchSplinePoint(splineSketch, spline, 9, 0, 0, e) && e.contains("index"), "an invalid fit point index is refused", e);
    }
    check(!service->addSketchSpline(splineSketch, { { 0, 0 } }, id2, e) && !service->addSketchSpline(splineSketch, { { 0, 0 }, { 0, 0 }, { 5, 5 } }, id2, e) && !service->addSketchSpline(splineSketch, { { 0, 0 }, { 5, 5 }, { 0, 0 } }, id2, e), "a spline with one point, repeated points or a closed loop is refused", e);

    {   // construction flag
        juce::String cs, ring, ringSolid; service->createSketch("XY", 0, cs, e); service->addSketchCircle(cs, 0, 0, 5, ring, e);
        check(service->setSketchConstruction(cs, juce::StringArray(ring), true, e) && entityOf(cs, ring).construction && !extrude(cs, 3, ringSolid, e), "construction geometry is not profile geometry", e);
        check(service->setSketchConstruction(cs, juce::StringArray(ring), false, e) && extrude(cs, 3, ringSolid, e) && nearRel(volumeOf(shapeOf(ringSolid)), kPi * 25 * 3), "and becomes profile again when the flag is cleared", e);
        check(!service->setSketchConstruction(cs, juce::StringArray("missing"), true, e), "an unknown entity is refused", e);
    }
    {   // undo and redo
        juce::String us, ua; service->createSketch("XY", 0, us, e); service->addSketchArc(us, 0, 0, 5, 0, 0, 5, ua, e);
        check(service->undo(e) && sketchOf(us).entities.empty(), "undo removes the arc", e);
        check(service->redo(e) && sketchOf(us).entities.size() == 1 && sketchOf(us).entities[0].type == "arc", "redo brings it back", e);
    }
    {   // mirror a group containing an arc
        juce::String ms, ma, mb; service->createSketch("XY", 0, ms, e); service->addSketchArc(ms, 0, 0, 10, 0, 0, 10, ma, e); service->addSketchLine(ms, 0, 10, 0, 0, mb, e, ma + ":p2", {});
        juce::StringArray result, pick; pick.add(ma); pick.add(mb);
        const bool mirrored = service->document().editSketchGeometry(ms, pick, "mirror", obj({ { "ax", 0.0 }, { "ay", 0.0 }, { "bx", 0.0 }, { "by", 1.0 } }), result, e);
        const CadSketchEntity* copy = nullptr; for (const auto& r : result) if (entityOf(ms, r).type == "arc") copy = &entityOf(ms, r);
        check(mirrored && copy != nullptr && near2(copy->cx1, 0) && near2(sketchgeom::arcSweep(*copy), kPi / 2) && near2(copy->x1, 0) && near2(copy->y1, 10) && near2(copy->x2, -10), "mirroring an arc keeps it counter-clockwise (its ends swap) with the same sweep", e);
    }
    {   // paste/translate of a spline
        juce::String ps, pl; service->createSketch("XY", 0, ps, e); service->addSketchSpline(ps, { { 0, 0 }, { 5, 5 }, { 10, 0 } }, pl, e);
        juce::StringArray result, pick; pick.add(pl);
        check(service->document().editSketchGeometry(ps, pick, "translate", obj({ { "x", 3.0 }, { "y", 4.0 } }), result, e) && near2(entityOf(ps, pl).fit[0], 8) && near2(entityOf(ps, pl).fit[1], 9) && near2(entityOf(ps, pl).x2, 13), "translating a spline moves its fit points with its ends", e);
    }

    // ======== 2. Profiles: nesting, holes, diagnostics ========
    {
        juce::String s, g, circ, solid; service->createSketch("XY", 0, s, e); service->addSketchRectangle(s, 0, 0, 40, 20, g, e); service->addSketchCircle(s, 20, 10, 5, circ, e);
        check(extrude(s, 10, solid, e) && nearRel(volumeOf(shapeOf(solid)), 8000 - kPi * 25 * 10), "a rectangle containing a circle extrudes with a hole, not filled", juce::String(volumeOf(shapeOf(solid)), 4) + " " + e);
        check(faceCount(shapeOf(solid)) == 7, "and the solid has the hole wall (7 faces)", juce::String(faceCount(shapeOf(solid))));
        check(service->setSketchEntityDimension(s, circ, 3, e) && nearRel(volumeOf(shapeOf(solid)), 8000 - kPi * 9 * 10), "editing the circle's radius regenerates the hole", e);
    }
    {
        juce::String s, g, c1, c2, solid; service->createSketch("XY", 0, s, e); service->addSketchRectangle(s, 0, 0, 60, 60, g, e); service->addSketchCircle(s, 30, 30, 20, c1, e); service->addSketchCircle(s, 30, 30, 10, c2, e);
        check(extrude(s, 5, solid, e) && nearRel(volumeOf(shapeOf(solid)), (3600 - kPi * 400 + kPi * 100) * 5), "a circle inside a hole is an island: rectangle, hole and island nest three deep", juce::String(volumeOf(shapeOf(solid)), 3));
    }
    {
        juce::String s, g, c1, c2, solid; service->createSketch("XY", 0, s, e); service->addSketchRectangle(s, 0, 0, 60, 30, g, e); service->addSketchCircle(s, 15, 15, 6, c1, e); service->addSketchCircle(s, 45, 15, 6, c2, e);
        check(extrude(s, 4, solid, e) && nearRel(volumeOf(shapeOf(solid)), (1800 - 2 * kPi * 36) * 4), "two holes in one outer boundary", e);
    }
    {
        juce::String s, g1, g2, solid; service->createSketch("XY", 0, s, e); service->addSketchRectangle(s, 0, 0, 40, 40, g1, e); service->addSketchRectangle(s, 15, 15, 10, 10, g2, e);
        check(extrude(s, 3, solid, e) && nearRel(volumeOf(shapeOf(solid)), 1500 * 3), "a rectangle inside a rectangle is a square hole", e);
    }
    {
        juce::String s, g, solid, arcId; service->createSketch("XY", 0, s, e); service->addSketchSlot(s, 20, 20, 40, 20, 12, g, e); service->addSketchRectangle(s, 0, 0, 60, 40, g, e);
        check(extrude(s, 2, solid, e) && nearRel(volumeOf(shapeOf(solid)), (2400 - (20.0 * 12 + kPi * 36)) * 2), "a slot inside a rectangle is a slot-shaped hole (arcs and lines in one inner loop)", juce::String(volumeOf(shapeOf(solid)), 3));
    }
    {
        juce::String s, g, circ, solid; service->createSketch("XY", 0, s, e); service->addSketchRectangle(s, 0, 0, 40, 20, g, e); service->addSketchCircle(s, 10, 10, 10, circ, e);   // touches the left and the lower edge
        check(!extrude(s, 3, solid, e) && e.contains("touches"), "an inner profile that touches the one around it is refused, naming both", e);
    }
    {
        juce::String s, l1, l2, solid; service->createSketch("XY", 0, s, e); service->addSketchLine(s, 0, 0, 10, 0, l1, e); service->addSketchLine(s, 10, 0, 10, 10, l2, e); service->addSketchLine(s, 10, 10, 0, 10, id2, e);
        check(!extrude(s, 3, solid, e) && e.contains("open") && e.contains(l1) && e.contains(id2), "an open chain is refused and the message names its entities", e);
    }
    {
        juce::String s, a, b, solid; service->createSketch("XY", 0, s, e); service->addSketchCircle(s, 0, 0, 5, a, e); service->addSketchCircle(s, 6, 0, 5, b, e);
        const double lens = 2 * 25 * std::acos(0.6) - 3 * std::sqrt(100.0 - 36.0);
        check(extrude(s, 2, solid, e) && nearRel(volumeOf(shapeOf(solid)), (2 * kPi * 25 - lens) * 2), "overlapping circles still unite, as before", juce::String(volumeOf(shapeOf(solid)), 3) + " " + e);
    }
    {
        juce::String s, l1, l2, l3, l4, solid; service->createSketch("XY", 0, s, e);
        service->addSketchLine(s, 0, 0, 10, 10, l1, e); service->addSketchLine(s, 10, 10, 10, 0, l2, e, l1 + ":p2", {}); service->addSketchLine(s, 10, 0, 0, 10, l3, e, l2 + ":p2", {}); service->addSketchLine(s, 0, 10, 0, 0, l4, e, l3 + ":p2", l1 + ":p1");
        check(!extrude(s, 3, solid, e) && e.isNotEmpty(), "a profile that crosses itself is refused", e);
    }
    {
        juce::String s, a, solid; service->createSketch("XY", 0, s, e); service->addSketchArcThrough(s, 10, 0, 0, 10, -10, 0, a, e); juce::String chord; service->addSketchLine(s, -10, 0, 10, 0, chord, e, a + ":p2", a + ":p1");
        check(extrude(s, 2, solid, e) && nearRel(volumeOf(shapeOf(solid)), kPi * 100 / 2 * 2), "a half disc made of an arc and its chord extrudes exactly", juce::String(volumeOf(shapeOf(solid)), 3) + " " + e);
    }
    {   // handedness: arcs on the XZ plane (whose u,v,normal are left-handed) still bulge towards +v
        juce::String s, a, chord, solid; service->createSketch("XZ", 0, s, e); service->addSketchArcThrough(s, 10, 0, 0, 10, -10, 0, a, e); service->addSketchLine(s, -10, 0, 10, 0, chord, e, a + ":p2", a + ":p1");
        Bnd_Box box; if (extrude(s, 2, solid, e)) BRepBndLib::Add(shapeOf(solid), box);
        double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1);
        check(!box.IsVoid() && near2(z0, 0, 1e-4) && near2(z1, 10, 1e-4) && near2(y1 - y0, 2, 1e-4), "an arc sketched on the XZ plane lies at +Z, extruded along +Y", juce::String(z0) + " " + juce::String(z1));
    }
    {   // downstream features
        juce::String box, s, ringOuter, ringInner, cut; service->createBox(60, 60, 20, box, e);
        const auto top = faceToken(box, gp_Dir(0, 0, 1));
        check(!top.isEmpty() && service->createFaceSketch(box, top, s, e), "a sketch on the top face of a box", e);
        juce::String g1, g2; service->addSketchRectangle(s, 10, 10, 40, 40, g1, e); service->addSketchRectangle(s, 20, 20, 20, 20, g2, e);
        const double before = volumeOf(shapeOf(box));
        check(service->createCut(s, box, 5, false, false, cut, e) && nearRel(volumeOf(shapeOf(cut)), before - (1600 - 400) * 5), "a cut with a square ring leaves the island standing", juce::String(volumeOf(shapeOf(cut)), 3) + " " + e);
    }
    {   // revolve of a ring section
        juce::String s, g, hole, solid; service->createSketch("XZ", 0, s, e); service->addSketchRectangle(s, 10, 0, 20, 20, g, e); service->addSketchCircle(s, 20, 10, 4, hole, e);
        CadRevolveParameters p; juce::String r;
        const bool made = service->createRevolve(s, p, r, e);
        check(made && nearRel(volumeOf(shapeOf(r)), 2 * kPi * 20 * (400 - 16 * kPi)), "a profile with a hole revolves into a ring with a hole through it (Pappus volume)", juce::String(volumeOf(shapeOf(r)), 3) + " " + e);
    }

    // ======== 3. Sketch planes in 3D space ========
    juce::String freePlane, freeBox;
    {
        const bool made = plane(R"({"mode":"free","origin":[300,-200,150],"rotation":[30,0,45]})", freePlane, e);
        const auto info = service->sketchPlaneInfo(freePlane);
        check(made && (bool) info["ok"] && !(bool) info["associative"] && info["plane"].toString() == "CUSTOM", "a free plane is created away from every solid and is not associative", e + juce::JSON::toString(info));
        const auto o = readVec(info["origin"]);
        check(near2(o.X(), 300) && near2(o.Y(), -200) && near2(o.Z(), 150), "at the requested origin");
        const auto n = readVec(info["normal"]); const auto u = readVec(info["u"]); const auto v = readVec(info["v"]);
        gp_Trsf rx, rz; rx.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), 30 * kPi / 180); rz.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), 45 * kPi / 180);
        const auto all = rz.Multiplied(rx); const auto expected = gp_Vec(0, 0, 1).Transformed(all);
        check(near2(n.Dot(expected), 1.0, 1e-9) && near2(u.Crossed(v).Dot(n), 1.0, 1e-9), "oriented by the extrinsic X,Y,Z Euler angles, right-handed (u x v = normal)");
        const auto euler = info["rotationDegrees"];
        check(near2((double) euler[0], 30, 1e-6) && near2((double) euler[1], 0, 1e-6) && near2((double) euler[2], 45, 1e-6), "and reports the same angles back", juce::JSON::toString(euler));
        juce::String g; service->addSketchRectangle(freePlane, 0, 0, 20, 10, g, e);
        check(extrude(freePlane, 5, freeBox, e) && nearRel(volumeOf(shapeOf(freeBox)), 1000), "a rectangle sketched on it extrudes to the right volume", e);
        const auto expectedCentre = gp_Pnt(o.X(), o.Y(), o.Z()).Translated(u * 10 + v * 5 + n * 2.5), c = centreOf(shapeOf(freeBox));
        check(c.Distance(expectedCentre) < 1e-6, "and sits exactly where the plane's own axes put it in 3D space", juce::String(c.Distance(expectedCentre), 9));
    }
    juce::String boxA, boxId; service->createBox(40, 40, 40, boxId, e);
    const auto topToken = faceToken(boxId, gp_Dir(0, 0, 1)); const auto topNormal = gp_Dir(0, 0, 1);
    juce::String angled, angledSolid, angledBase;
    {
        const bool made = plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"relation\":\"angle\",\"angle\":45,\"about\":\"u\"}", angled, e);
        const auto info = service->sketchPlaneInfo(angled);
        const auto n = readVec(info["normal"]);
        check(made && near2(n.Dot(gp_Vec(topNormal)), std::cos(45 * kPi / 180), 1e-9), "a plane aligned to the top face and tilted 45 degrees is at 45 degrees to the model", e + juce::JSON::toString(info["normal"]));
        check(!(bool) info["associative"] && info["relationship"].toString().contains("does not follow") && info["relationship"].toString().contains("face"), "and says it is a one-time alignment, not associative", info["relationship"].toString());
        juce::String g; service->addSketchRectangle(angled, 0, 0, 15, 8, g, e);
        check(extrude(angled, 6, angledSolid, e) && nearRel(volumeOf(shapeOf(angledSolid)), 15 * 8 * 6), "a rectangle on the angled plane makes a solid feature", e);
        const auto o = readVec(info["origin"]), u = readVec(info["u"]), v = readVec(info["v"]);
        const auto expectedCentre = gp_Pnt(o.X(), o.Y(), o.Z()).Translated(u * 7.5 + v * 4 + n * 3);
        check(centreOf(shapeOf(angledSolid)).Distance(expectedCentre) < 1e-6, "which is placed on the tilted plane in 3D", juce::String(centreOf(shapeOf(angledSolid)).Distance(expectedCentre), 9));
    }
    {   // hinge about a straight top edge
        TopTools_IndexedMapOfShape edges; TopExp::MapShapes(shapeOf(boxId), TopAbs_EDGE, edges); int hinge = -1; gp_Pnt a, b;
        Bnd_Box bounds; BRepBndLib::Add(shapeOf(boxId), bounds); double x0, y0, z0, x1, y1, z1; bounds.Get(x0, y0, z0, x1, y1, z1);
        for (int i = 1; i <= edges.Extent() && hinge < 0; ++i)
        {
            BRepAdaptor_Curve curve(TopoDS::Edge(edges(i)));
            if (curve.GetType() != GeomAbs_Line) continue;
            a = curve.Value(curve.FirstParameter()); b = curve.Value(curve.LastParameter());
            if (near2(a.Z(), z1, 1e-6) && near2(b.Z(), z1, 1e-6) && std::abs(a.X() - b.X()) > 1) hinge = i - 1;
        }
        juce::String hinged;
        const bool made = hinge >= 0 && plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"rotate\":[{\"axis\":{\"type\":\"edge\",\"feature\":\"" + boxId + "\",\"edge\":" + juce::String(hinge) + "},\"angle\":45}]}", hinged, e);
        const auto info = service->sketchPlaneInfo(hinged); const auto n = readVec(info["normal"]);
        const gp_Vec edgeDir(a, b);
        const gp_Vec offsetToPlane(gp_Pnt((double) info["origin"][0], (double) info["origin"][1], (double) info["origin"][2]), a);
        check(made && near2(n.Dot(gp_Vec(topNormal)), std::cos(45 * kPi / 180), 1e-9) && near2(std::abs(n.Dot(edgeDir.Normalized())), 0.0, 1e-9) && near2(std::abs(offsetToPlane.Dot(n)), 0.0, 1e-6), "a plane hinged 45 degrees about a straight edge still contains that edge", e);
    }
    {
        juce::String perp;
        const bool made = plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"relation\":\"perpendicular\",\"about\":\"v\"}", perp, e);
        check(made && near2(readVec(service->sketchPlaneInfo(perp)["normal"]).Dot(gp_Vec(topNormal)), 0.0, 1e-9), "a perpendicular plane has its normal in the face", e);
        juce::String off; const bool offset = plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"offset\":25}", off, e);
        const auto info = service->sketchPlaneInfo(off);
        check(offset && near2((double) info["origin"][2], 40.0 + 25.0, 1e-6) && near2(readVec(info["normal"]).Z(), 1.0, 1e-9), "an offset plane is parallel to the face and 25 mm above it", e + juce::JSON::toString(info["origin"]));
        juce::String pts; const bool three = plane(R"({"mode":"points","points":[[0,0,100],[10,0,100],[0,10,110]]})", pts, e);
        const auto n = readVec(service->sketchPlaneInfo(pts)["normal"]);
        check(three && near2(n.Dot(gp_Vec(0, -1, 1).Normalized()), 1.0, 1e-9), "three points define a plane (normal from the right-hand rule)", e + juce::JSON::toString(service->sketchPlaneInfo(pts)["normal"]));
        juce::String line3; check(!plane(R"({"mode":"points","points":[[0,0,0],[1,1,1],[2,2,2]]})", line3, e) && e.contains("one line"), "three collinear points are refused", e);
        juce::String vert; const bool atVertex = plane("{\"base\":{\"type\":\"vertex\",\"feature\":\"" + boxId + "\",\"vertex\":0},\"normal\":[1,1,0]}", vert, e);
        TopTools_IndexedMapOfShape vs; TopExp::MapShapes(shapeOf(boxId), TopAbs_VERTEX, vs); const auto v0 = BRep_Tool::Pnt(TopoDS::Vertex(vs(1)));
        check(atVertex && near2((double) service->sketchPlaneInfo(vert)["origin"][0], v0.X()) && near2((double) service->sketchPlaneInfo(vert)["origin"][2], v0.Z()), "a plane through a vertex starts at that vertex", e);
        juce::String cyl, none; service->createCylinder(10, 20, cyl, e);
        TopTools_IndexedMapOfShape ce; TopExp::MapShapes(shapeOf(cyl), TopAbs_EDGE, ce); int curved = -1; for (int i = 1; i <= ce.Extent(); ++i) { BRepAdaptor_Curve cu(TopoDS::Edge(ce(i))); if (cu.GetType() != GeomAbs_Line) { curved = i - 1; break; } }
        check(!plane("{\"base\":{\"type\":\"edge\",\"feature\":\"" + cyl + "\",\"edge\":" + juce::String(curved) + "}}", none, e) && e.contains("not straight"), "a circular edge is refused as a plane normal, with a message", e);
        check(!plane(R"({"base":{"type":"face","feature":"nothing","face":"nothing/top"}})", none, e) && e.isNotEmpty(), "a face that does not exist is refused", e);
    }
    {   // associative vs one-time
        juce::String assoc, once, tmp;
        const bool a = plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"associate\":true,\"offset\":5,\"spin\":90}", assoc, e);
        const auto info = service->sketchPlaneInfo(assoc);
        check(a && info["plane"].toString() == "FACE" && (bool) info["associative"] && info["relationship"].toString().contains("follows") && near2((double) info["origin"][2], 45.0, 1e-6), "associative placement on a face is a persistent face attachment with its offset", e + juce::JSON::toString(info));
        const bool b = plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"offset\":5}", once, e);
        const double assocBefore = (double) service->sketchPlaneInfo(assoc)["origin"][2], onceBefore = (double) service->sketchPlaneInfo(once)["origin"][2];
        check(b && near2(assocBefore, onceBefore, 1e-9), "and the one-time alignment starts in the same place");
        check(service->setDimensions(boxId, 40, 40, 70, 0, e), "the body is made taller", e);
        const double assocAfter = (double) service->sketchPlaneInfo(assoc)["origin"][2], onceAfter = (double) service->sketchPlaneInfo(once)["origin"][2];
        check(near2(assocAfter, 75.0, 1e-6) && near2(onceAfter, onceBefore, 1e-9), "the associative plane follows the face; the one-time plane stays put", juce::String(assocAfter) + " / " + juce::String(onceAfter));
        service->setDimensions(boxId, 40, 40, 40, 0, e);
        const auto spun = service->sketchPlaneInfo(assoc);
        check(near2(readVec(spun["u"]).Dot(gp_Vec(0, 1, 0)), 1.0, 1e-6) || near2(readVec(spun["u"]).Dot(gp_Vec(0, -1, 0)), 1.0, 1e-6), "the spin turns the sketch axes about the normal", juce::JSON::toString(spun["u"]));
        check(service->setSketchPlane(assoc, obj({ { "offset", 8.0 } }), e) && near2((double) service->sketchPlaneInfo(assoc)["origin"][2], 48.0, 1e-6) && (bool) service->sketchPlaneInfo(assoc)["associative"], "changing only the offset of an associative plane keeps it associative", e);
        check(!plane("{\"mode\":\"free\",\"origin\":[0,0,0],\"associate\":true}", tmp, e) && e.contains("only be placed once"), "asking a free plane to be associative is refused plainly", e);
        check(!plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + boxId + "\",\"face\":\"" + topToken + "\"},\"associate\":true,\"relation\":\"angle\",\"angle\":45}", tmp, e) && e.contains("construction plane"), "an associative plane cannot be tilted in place; the message points to a construction plane", e);
        check(!plane("{\"base\":{\"type\":\"vertex\",\"feature\":\"" + boxId + "\",\"vertex\":0},\"associate\":true}", tmp, e) && e.contains("follow"), "a vertex cannot be followed, so associate is refused", e);
    }
    {   // associative placement on a construction plane
        juce::String body, refSketch; service->createBox(20, 20, 5, body, e);
        const auto made = service->referenceCommand(juce::JSON::parse("{\"action\":\"create\",\"parameters\":{\"kind\":\"plane\",\"name\":\"Datum\",\"origin\":[10,10,5],\"direction\":[0,0,1],\"association\":{\"type\":\"frame\",\"source\":\"" + body + "\"}}}"));
        const auto refId = made["id"].toString();
        const bool ok = !refId.isEmpty() && plane("{\"mode\":\"reference\",\"reference\":\"" + refId + "\",\"offset\":3}", refSketch, e);
        const auto info = service->sketchPlaneInfo(refSketch);
        check(ok && info["plane"].toString() == "REF" && (bool) info["associative"] && near2((double) info["origin"][2], 8.0, 1e-6), "a sketch placed on a construction plane is associative and keeps its offset", e + juce::JSON::toString(made));
        service->setPlacement(body, 100, 0, 0, 0, 0, 0, e);
        check(near2((double) service->sketchPlaneInfo(refSketch)["origin"][0], 110.0, 1e-6), "and follows the reference when its body moves", juce::JSON::toString(service->sketchPlaneInfo(refSketch)["origin"]));
    }
    {   // editing a plane
        juce::String p, g, s2; plane(R"({"mode":"free","origin":[0,0,0]})", p, e); service->addSketchRectangle(p, 0, 0, 10, 10, g, e);
        const auto before = service->sketchPlaneInfo(p);
        check(service->setSketchPlane(p, obj({ { "relation", "angle" }, { "angle", 10.0 }, { "about", "v" } }), e), "an existing plane is tilted in place", e);
        const auto after = service->sketchPlaneInfo(p);
        check(near2(readVec(after["normal"]).Dot(readVec(before["normal"])), std::cos(10 * kPi / 180), 1e-9), "by the requested angle", juce::JSON::toString(after["normal"]));
        check(service->undo(e) && near2(readVec(service->sketchPlaneInfo(p)["normal"]).Dot(readVec(before["normal"])), 1.0, 1e-9), "undo restores the plane", e);
        check(service->redo(e) && near2(readVec(service->sketchPlaneInfo(p)["normal"]).Dot(readVec(before["normal"])), std::cos(10 * kPi / 180), 1e-9), "redo reapplies it", e);
        check(service->createSketch("XY", 0, s2, e) && service->setSketchPlane(s2, obj({ { "shift", juce::var(vec(1, 2, 0)) } }), e) == false, "a malformed shift is refused", e);
        check(service->setSketchPlane(s2, obj({ { "offset", 4.0 } }), e) && sketchOf(s2).plane == "CUSTOM" && near2((double) service->sketchPlaneInfo(s2)["origin"][2], 4.0), "an origin-plane sketch can be moved off its plane and then holds a custom frame", e);
    }
    {   // save and reopen
        const auto file = folder.getChildFile("planes.djo"); file.deleteFile();
        juce::String refBody; (void) refBody;
        struct Snapshot { juce::String id; juce::var info; gp_Pnt centre; double volume; };
        std::vector<Snapshot> snapshots;
        for (const auto& s : { freePlane, angled })
        {
            const auto solid = s == freePlane ? freeBox : angledSolid;
            snapshots.push_back({ s, service->sketchPlaneInfo(s), centreOf(shapeOf(solid)), volumeOf(shapeOf(solid)) });
        }
        check(service->save(file, e), "the document with the free and the angled plane saves", e);
        auto reopened = std::make_shared<CadCommandService>();
        const bool loaded = reopened->load(file, e);
        bool same = loaded;
        for (size_t i = 0; same && i < snapshots.size(); ++i)
        {
            const auto info = reopened->document().sketchPlaneInfo(snapshots[i].id);
            for (const auto* key : { "origin", "u", "v", "normal" }) for (int k = 0; k < 3; ++k) same = same && near2((double) info[key][k], (double) snapshots[i].info[key][k], 1e-9);
            same = same && info["plane"] == snapshots[i].info["plane"] && info["relationship"] == snapshots[i].info["relationship"] && !(bool) info["associative"];
        }
        check(same, "and reopens with identical plane origin, axes and relationship text", e);
        const auto solidAfter = [&](const juce::String& id) { const auto* f = reopened->document().find(id); return f != nullptr ? f->shape : TopoDS_Shape(); };
        check(loaded && centreOf(solidAfter(angledSolid)).Distance(snapshots[1].centre) < 1e-6 && nearRel(volumeOf(solidAfter(angledSolid)), snapshots[1].volume) && centreOf(solidAfter(freeBox)).Distance(snapshots[0].centre) < 1e-6, "the solids built on them come back in the same place with the same volume", e);
        const auto* back = loaded ? reopened->document().findSketch(angled) : nullptr;
        check(back != nullptr && back->schema == 3 && back->plane == "CUSTOM", "the sketch is stored as schema 3 with its custom frame", back != nullptr ? juce::String(back->schema) : e);
    }
    {   // the Order 1 solver on a sketch on an arbitrary plane
        juce::String g, ln, cid2; const juce::String sp = angled;
        service->addSketchRectangle(sp, 30, 30, 10, 6, g, e);
        std::vector<CadSketchEntity> sides; for (const auto& en : sketchOf(sp).entities) if (en.groupId == g) sides.push_back(en);
        check(sides.size() == 4 && service->setSketchEntityDimension(sp, sides[0].id, 14, e) && near2(std::hypot(entityOf(sp, sides[0].id).x2 - entityOf(sp, sides[0].id).x1, entityOf(sp, sides[0].id).y2 - entityOf(sp, sides[0].id).y1), 14.0) && near2(entityOf(sp, sides[0].id).x1, 30.0), "the Order 1 solver still resolves a dimension on an angled plane", e);
        const bool conflict = service->addSketchConstraint(sp, "length", sides[0].id, {}, 9, cid2, e);
        juce::var st; service->sketchSolveStatus(sp, st, e);
        check(!conflict || st["state"].toString() == "conflicting" || st["state"].toString() == "redundant", "and still reports constraint state for it", st["state"].toString());
        check(extrude(sp, 2, ln, e) && ln.isNotEmpty(), "while the sketch still extrudes", e);
    }

    {   // save and reopen: every new geometry type, and the associative planes
        juce::String s, pt, ar, pg, sl, sp, ln, solid; service->createSketch("XY", 0, s, e);
        service->addSketchPoint(s, 1, 2, pt, e); service->addSketchArc(s, 0, 0, 10, 0, 0, 10, ar, e); service->addSketchPolygon(s, 40, 0, 5, 8, 15, pg, e);
        service->addSketchSlot(s, 0, 30, 20, 30, 6, sl, e); service->addSketchSpline(s, { { 60, 0 }, { 65, 7 }, { 72, 3 }, { 80, 9 } }, sp, e);
        service->setSketchConstruction(s, juce::StringArray(ar), true, e);
        const auto saved = sketchOf(s); const auto file = folder.getChildFile("geometry.djo"); file.deleteFile();
        check(service->save(file, e), "a sketch holding a point, an arc, a polygon, a slot, a spline and construction geometry saves", e);
        auto reopened = std::make_shared<CadCommandService>(); const bool loaded = reopened->load(file, e);
        const auto* back = loaded ? reopened->document().findSketch(s) : nullptr;
        bool same = back != nullptr && back->entities.size() == saved.entities.size() && back->constraints.size() == saved.constraints.size();
        juce::String why = back == nullptr ? juce::String("not loaded: ") + e : juce::String(saved.entities.size()) + "/" + juce::String(back->entities.size()) + " entities, " + juce::String(saved.constraints.size()) + "/" + juce::String(back->constraints.size()) + " constraints";
        for (size_t i = 0; same && i < saved.entities.size(); ++i)
        {
            const auto& a = saved.entities[i]; const auto& b = back->entities[i];
            same = a.id == b.id && a.type == b.type && a.construction == b.construction && a.groupId == b.groupId && a.fit.size() == b.fit.size() && near2(a.x1, b.x1, 1e-12) && near2(a.y1, b.y1, 1e-12) && near2(a.x2, b.x2, 1e-12) && near2(a.y2, b.y2, 1e-12) && near2(a.cx1, b.cx1, 1e-12) && near2(a.cy1, b.cy1, 1e-12) && near2(a.radius, b.radius, 1e-12);
            for (size_t k = 0; same && k < a.fit.size(); ++k) same = near2(a.fit[k], b.fit[k], 1e-12);
            if (!same) why = a.id + " " + a.type + ": " + juce::String(a.x1, 17) + "," + juce::String(a.y1, 17) + " vs " + juce::String(b.x1, 17) + "," + juce::String(b.y1, 17) + " r " + juce::String(a.radius, 17) + " vs " + juce::String(b.radius, 17);
        }
        check(same && back->schema == 3, "and reopens identical to 1e-12 mm (the JSON precision), as sketch schema 3", why + (back != nullptr ? " schema " + juce::String(back->schema) : juce::String()));
        juce::var st; juce::String err; if (loaded) reopened->sketchSolveStatus(s, st, err);
        check(loaded && st["state"].toString().isNotEmpty() && err.isEmpty(), "the Order 1 solver reads the reopened sketch", st["state"].toString() + err);
   }
    {   // an older sketch (no new features) is still written as schema 2 so earlier builds can read it
        juce::String s, l; service->createSketch("XY", 0, s, e); service->addSketchLine(s, 0, 0, 5, 5, l, e);
        const auto file = folder.getChildFile("legacy.djo"); file.deleteFile(); service->save(file, e);
        auto reopened = std::make_shared<CadCommandService>(); const bool loaded = reopened->load(file, e);
        const auto* back = loaded ? reopened->document().findSketch(s) : nullptr;
        check(back != nullptr && back->schema == 2, "a sketch that uses none of the new features is still stored as schema 2", e);
    }
    {   // associative planes survive reopen and keep following
        juce::String body, faceSketch, refBody, refSketch; service->createBox(30, 30, 10, body, e);
        const auto token = faceToken(body, gp_Dir(0, 0, 1));
        plane("{\"base\":{\"type\":\"face\",\"feature\":\"" + body + "\",\"face\":\"" + token + "\"},\"associate\":true,\"offset\":4,\"spin\":30}", faceSketch, e);
        service->createBox(20, 20, 5, refBody, e);
        const auto made = service->referenceCommand(juce::JSON::parse("{\"action\":\"create\",\"parameters\":{\"kind\":\"plane\",\"name\":\"Datum\",\"origin\":[10,10,5],\"direction\":[0,0,1],\"association\":{\"type\":\"frame\",\"source\":\"" + refBody + "\"}}}"));
        plane("{\"mode\":\"reference\",\"reference\":\"" + made["id"].toString() + "\",\"offset\":2,\"spin\":15}", refSketch, e);
        const auto file = folder.getChildFile("associative.djo"); file.deleteFile();
        const auto faceBefore = service->sketchPlaneInfo(faceSketch), refBefore = service->sketchPlaneInfo(refSketch);
        auto reopened = std::make_shared<CadCommandService>(); const bool loaded = service->save(file, e) && reopened->load(file, e);
        const auto faceAfter = loaded ? reopened->document().sketchPlaneInfo(faceSketch) : juce::var(), refAfter = loaded ? reopened->document().sketchPlaneInfo(refSketch) : juce::var();
        bool equal = loaded;
        for (const auto* key : { "origin", "u", "v", "normal" }) for (int k = 0; k < 3; ++k) equal = equal && near2((double) faceAfter[key][k], (double) faceBefore[key][k], 1e-9) && near2((double) refAfter[key][k], (double) refBefore[key][k], 1e-9);
        check(equal && faceAfter["plane"].toString() == "FACE" && refAfter["plane"].toString() == "REF" && (bool) faceAfter["associative"] && (bool) refAfter["associative"] && near2((double) faceAfter["spin"], 30) && near2((double) faceAfter["offset"], 4), "the face-attached and construction-plane sketches reopen in the same place, still associative, with offset and spin", e);
        if (loaded)
        {
            reopened->setDimensions(body, 30, 30, 25, 0, e); reopened->setPlacement(refBody, 0, 50, 0, 0, 0, 0, e);
            check(near2((double) reopened->document().sketchPlaneInfo(faceSketch)["origin"][2], 29.0, 1e-6) && near2((double) reopened->document().sketchPlaneInfo(refSketch)["origin"][1], 60.0, 1e-6), "and they keep following after reopening", juce::JSON::toString(reopened->document().sketchPlaneInfo(faceSketch)["origin"]) + " " + juce::JSON::toString(reopened->document().sketchPlaneInfo(refSketch)["origin"]));
        }
    }
    {   // undo and redo of creating a plane
        juce::String p; const auto count = service->document().sketchData().size();
        plane(R"({"mode":"free","origin":[1,2,3]})", p, e);
        check(service->undo(e) && service->document().findSketch(p) == nullptr && service->document().sketchData().size() == count, "undo removes a created plane", e);
        check(service->redo(e) && service->document().findSketch(p) != nullptr && near2((double) service->sketchPlaneInfo(p)["origin"][2], 3.0), "redo brings it back in place", e);
    }
    {   // a bad specification changes nothing
        juce::String p; plane(R"({"mode":"free","origin":[1,2,3]})", p, e); const auto before = service->sketchPlaneInfo(p);
        check(!service->setSketchPlane(p, obj({ { "relation", "sideways" } }), e) && e.isNotEmpty() && near2((double) service->sketchPlaneInfo(p)["origin"][0], (double) before["origin"][0], 1e-12), "a refused plane edit leaves the plane untouched", e);
        check(!service->setSketchPlane(p, obj({ { "offset", std::nan("") } }), e), "a non-finite offset is refused", e);
        check(!plane(R"({"mode":"free","origin":[1,2]})", p, e) && e.contains("three"), "a malformed origin is refused with a message", e);
    }

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", juce::var(rows) } });
    return failed == 0;
}
}
