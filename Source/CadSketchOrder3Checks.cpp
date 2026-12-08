#include "CadDocument.h"
#include "CadSketchGeometry.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>

// Focused checks for Advanced Sketching Order 3 (--cad-sketch-order3-check): the geometric constraints, their behaviour on slots, polygons, rectangles
// and splines, diagnostics, editing, persistence and sketch-local solving on rotated planes, all through the CadCommandService calls the application
// and its API use.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
bool near2(double a, double b, double tolerance = 1.0e-6) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance; }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
constexpr double kPi = 3.14159265358979323846;
double lengthOf(const CadSketchEntity& l) { return std::hypot(l.x2 - l.x1, l.y2 - l.y1); }
// Distance of (px, py) from the infinite line through the entity's ends.
double distanceToLine(const CadSketchEntity& l, double px, double py) { return std::abs((l.x2 - l.x1) * (py - l.y1) - (l.y2 - l.y1) * (px - l.x1)) / lengthOf(l); }
double sine(const CadSketchEntity& a, const CadSketchEntity& b) { return ((a.x2 - a.x1) * (b.y2 - b.y1) - (a.y2 - a.y1) * (b.x2 - b.x1)) / (lengthOf(a) * lengthOf(b)); }
double cosine(const CadSketchEntity& a, const CadSketchEntity& b) { return ((a.x2 - a.x1) * (b.x2 - b.x1) + (a.y2 - a.y1) * (b.y2 - b.y1)) / (lengthOf(a) * lengthOf(b)); }
double degrees(double radians) { return radians * 180.0 / kPi; }
}

bool runCadSketchOrder3Check(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-order3-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto sketchOf = [&](const juce::String& id) -> const CadSketch& { return *service->document().findSketch(id); };
    const auto entityOf = [&](const juce::String& sketch, const juce::String& id) -> const CadSketchEntity&
    { for (const auto& entity : sketchOf(sketch).entities) if (entity.id == id) return entity; static CadSketchEntity none; return none; };
    const auto snapshot = [&]
    {
        juce::String s;
        for (const auto& sk : service->document().sketchData())
        {
            s << sk.id << "|" << sk.plane;
            for (const auto& en : sk.entities) { s << ";" << en.id << "," << en.x1 << "," << en.y1 << "," << en.x2 << "," << en.y2 << "," << en.cx1 << "," << en.cy1 << "," << en.radius; for (const auto v : en.fit) s << "," << v; }
            for (const auto& c : sk.constraints) s << ";" << c.id << "," << c.type << "," << c.firstEntity << "," << c.secondEntity << "," << c.thirdEntity << "," << c.value;
        }
        return s;
    };
    const auto status = [&](const juce::String& sketch) { juce::var v; juce::String err; service->sketchSolveStatus(sketch, v, err); return v; };
    const auto line = [&](const juce::String& sk, double x1, double y1, double x2, double y2) { juce::String id, err; if (!service->addSketchLine(sk, x1, y1, x2, y2, id, err)) { progress.appendText("line failed: " + err + "\n"); id = {}; } return id; };
    const auto circle = [&](const juce::String& sk, double x, double y, double r) { juce::String id, err; service->addSketchCircle(sk, x, y, r, id, err); return id; };
    const auto add = [&](const juce::String& sk, const char* type, const juce::String& a, const juce::String& b, double value = 0.0, const juce::String& third = {})
    { juce::String cid; e.clear(); return service->addSketchConstraint(sk, type, a, b, value, cid, e, third) ? cid : juce::String(); };
    const auto newSketch = [&](const juce::String& plane = "XY") { juce::String sk; service->createSketch(plane, 0, sk, e); return sk; };
    const auto centreDistance = [&](const CadSketchEntity& a, const CadSketchEntity& b)
    {
        const double ax = a.type == "arc" ? a.cx1 : a.x1, ay = a.type == "arc" ? a.cy1 : a.y1, bx = b.type == "arc" ? b.cx1 : b.x1, by = b.type == "arc" ? b.cy1 : b.y1;
        return std::hypot(bx - ax, by - ay);
    };
    const auto stateOf = [&](const juce::String& sk, const juce::String& cid) -> juce::String
    {
        juce::var list; juce::String err; service->document().sketchConstraintList(sk, list, err);
        for (const auto& c : *list["constraints"].getArray()) if (c["id"].toString() == cid) return c["state"].toString();
        return "missing";
    };

    // ======== 1. Parallel, perpendicular, collinear, equal length ========
    {
        const auto sk = newSketch();
        const auto l1 = line(sk, 0, 0, 10, 0), l2 = line(sk, 0, 5, 8, 9), l3 = line(sk, 20, 0, 25, 3), l4 = line(sk, 2, 3, 7, 4), l5 = line(sk, 0, 10, 6, 10);
        const auto before = entityOf(sk, l1);
        const auto cp = add(sk, "parallel", l1, l2);
        check(!cp.isEmpty() && near2(sine(entityOf(sk, l1), entityOf(sk, l2)), 0.0, 1e-9), "parallel: the second line turns to the first", e);
        check(near2(entityOf(sk, l1).x2, before.x2, 1e-9) && near2(entityOf(sk, l1).y2, before.y2, 1e-9), "the first line is the reference: it stays put");
        const auto cq = add(sk, "perpendicular", l1, l3);
        check(!cq.isEmpty() && near2(cosine(entityOf(sk, l1), entityOf(sk, l3)), 0.0, 1e-9), "perpendicular: the second line turns square to the first", e);
        check(!add(sk, "collinear", l1, l4).isEmpty() && near2(distanceToLine(entityOf(sk, l1), entityOf(sk, l4).x1, entityOf(sk, l4).y1), 0.0, 1e-9) && near2(distanceToLine(entityOf(sk, l1), entityOf(sk, l4).x2, entityOf(sk, l4).y2), 0.0, 1e-9), "collinear: both ends of the second line are on the first", e);
        check(!add(sk, "equalLength", l1, l5).isEmpty() && near2(lengthOf(entityOf(sk, l5)), 10.0, 1e-9), "equal length", e);
        const auto again = add(sk, "parallel", l1, l2);
        check(!again.isEmpty() && status(sk)["state"].toString() == "redundant" && stateOf(sk, again) == "redundant", "a repeated relation is accepted and reported as redundant", status(sk)["summary"].toString());
        check(!add(sk, "parallel", l1, l1).isEmpty() == false && e.isNotEmpty(), "parallel needs two different lines", e);
        check(!add(sk, "parallel", l1, circle(sk, 40, 40, 3)).isEmpty() == false && e.contains("two different lines"), "parallel with a circle is refused with a reason", e);
    }

    // ======== 2. Tangent: line and arc ========
    {
        const auto sk = newSketch(); juce::String arc; service->addSketchArc(sk, 0, 0, 10, 0, 0, 20, arc, e);
        const auto l = line(sk, 12, -4, 13, 6);
        const auto before = entityOf(sk, arc);
        const auto ct = add(sk, "tangent", arc, l);
        check(!ct.isEmpty() && near2(distanceToLine(entityOf(sk, l), entityOf(sk, arc).cx1, entityOf(sk, arc).cy1), entityOf(sk, arc).radius, 1e-8), "tangent line/arc: the line touches the arc's circle", e);
        check(near2(entityOf(sk, arc).radius, before.radius, 1e-9) && near2(entityOf(sk, arc).x2, before.x2, 1e-9), "the arc (the reference) is unchanged");
        check(service->moveSketchPoint(sk, arc + ":c1", 3, 2, e) && near2(distanceToLine(entityOf(sk, l), entityOf(sk, arc).cx1, entityOf(sk, arc).cy1), entityOf(sk, arc).radius, 1e-8)
              && near2(std::hypot(entityOf(sk, arc).x1 - entityOf(sk, arc).cx1, entityOf(sk, arc).y1 - entityOf(sk, arc).cy1), entityOf(sk, arc).radius, 1e-8), "moving the arc centre keeps the line tangent and the arc ends on its circle", e);
        check(service->setSketchEntityDimension(sk, arc, 6, e) && near2(entityOf(sk, arc).radius, 6.0, 1e-9) && near2(distanceToLine(entityOf(sk, l), entityOf(sk, arc).cx1, entityOf(sk, arc).cy1), 6.0, 1e-8), "changing the radius keeps it tangent", e);
        const auto l2 = line(sk, -30, 0, -20, 40);
        check(!add(sk, "tangent", l, l2).isEmpty() == false && e.contains("Tangent"), "a line is not tangent to a line (clear refusal)", e);
    }

    // ======== 3. Tangent: circular entities ========
    {
        const auto sk = newSketch(); const auto c1 = circle(sk, 0, 0, 10), c2 = circle(sk, 25, 3, 8), c3 = circle(sk, 1, 0.5, 3);
        check(!add(sk, "tangent", c1, c2).isEmpty() && near2(centreDistance(entityOf(sk, c1), entityOf(sk, c2)), 18.0, 1e-8), "tangent circle/circle (outside): centres are r1 + r2 apart", e);
        check(!add(sk, "tangent", c1, c3).isEmpty() && near2(centreDistance(entityOf(sk, c1), entityOf(sk, c3)), 7.0, 1e-8), "tangent circle/circle (inside): centres are |r1 - r2| apart", e);
        check(service->setSketchEntityDimension(sk, c1, 12, e) && near2(centreDistance(entityOf(sk, c1), entityOf(sk, c2)), 20.0, 1e-8) && near2(centreDistance(entityOf(sk, c1), entityOf(sk, c3)), 9.0, 1e-8), "a radius edit keeps both circles tangent", e);
        juce::String arcA, arcB; service->addSketchArc(sk, 60, 0, 70, 0, 60, 10, arcA, e); service->addSketchArc(sk, 85, 0, 77, 0, 85, 8, arcB, e);
        check(!add(sk, "tangent", arcA, arcB).isEmpty() && near2(centreDistance(entityOf(sk, arcA), entityOf(sk, arcB)), entityOf(sk, arcA).radius + entityOf(sk, arcB).radius, 1e-8), "tangent arc/arc", e);
    }

    // ======== 4. Concentric and equal radius ========
    {
        const auto sk = newSketch(); const auto ca = circle(sk, 0, 0, 5); juce::String arc; service->addSketchArc(sk, 7, 7, 12, 7, 7, 12, arc, e);
        check(!add(sk, "concentric", ca, arc).isEmpty() && near2(entityOf(sk, arc).cx1, 0.0, 1e-9) && near2(entityOf(sk, arc).cy1, 0.0, 1e-9) && near2(std::hypot(entityOf(sk, arc).x1, entityOf(sk, arc).y1), entityOf(sk, arc).radius, 1e-8), "concentric circle/arc: centres coincide and the arc stays valid", e);
        check(!add(sk, "equalRadius", ca, arc).isEmpty() && near2(entityOf(sk, arc).radius, 5.0, 1e-8) && near2(std::hypot(entityOf(sk, arc).x2, entityOf(sk, arc).y2), 5.0, 1e-8), "equal radius circle/arc", e);
        check(service->setSketchEntityDimension(sk, ca, 9, e) && near2(entityOf(sk, arc).radius, 9.0, 1e-8) && near2(entityOf(sk, arc).cx1, 0.0, 1e-8), "editing one radius drives the other", e);
        const auto cz = circle(sk, 30, 30, 4);
        check(!add(sk, "concentric", ca, cz).isEmpty() && near2(entityOf(sk, cz).x1, 0.0, 1e-9), "concentric circle/circle", e);
    }

    // ======== 5. Midpoint and symmetry ========
    {
        const auto sk = newSketch(); const auto l = line(sk, 0, 0, 10, 4); juce::String p; service->addSketchPoint(sk, 3, 3, p, e);
        check(!add(sk, "midpoint", p, l).isEmpty() && near2(entityOf(sk, p).x1, 5.0, 1e-9) && near2(entityOf(sk, p).y1, 2.0, 1e-9), "midpoint: the point goes to the middle of the line", e);
        check(service->moveSketchPoint(sk, l + ":p2", 20, 10, e) && near2(entityOf(sk, p).x1, 10.0, 1e-8) && near2(entityOf(sk, p).y1, 5.0, 1e-8), "and follows when the line is edited", e);
        const auto m2 = line(sk, 0, 10, 4, 12);
        check(!add(sk, "midpoint", m2 + ":p2", l).isEmpty() && near2(entityOf(sk, m2).x2, 10.0, 1e-8) && near2(entityOf(sk, m2).y2, 5.0, 1e-8) && near2(entityOf(sk, l).x2, 20.0, 1e-9), "midpoint with a line endpoint", e);
        juce::String a, b; service->addSketchPoint(sk, 2, 3, a, e); service->addSketchPoint(sk, 7, 1, b, e);
        check(!add(sk, "symmetric", a, b, 0, "axis:x").isEmpty() && near2(entityOf(sk, b).x1, 2.0, 1e-9) && near2(entityOf(sk, b).y1, -3.0, 1e-9), "symmetric about the horizontal axis", e);
        check(service->setSketchEntityPosition(sk, a, 4, 6, e) && near2(entityOf(sk, b).x1, 4.0, 1e-8) && near2(entityOf(sk, b).y1, -6.0, 1e-8), "the mirror point follows an edit", e);
        juce::String c, d; service->addSketchPoint(sk, 1, 4, c, e); service->addSketchPoint(sk, 5, 2, d, e); const auto axis = line(sk, 0, 30, 10, 40);
        check(!add(sk, "symmetric", c, d, 0, axis).isEmpty() && near2(distanceToLine(entityOf(sk, axis), entityOf(sk, c).x1, entityOf(sk, c).y1), distanceToLine(entityOf(sk, axis), entityOf(sk, d).x1, entityOf(sk, d).y1), 1e-8)
              && near2((entityOf(sk, d).x1 - entityOf(sk, c).x1) * (entityOf(sk, axis).x2 - entityOf(sk, axis).x1) + (entityOf(sk, d).y1 - entityOf(sk, c).y1) * (entityOf(sk, axis).y2 - entityOf(sk, axis).y1), 0.0, 1e-7), "symmetric about a line", e);
        juce::String f, g; service->addSketchPoint(sk, 1, 1, f, e); service->addSketchPoint(sk, 9, 1, g, e);
        check(!add(sk, "symmetric", f, g, 0, "axis:y").isEmpty() && near2(entityOf(sk, g).x1, -1.0, 1e-9) && near2(entityOf(sk, g).y1, 1.0, 1e-9), "symmetric about the vertical axis", e);
    }

    // ======== 6. Angles ========
    {
        const auto sk = newSketch(); const auto l = line(sk, 0, 0, 10, 0);
        add(sk, "length", l, {}, 10.0);
        const auto ca = add(sk, "angle", l, {}, 30.0);
        check(!ca.isEmpty() && near2(degrees(std::atan2(entityOf(sk, l).y2 - entityOf(sk, l).y1, entityOf(sk, l).x2 - entityOf(sk, l).x1)), 30.0, 1e-7) && near2(lengthOf(entityOf(sk, l)), 10.0, 1e-8), "angle of a line to the horizontal", e);
        check(service->setSketchConstraintValue(sk, ca, 60.0, e) && near2(entityOf(sk, l).x2, 5.0, 1e-7) && near2(entityOf(sk, l).y2, 10 * std::sin(kPi / 3), 1e-7), "the angle is editable (value 30 to 60)", e);
        check(!service->setSketchConstraintValue(sk, ca, 400.0, e) && e.isNotEmpty() && near2(entityOf(sk, l).x2, 5.0, 1e-7), "an out-of-range angle is refused and nothing changes", e);
        const auto la = line(sk, 20, 0, 30, 0), lb = line(sk, 20, 0, 27, 3);
        const auto cb = add(sk, "angle", la, lb, 45.0);
        check(!cb.isEmpty() && near2(degrees(std::atan2(sine(entityOf(sk, la), entityOf(sk, lb)), cosine(entityOf(sk, la), entityOf(sk, lb)))), 45.0, 1e-7), "angle between two lines (directed, first to second)", e);
        check(service->setSketchConstraintValue(sk, cb, 120.0, e) && near2(degrees(std::atan2(sine(entityOf(sk, la), entityOf(sk, lb)), cosine(entityOf(sk, la), entityOf(sk, lb)))), 120.0, 1e-7), "and re-valued", e);
        juce::String arc; service->addSketchArc(sk, 0, 40, 10, 40, 0, 50, arc, e); add(sk, "radius", arc, {}, 10.0);
        const auto cc = add(sk, "angle", arc, {}, 135.0);
        check(!cc.isEmpty() && near2(degrees(sketchgeom::arcSweep(entityOf(sk, arc))), 135.0, 1e-6) && near2(entityOf(sk, arc).radius, 10.0, 1e-8), "angle of an arc is its sweep", e);
        { const auto lc = line(sk, 60, 0, 70, 2), ld = line(sk, 60, 9, 71, 14); const auto cr = add(sk, "parallel", lc, ld); check(!cr.isEmpty() && !service->setSketchConstraintValue(sk, cr, 5.0, e) && e.contains("value"), "a relation without a value refuses a value edit", e); }
    }

    // ======== 7. Point on line / circle / arc / curve ========
    {
        const auto sk = newSketch(); const auto l = line(sk, 0, 0, 10, 10); juce::String p, q, r, s; service->addSketchPoint(sk, 8, 3, p, e);
        check(!add(sk, "pointOn", p, l).isEmpty() && near2(distanceToLine(entityOf(sk, l), entityOf(sk, p).x1, entityOf(sk, p).y1), 0.0, 1e-9) && near2(entityOf(sk, l).x2, 10.0, 1e-9), "point on line: the point moves onto it, the line stays", e);
        const auto c = circle(sk, 30, 0, 5); service->addSketchPoint(sk, 40, 3, q, e);
        check(!add(sk, "pointOn", q, c).isEmpty() && near2(std::hypot(entityOf(sk, q).x1 - 30, entityOf(sk, q).y1), 5.0, 1e-8), "point on circle", e);
        juce::String arc; service->addSketchArc(sk, 0, 30, 10, 30, 0, 40, arc, e); service->addSketchPoint(sk, 3, 33, r, e);
        check(!add(sk, "pointOn", r, arc).isEmpty() && near2(std::hypot(entityOf(sk, r).x1 - 0, entityOf(sk, r).y1 - 30), 10.0, 1e-8), "point on arc", e);
        juce::String bez; service->addSketchBezier(sk, 0, 60, 5, 70, 15, 70, 20, 60, bez, e); service->addSketchPoint(sk, 10, 62, s, e);
        const auto& b = entityOf(sk, bez);
        const auto onCurve = [&](double px, double py) { double best = 1e9; for (int k = 0; k <= 4000; ++k) { const double t = k / 4000.0, u = 1 - t; best = std::min(best, std::hypot(px - (u*u*u*b.x1 + 3*u*u*t*b.cx1 + 3*u*t*t*b.cx2 + t*t*t*b.x2), py - (u*u*u*b.y1 + 3*u*u*t*b.cy1 + 3*u*t*t*b.cy2 + t*t*t*b.y2))); } return best; };
        check(!add(sk, "pointOn", s, bez).isEmpty() && onCurve(entityOf(sk, s).x1, entityOf(sk, s).y1) < 1e-3, "point on a Bezier curve", e);
        juce::String spl; service->addSketchSpline(sk, { { 0, 100 }, { 10, 108 }, { 20, 100 } }, spl, e); juce::String t; service->addSketchPoint(sk, 10, 102, t, e);
        check(add(sk, "pointOn", t, spl).isEmpty() && e.contains("spline"), "point on a spline is refused with a clear message (listed as remaining work)", e);
    }

    // ======== 8. Slots ========
    const auto slotScenario = [&](const juce::String& sk, double& dof, double& tangentError, double& volume, double& widthAfter)
    {
        juce::String group, grp2; service->addSketchSlot(sk, 0, 0, 30, 0, 10, group, e);
        std::vector<CadSketchEntity> lines, arcs;
        for (const auto& en : sketchOf(sk).entities) if (en.groupId == group) (en.type == "line" ? lines : arcs).push_back(en);
        dof = (double) status(sk)["degreesOfFreedom"];
        progress.appendText("slot status: " + status(sk)["summary"].toString() + " constraints=" + juce::String((int) sketchOf(sk).constraints.size()) + "\n");
        const auto measure = [&]
        {
            double worst = 0.0; lines.clear(); arcs.clear();
            for (const auto& en : sketchOf(sk).entities) if (en.groupId == group) (en.type == "line" ? lines : arcs).push_back(en);
            for (const auto& l : lines) for (const auto& a : arcs) worst = std::max(worst, std::abs(distanceToLine(l, a.cx1, a.cy1) - a.radius));
            return worst;
        };
        tangentError = measure();
        // Edits: widen the slot (radius of one cap), then drag a cap centre.
        service->setSketchEntityDimension(sk, arcs[0].id, 4, e);
        widthAfter = entityOf(sk, arcs[1].id).radius * 2.0;
        tangentError = std::max(tangentError, measure());
        service->moveSketchPoint(sk, arcs[1].id + ":c1", 5, 12, e);
        tangentError = std::max(tangentError, measure());
        for (const auto& l : lines) tangentError = std::max(tangentError, lengthOf(entityOf(sk, l.id)) < 1e-6 ? 1.0 : 0.0);
        juce::String solid, err; volume = service->createExtrude(sk, 2.0, false, solid, err) ? volumeOf(service->document().find(solid)->shape) : -1.0;
        return arcs[1].id;
    };
    double slotDof = 0, slotTangent = 0, slotVolume = 0, slotWidth = 0; juce::String slotCapId;
    {
        const auto sk = newSketch(); slotCapId = slotScenario(sk, slotDof, slotTangent, slotVolume, slotWidth);
        check(near2(slotDof, 5.0), "a slot has five degrees of freedom (centre line and width)", juce::String(slotDof));
        check(slotTangent < 1e-7, "the slot sides stay tangent to both end arcs after a width edit and after dragging a cap", juce::String(slotTangent, 12));
        check(near2(slotWidth, 8.0, 1e-8), "the caps keep equal radii (one radius edit widens the whole slot)", juce::String(slotWidth));
        // The slot is now a skew slot of centre distance d with radius 4: area = d * 8 + pi * 16.
        const auto& caps = [&] { static std::vector<CadSketchEntity> v; v.clear(); for (const auto& en : sketchOf(sk).entities) if (en.type == "arc") v.push_back(en); return v; }();
        const double d = std::hypot(caps[1].cx1 - caps[0].cx1, caps[1].cy1 - caps[0].cy1);
        check(near2(slotVolume, (d * 8.0 + kPi * 16.0) * 2.0, 1e-3), "the edited slot still extrudes to the correct solid", juce::String(slotVolume) + " vs " + juce::String((d * 8.0 + kPi * 16.0) * 2.0));
    }

    // ======== 9. Polygons and rectangles ========
    {
        const auto sk = newSketch(); juce::String group; service->addSketchPolygon(sk, 0, 0, 6, 10, 0, group, e);
        std::vector<juce::String> sides; for (const auto& en : sketchOf(sk).entities) if (en.groupId == group && en.type == "line") sides.push_back(en.id);
        check(near2((double) status(sk)["degreesOfFreedom"], 4.0), "a regular polygon has four degrees of freedom (centre, size, turn)", status(sk)["summary"].toString());
        check(service->moveSketchPoint(sk, sides[0] + ":p1", 12, 1, e), "dragging a polygon corner is accepted", e);
        double lo = 1e9, hi = 0; for (const auto& id : sides) { lo = std::min(lo, lengthOf(entityOf(sk, id))); hi = std::max(hi, lengthOf(entityOf(sk, id))); }
        check(hi - lo < 1e-7 && hi > 5.0, "and the polygon stays regular (all sides equal)", juce::String(hi - lo, 12) + " side " + juce::String(hi));
        juce::String solid, err;
        check(service->createExtrude(sk, 1.0, false, solid, err) && near2(volumeOf(service->document().find(solid)->shape), 1.5 * std::sqrt(3.0) * hi * hi, 1e-4), "the polygon extrudes to the area of a regular hexagon of that side", err);
        const auto rs = newSketch(); juce::String rect; service->addSketchRectangle(rs, 0, 0, 20, 10, rect, e);
        std::vector<juce::String> ids; for (const auto& en : sketchOf(rs).entities) if (en.groupId == rect) ids.push_back(en.id);
        juce::StringArray result; juce::var parameters = obj({ { "x", 0.0 }, { "y", 0.0 }, { "angle", 30.0 } });
        check(service->document().editSketchGeometry(rs, juce::StringArray(ids.data(), (int) ids.size()), "rotate", parameters, result, e), "a rectangle can be rotated", e);
        int perpendicular = 0; for (const auto& c : sketchOf(rs).constraints) if (c.type == "perpendicular") ++perpendicular;
        check(perpendicular == 3, "rotation leaves explicit Perpendicular constraints on the rectangle (inspectable and deletable)", juce::String(perpendicular));
        check(service->setSketchEntityDimension(rs, ids[0], 40, e) && near2(cosine(entityOf(rs, ids[0]), entityOf(rs, ids[1])), 0.0, 1e-8) && near2(cosine(entityOf(rs, ids[1]), entityOf(rs, ids[2])), 0.0, 1e-8), "editing the rotated rectangle keeps its right angles", e);
    }

    // ======== 10. Spline end tangency and continuity ========
    {
        const auto sk = newSketch(); juce::String spl, spl2, splC;
        service->addSketchSpline(sk, { { 0, 0 }, { 10, 8 }, { 20, 8 }, { 30, 0 } }, spl, e);
        const auto l = line(sk, 30, 0, 40, -6);
        const auto fitBefore = entityOf(sk, spl).fit;
        const auto endDirection = [&](const juce::String& id, bool first)
        {
            const auto o = sketchgeom::splineOutline(entityOf(sk, id), 4000); const size_t n = o.size();
            const double dx = first ? o[1].first - o[0].first : o[n - 1].first - o[n - 2].first, dy = first ? o[1].second - o[0].second : o[n - 1].second - o[n - 2].second;
            const double len = std::hypot(dx, dy); return std::pair<double, double>(dx / len, dy / len);
        };
        check(!add(sk, "coincident", l + ":p1", spl + ":p2").isEmpty(), "a spline end can be joined to a line", e);
        check(!add(sk, "tangent", l, spl + ":p2").isEmpty(), "tangent: spline end to a line", e);
        {
            const auto d = endDirection(spl, false); const auto ln = entityOf(sk, l); const double lx = (ln.x2 - ln.x1) / lengthOf(ln), ly = (ln.y2 - ln.y1) / lengthOf(ln);
            check(std::abs(d.first * ly - d.second * lx) < 2e-3 && d.first * lx + d.second * ly > 0.99, "the fitted curve leaves along the line", juce::String(d.first * ly - d.second * lx, 6));
        }
        {
            double worst = 0; const auto& fit = entityOf(sk, spl).fit; for (size_t i = 0; i < fit.size() && i < fitBefore.size(); ++i) worst = std::max(worst, std::abs(fit[i] - fitBefore[i]));
            check(worst < 1e-9, "the spline's fit points are not disturbed (the end direction is what changed)", juce::String(worst, 12));
        }
        check(service->moveSketchPoint(sk, l + ":p2", 41, -1, e), "moving the far end of the line is accepted", e);
        {
            const auto d = endDirection(spl, false); const auto ln = entityOf(sk, l); const double lx = (ln.x2 - ln.x1) / lengthOf(ln), ly = (ln.y2 - ln.y1) / lengthOf(ln);
            check(std::abs(d.first * ly - d.second * lx) < 2e-3 && std::hypot(entityOf(sk, spl).x2 - ln.x1, entityOf(sk, spl).y2 - ln.y1) < 1e-8, "and the spline follows: still tangent and still joined", juce::String(d.first * ly - d.second * lx, 6));
        }
        service->addSketchSpline(sk, { { 30, 0 }, { 40, -8 }, { 50, -8 }, { 60, 0 } }, spl2, e);
        check(!add(sk, "coincident", spl2 + ":p1", spl + ":p2").isEmpty() && !add(sk, "tangent", spl, spl2 + ":p1").isEmpty(), "tangent: spline end to spline end (continuity)", e);
        {
            const auto a = endDirection(spl, false), b = endDirection(spl2, true);
            check(std::abs(a.first * b.second - a.second * b.first) < 2e-3 && a.first * b.first + a.second * b.second > 0.99, "the two splines meet without a kink", juce::String(a.first * b.second - a.second * b.first, 6));
        }
        service->addSketchSpline(sk, { { 0, 30 }, { 10, 35 }, { 20, 35 } }, splC, e); const auto circ = circle(sk, 20, 45, 10);
        check(!add(sk, "pointOn", splC + ":p2", circ).isEmpty() && !add(sk, "tangent", circ, splC + ":p2").isEmpty(), "tangent: spline end to a circle", e);
        {
            const auto d = endDirection(splC, false); const auto c = entityOf(sk, circ); const auto s = entityOf(sk, splC);
            check(std::abs(d.first * (s.x2 - c.x1) + d.second * (s.y2 - c.y1)) / c.radius < 2e-3, "the curve meets the circle at right angles to its radius", juce::String(d.first * (s.x2 - c.x1) + d.second * (s.y2 - c.y1), 6));
        }
        const auto j1 = entityOf(sk, spl);
        check(!add(sk, "tangent", spl2, "line-does-not-exist").isEmpty() == false && e.isNotEmpty(), "a tangent to missing geometry is refused", e);
        (void) j1;
    }

    // ======== 11. Diagnostics: conflicts, redundancy, refusal leaves the sketch alone ========
    {
        const auto sk = newSketch(); const auto h = line(sk, 0, 0, 10, 0), v = line(sk, 20, 0, 20, 10);
        add(sk, "horizontal", h, {}); add(sk, "vertical", v, {});
        const auto before = snapshot();
        const auto bad = add(sk, "parallel", h, v);
        check(bad.isEmpty() && e.isNotEmpty() && (e.contains("onflict") || e.contains("cannot all be satisfied")), "parallel between a horizontal and a vertical line is a conflict", e);
        check(e.contains("Horizontal") || e.contains("Vertical"), "and the message names the constraints involved", e);
        check(snapshot() == before, "the refused constraint changes nothing (geometry and constraints identical)");
        const auto fine = add(sk, "perpendicular", h, v);
        check(!fine.isEmpty() && status(sk)["state"].toString() == "redundant" && stateOf(sk, fine) == "redundant", "perpendicular between them is consistent but redundant", status(sk)["summary"].toString());
        {
            const auto diagnostics = status(sk)["redundant"]; bool named = false;
            for (const auto& d : *diagnostics.getArray()) if (d["entities"].size() >= 2) named = true;
            check(named, "diagnostics identify the geometry as well as the constraints");
        }
        const auto sk2 = newSketch(); const auto a = line(sk2, 0, 0, 10, 0), b = line(sk2, 0, 5, 10, 9);
        add(sk2, "length", a, {}, 10.0); add(sk2, "length", b, {}, 7.0);
        const auto beforeConflict = snapshot();
        check(add(sk2, "equalLength", a, b).isEmpty() && snapshot() == beforeConflict, "equal length against two different fixed lengths is refused and leaves the sketch untouched", e);
        check(status(sk2)["state"].toString() != "conflicting", "the sketch's state afterwards is not left conflicting", status(sk2)["state"].toString());
        const auto sk3 = newSketch(); const auto h3 = line(sk3, 0, 0, 10, 0);
        add(sk3, "horizontal", h3, {}); add(sk3, "length", h3, {}, 10.0);
        check(status(sk3)["state"].toString() != "conflicting" && status(sk3)["constrainedEntities"].size() == 0, "an under-constrained line is reported free (its position is not fixed)");
        add(sk3, "fixed", h3, {});
        check(status(sk3)["freeEntities"].size() == 0 && status(sk3)["constrainedEntities"].size() == 1, "a fixed line is reported fully constrained");
    }

    // ======== 12. Constraint editing API, undo and redo, save and reopen ========
    {
        const auto sk = newSketch(); const auto l1 = line(sk, 0, 0, 10, 0), l2 = line(sk, 0, 5, 8, 9); juce::String spl;
        service->addSketchSpline(sk, { { 0, 20 }, { 10, 28 }, { 20, 28 }, { 30, 20 } }, spl, e); const auto l3 = line(sk, 30, 20, 40, 14);
        add(sk, "coincident", l3 + ":p1", spl + ":p2");
        const auto cp = add(sk, "parallel", l1, l2), ct = add(sk, "tangent", l3, spl + ":p2"), ca = add(sk, "angle", l1, l3, -30.0);
        juce::var list; service->document().sketchConstraintList(sk, list, e);
        check(list["constraints"].size() == 4 && list["constraints"][1]["description"].toString().contains("Parallel") && list["constraints"][3]["third"].toString().isEmpty(), "the constraint list describes every constraint", list["constraints"][1]["description"].toString());
        const auto countBefore = sketchOf(sk).constraints.size();
        check(service->deleteSketchConstraint(sk, cp, e) && sketchOf(sk).constraints.size() == countBefore - 1, "a constraint is deleted", e);
        check(!service->deleteSketchConstraint(sk, "constraint-nope", e) && e.contains("Unknown"), "an unknown constraint id is refused", e);
        check(service->undo(e) && sketchOf(sk).constraints.size() == countBefore, "undo restores the deleted constraint", e);
        check(service->redo(e) && sketchOf(sk).constraints.size() == countBefore - 1, "redo deletes it again", e);
        service->undo(e);
        const auto file = folder.getChildFile("persist.djo"); file.deleteFile();
        auto reopened = std::make_shared<CadCommandService>();
        const bool saved = service->save(file, e), loaded = saved && reopened->load(file, e);
        bool same = loaded && reopened->document().findSketch(sk) != nullptr;
        if (same)
        {
            const auto& a = sketchOf(sk); const auto& b = *reopened->document().findSketch(sk);
            same = a.constraints.size() == b.constraints.size() && a.schema == b.schema;
            for (size_t i = 0; same && i < a.constraints.size(); ++i) same = a.constraints[i].id == b.constraints[i].id && a.constraints[i].type == b.constraints[i].type && a.constraints[i].firstEntity == b.constraints[i].firstEntity && a.constraints[i].secondEntity == b.constraints[i].secondEntity && a.constraints[i].thirdEntity == b.constraints[i].thirdEntity && near2(a.constraints[i].value, b.constraints[i].value, 1e-12);
            for (size_t i = 0; same && i < a.entities.size(); ++i) same = near2(a.entities[i].x2, b.entities[i].x2, 1e-9) && near2(a.entities[i].cx2, b.entities[i].cx2, 1e-12) && near2(a.entities[i].cy2, b.entities[i].cy2, 1e-12);
        }
        check(same, "save and reopen keep every constraint, its references and value, and the spline's explicit end direction", e);
        if (loaded)
        {
            juce::var again; juce::String err; reopened->sketchSolveStatus(sk, again, err);
            check(again["state"].toString() == status(sk)["state"].toString() && (int) again["degreesOfFreedom"] == (int) status(sk)["degreesOfFreedom"], "the reopened sketch has the same solve state", again["summary"].toString());
            const auto angleOf = [&](const CadSketch& s) { const CadSketchEntity* p = nullptr; const CadSketchEntity* q = nullptr; for (const auto& en : s.entities) { if (en.id == l1) p = &en; if (en.id == l3) q = &en; } return p && q ? degrees(std::atan2(sine(*p, *q), cosine(*p, *q))) : 999.0; };
            check(near2(angleOf(*reopened->document().findSketch(sk)), -30.0, 1e-6) && reopened->setSketchConstraintValue(sk, ca, -45.0, err) && near2(angleOf(*reopened->document().findSketch(sk)), -45.0, 1e-6), "constraints stay live after reopening (the angle can still be edited)", err);
            (void) ct;
        }
    }

    // ======== 13. Sketch-local solving on rotated planes ========
    {
        double refDof = 0, refTangent = 0, refVolume = 0, refWidth = 0;
        const auto base = newSketch(); slotScenario(base, refDof, refTangent, refVolume, refWidth);
        int planeNumber = 0;
        for (const char* spec : { R"({"mode":"free","origin":[10,20,30],"rotation":[45,0,0]})", R"({"mode":"free","origin":[-5,3,8],"rotation":[30,20,45]})" })
        {
            ++planeNumber;
            juce::String p; const bool made = service->createSketchPlane(juce::JSON::parse(spec), p, e);
            double dof = 0, tangent = 0, volume = 0, width = 0; if (made) slotScenario(p, dof, tangent, volume, width);
            check(made && near2(dof, refDof) && tangent < 1e-7 && near2(width, refWidth, 1e-8) && near2(volume, refVolume, 1e-4), juce::String("slot constraints behave identically on a freely rotated plane ") + (planeNumber == 1 ? "(45 deg)" : "(30/20/45 deg)"), juce::String(volume) + " vs " + juce::String(refVolume) + " tangent " + juce::String(tangent, 12));
            // and the other relations in sketch-local coordinates
            juce::String p2; if (made) service->createSketchPlane(juce::JSON::parse(spec), p2, e);
            if (made)
            {
                const juce::String p3 = p; (void) p3; const auto& p = p2;
                const auto l = line(p, 0, 0, 10, 0), m = line(p, 3, 5, 9, 12); juce::String arc; service->addSketchArc(p, 30, 0, 40, 0, 30, 10, arc, e);
                const auto lt = line(p, 42, -3, 43, 8);
                const bool ok = !add(p, "parallel", l, m).isEmpty() && !add(p, "tangent", arc, lt).isEmpty() && !add(p, "angle", l, lt, 75.0).isEmpty();
                check(ok && near2(sine(entityOf(p, l), entityOf(p, m)), 0.0, 1e-9) && near2(distanceToLine(entityOf(p, lt), entityOf(p, arc).cx1, entityOf(p, arc).cy1), entityOf(p, arc).radius, 1e-8)
                      && near2(degrees(std::atan2(sine(entityOf(p, l), entityOf(p, lt)), cosine(entityOf(p, l), entityOf(p, lt)))), 75.0, 1e-7), "parallel, tangent and angle solve in the plane's own coordinates", e);
            }
        }
    }

    // ======== 14. A larger sketch: convergence and speed ========
    {
        const auto sk = newSketch(); std::vector<juce::String> circles;
        for (int i = 0; i < 60; ++i) circles.push_back(circle(sk, 40.0 * i, 3.0 * (i % 5), 4.0 + (i % 3)));
        const auto start = std::chrono::steady_clock::now(); bool ok = true;
        for (size_t i = 1; i < circles.size() && ok; ++i) { ok = !add(sk, "tangent", circles[i - 1], circles[i]).isEmpty() && !add(sk, "equalRadius", circles[0], circles[i]).isEmpty(); }
        const auto built = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        double worst = 0; for (size_t i = 1; i < circles.size(); ++i) worst = std::max(worst, std::abs(centreDistance(entityOf(sk, circles[i - 1]), entityOf(sk, circles[i])) - 2.0 * entityOf(sk, circles[0]).radius));
        check(ok && worst < 1e-7, "120 constraints from far-apart starting positions converge (60 tangent circles in a chain)", juce::String(worst, 12) + " " + e);
        const auto edit = std::chrono::steady_clock::now();
        const bool edited = service->setSketchEntityDimension(sk, circles[0], 6, e);
        const auto editMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - edit).count();
        double worst2 = 0; for (size_t i = 1; i < circles.size(); ++i) worst2 = std::max(worst2, std::abs(centreDistance(entityOf(sk, circles[i - 1]), entityOf(sk, circles[i])) - 12.0));
        check(edited && worst2 < 1e-7, "one radius edit propagates through the whole coupled chain", juce::String(worst2, 12) + " " + e);
        check(editMs < 4000.0 && built < 60000.0, "and stays fast", "build " + juce::String(built, 0) + " ms, edit " + juce::String(editMs, 0) + " ms");
        progress.appendText("timing: build " + juce::String(built, 0) + " ms, edit " + juce::String(editMs, 0) + " ms\n");
    }

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", juce::var(rows) } });
    return failed == 0;
}
}
