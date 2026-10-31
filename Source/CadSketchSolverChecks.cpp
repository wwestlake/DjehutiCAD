#include "CadDocument.h"
#include "CadSketchSolver.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>

// Focused checks for the simultaneous sketch constraint solver (--cad-sketch-solver-check): the existing constraint types, coupled and order-independent
// solutions, degrees of freedom, redundant and conflicting constraints, Fixed, degenerate input, save/reopen, undo/redo and sketch-driven regeneration.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return o;
}
bool near2(double a, double b, double tolerance = 1.0e-7) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance; }
double volumeOf(const TopoDS_Shape& s) { GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }

CadSketchEntity line(const juce::String& id, double x1, double y1, double x2, double y2)
{
    CadSketchEntity e; e.id = id; e.type = "line"; e.x1 = x1; e.y1 = y1; e.x2 = x2; e.y2 = y2; return e;
}
CadSketchConstraint constraint(const juce::String& id, const juce::String& type, const juce::String& first, const juce::String& second = {}, double value = 0.0)
{
    CadSketchConstraint c; c.id = id; c.type = type; c.firstEntity = first; c.secondEntity = second; c.value = value; return c;
}
bool sameGeometry(const CadSketch& a, const CadSketch& b, double tolerance = 0.0)
{
    if (a.entities.size() != b.entities.size()) return false;
    for (size_t i = 0; i < a.entities.size(); ++i)
    {
        const auto& p = a.entities[i]; const auto& q = b.entities[i];
        for (const auto& pair : { std::make_pair(p.x1, q.x1), std::make_pair(p.y1, q.y1), std::make_pair(p.x2, q.x2), std::make_pair(p.y2, q.y2), std::make_pair(p.radius, q.radius) })
            if (!(std::abs(pair.first - pair.second) <= tolerance)) return false;
    }
    return true;
}
double length(const CadSketchEntity& e) { return std::hypot(e.x2 - e.x1, e.y2 - e.y1); }

// A 3-4-5 triangle drawn a little off, with every constraint that defines it up to a rigid move; the constraints can be listed in any order.
CadSketch triangle(const std::vector<int>& order)
{
    CadSketch s; s.id = "sketch-t";
    s.entities = { line("a", 0.0, 0.0, 3.2, 0.3), line("b", 3.1, 0.2, 3.3, 4.1), line("c", 3.0, 4.2, 0.1, -0.1) };
    const std::vector<CadSketchConstraint> all {
        constraint("k0", "coincident", "a:p2", "b:p1"), constraint("k1", "coincident", "b:p2", "c:p1"), constraint("k2", "coincident", "c:p2", "a:p1"),
        constraint("k3", "length", "a", {}, 3.0), constraint("k4", "length", "b", {}, 4.0), constraint("k5", "length", "c", {}, 5.0), constraint("k6", "horizontal", "a") };
    for (const int i : order) s.constraints.push_back(all[(size_t) i]);
    return s;
}
}

bool runCadSketchSolverCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-solver-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    // ======== The existing constraint types, through the same service calls the application uses ========
    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto sketchOf = [&](const juce::String& id) -> const CadSketch& { return *service->document().findSketch(id); };
    const auto entityOf = [&](const juce::String& sketch, const juce::String& id) -> const CadSketchEntity& { for (const auto& entity : sketchOf(sketch).entities) if (entity.id == id) return entity; static CadSketchEntity none; return none; };
    const auto status = [&](const juce::String& sketch) { juce::var v; juce::String err; service->sketchSolveStatus(sketch, v, err); return v; };
    juce::String sk, id, cid;
    service->createSketch("XY", 0, sk, e);

    service->addSketchLine(sk, 0, 0, 10, 4, id, e);
    check(service->addSketchConstraint(sk, "horizontal", id, {}, 0, cid, e) && near2(entityOf(sk, id).y2, 0.0) && near2(entityOf(sk, id).x2, 10.0) && near2(entityOf(sk, id).x1, 0.0) && near2(entityOf(sk, id).y1, 0.0),
          "horizontal: the end point is brought level, the start point and the length of run stay", e);
    juce::String v1; service->addSketchLine(sk, 20, 0, 30, 4, v1, e);
    check(service->addSketchConstraint(sk, "vertical", v1, {}, 0, cid, e) && near2(entityOf(sk, v1).x2, 20.0) && near2(entityOf(sk, v1).y2, 4.0) && near2(entityOf(sk, v1).x1, 20.0), "vertical: the end point is brought plumb, the start point stays", e);
    juce::String l1; service->addSketchLine(sk, 40, 0, 43, 4, l1, e);
    check(service->setSketchEntityDimension(sk, l1, 10, e) && near2(length(entityOf(sk, l1)), 10.0) && near2(entityOf(sk, l1).x1, 40.0) && near2(entityOf(sk, l1).y2 - entityOf(sk, l1).y1, 8.0) && near2(entityOf(sk, l1).x2 - entityOf(sk, l1).x1, 6.0),
          "length: a 3-4-5 line made 10 long keeps its start point and direction", e);
    juce::String lA, lB; service->addSketchLine(sk, 100, 0, 110, 0, lA, e); service->addSketchLine(sk, 110.5, 1, 120, 5, lB, e);
    check(service->addSketchConstraint(sk, "coincident", lA + ":p2", lB + ":p1", 0, cid, e) && near2(entityOf(sk, lB).x1, 110.0) && near2(entityOf(sk, lB).y1, 0.0) && near2(entityOf(sk, lB).x2, 120.0) && near2(entityOf(sk, lA).x2, 110.0),
          "coincident: the second end joins the first, nothing else moves", e);
    juce::String ci; service->addSketchCircle(sk, 200, 0, 5, ci, e);
    check(service->setSketchEntityDimension(sk, ci, 8, e) && near2(entityOf(sk, ci).radius, 8.0) && near2(entityOf(sk, ci).x1, 200.0), "radius: the circle takes the radius and keeps its centre", e);
    juce::String cd; service->addSketchCircle(sk, 300, 0, 5, cd, e);
    check(service->addSketchConstraint(sk, "diameter", cd, {}, 20, cid, e) && near2(entityOf(sk, cd).radius, 10.0) && near2(entityOf(sk, cd).x1, 300.0), "diameter: the circle takes half the diameter as its radius", e);
    check(!service->addSketchConstraint(sk, "diameter", ci, {}, 20, cid, e) && e.contains("Conflicting") && near2(entityOf(sk, ci).radius, 8.0), "a diameter that disagrees with the circle's radius dimension is refused as a conflict", e);

    // ======== Fixed keeps the geometry where it is ========
    juce::String sf; service->createSketch("XY", 0, sf, e); juce::String fl; service->addSketchLine(sf, 10, 20, 30, 25, fl, e);
    juce::String fixedId; const bool fixedOk = service->addSketchConstraint(sf, "fixed", fl, {}, 0, fixedId, e);
    check(fixedOk && near2(entityOf(sf, fl).x1, 10.0, 0.0) && near2(entityOf(sf, fl).y1, 20.0, 0.0) && near2(entityOf(sf, fl).x2, 30.0, 0.0) && near2(entityOf(sf, fl).y2, 25.0, 0.0), "Fixed keeps a line exactly where it is (it no longer moves its first point to the origin)", e);
    juce::String fc; service->addSketchCircle(sf, 50, 60, 7, fc, e);
    check(service->addSketchConstraint(sf, "fixed", fc, {}, 0, cid, e) && near2(entityOf(sf, fc).x1, 50.0, 0.0) && near2(entityOf(sf, fc).y1, 60.0, 0.0) && near2(entityOf(sf, fc).radius, 7.0, 0.0), "Fixed keeps a circle's centre and radius", e);
    const auto beforeMove = sketchOf(sf);
    const bool moved = service->setSketchEntityPosition(sf, fl, 50, 50, e);
    check(!moved && e.contains("Fixed") && e.contains(fixedId) && sameGeometry(beforeMove, sketchOf(sf)), "moving Fixed geometry is refused, naming the constraint, and nothing changes", e);
    const bool resized = service->setSketchEntityDimension(sf, fl, 50, e);
    check(!resized && e.contains("Fixed") && sameGeometry(beforeMove, sketchOf(sf)), "changing the length of a Fixed line is refused as a conflict and nothing changes", e);
    juce::String ff; service->addSketchLine(sf, 0, 0, 6, 8, ff, e);
    check(service->addSketchConstraint(sf, "coincident", ff + ":p2", fl + ":p1", 0, cid, e) && near2(entityOf(sf, ff).x2, 10.0) && near2(entityOf(sf, ff).y2, 20.0) && near2(entityOf(sf, fl).x1, 10.0, 0.0),
          "a line joined to Fixed geometry moves to it; the Fixed line does not move", e);

    // ======== No unnecessary movement ========
    {
        CadSketch s = triangle({ 0, 1, 2, 3, 4, 5, 6 }); juce::String err;
        const bool ok = sketchsolver::solve(s, {}, err); const auto solved = s;
        check(ok && near2(length(s.entities[0]), 3.0) && near2(length(s.entities[1]), 4.0) && near2(length(s.entities[2]), 5.0), "a coupled triangle (three joins, three lengths, one horizontal) is solved in one pass", err);
        CadSketch again = solved; check(sketchsolver::solve(again, {}, err) && sameGeometry(solved, again, 0.0), "solving a solved sketch changes nothing, bit for bit");
        CadSketch withCircle = triangle({ 0, 1, 2, 3, 4, 5, 6 }); CadSketchEntity circle; circle.id = "free"; circle.type = "circle"; circle.x1 = 77.7; circle.y1 = -3.3; circle.radius = 2.5; withCircle.entities.push_back(circle);
        sketchsolver::solve(withCircle, {}, err);
        check(withCircle.entities[3].x1 == 77.7 && withCircle.entities[3].y1 == -3.3 && withCircle.entities[3].radius == 2.5, "geometry that no constraint touches is not moved");
        check(s.entities[1].y2 > 3.0 && s.entities[0].x2 > 2.9, "of the two mirror-image triangles the solver stays on the side the user drew");
    }

    // ======== Order independence ========
    {
        std::vector<int> base { 0, 1, 2, 3, 4, 5, 6 }; CadSketch reference = triangle(base); juce::String err; const bool refOk = sketchsolver::solve(reference, {}, err);
        std::mt19937 random(12345); bool allSame = refOk; int worstCase = 0; double worstDifference = 0.0;
        for (int trial = 0; trial < 60 && allSame; ++trial)
        {
            std::shuffle(base.begin(), base.end(), random); auto s = triangle(base);
            if (!sketchsolver::solve(s, {}, err)) { allSame = false; break; }
            for (size_t i = 0; i < s.entities.size(); ++i) for (const double d : { s.entities[i].x1 - reference.entities[i].x1, s.entities[i].y1 - reference.entities[i].y1, s.entities[i].x2 - reference.entities[i].x2, s.entities[i].y2 - reference.entities[i].y2 }) worstDifference = std::max(worstDifference, std::abs(d));
            worstCase = trial;
        }
        check(allSame && worstDifference < 1.0e-7, "60 random orderings of the same constraints give the same geometry", "worst difference " + juce::String(worstDifference, 12) + " after " + juce::String(worstCase + 1) + " trials; " + err);
    }

    // ======== Degrees of freedom and constraint state ========
    {
        CadSketch free; free.entities = { line("a", 0, 0, 10, 0) };
        auto r = sketchsolver::analyze(free); check(r.state == "underConstrained" && r.degreesOfFreedom == 4 && r.variables == 4, "a free line has 4 degrees of freedom", r.summary());
        CadSketch pinned = free; pinned.constraints = { constraint("k", "fixed", "a") };
        r = sketchsolver::analyze(pinned); check(r.state == "fullyConstrained" && r.degreesOfFreedom == 0, "a Fixed line is fully constrained", r.summary());
        CadSketch partly = free; partly.constraints = { constraint("h", "horizontal", "a"), constraint("l", "length", "a", {}, 10) };
        r = sketchsolver::analyze(partly); check(r.state == "underConstrained" && r.degreesOfFreedom == 2, "a horizontal line of set length still has 2 degrees of freedom (its position)", r.summary());
        auto t = triangle({ 0, 1, 2, 3, 4, 5, 6 }); sketchsolver::solve(t, {}, e);
        r = sketchsolver::analyze(t); check(r.state == "underConstrained" && r.degreesOfFreedom == 2 && r.redundant.empty() && r.conflicts.empty(), "the dimensioned triangle leaves only its position free", r.summary());
        t.constraints.push_back(constraint("k7", "fixed", "a")); r = sketchsolver::analyze(t);
        check(r.degreesOfFreedom == 0, "fixing one side of it leaves nothing free", r.summary());
        CadSketch circles; { CadSketchEntity c; c.id = "c"; c.type = "circle"; c.x1 = 0; c.y1 = 0; c.radius = 4; circles.entities.push_back(c); }
        r = sketchsolver::analyze(circles); check(r.degreesOfFreedom == 3, "a free circle has 3 degrees of freedom");
        circles.constraints = { constraint("r", "radius", "c", {}, 4), constraint("f", "fixed", "c") };
        r = sketchsolver::analyze(circles); check(r.degreesOfFreedom == 0 && r.state == "redundant", "a Fixed circle with a radius is fully determined and the radius is redundant", r.summary());
    }

    // ======== Redundant constraints ========
    {
        CadSketch s; s.entities = { line("a", 0, 0, 10, 0) };
        s.constraints = { constraint("h1", "horizontal", "a"), constraint("h2", "horizontal", "a") };
        juce::String err; const auto before = s; const bool ok = sketchsolver::solve(s, {}, err); const auto r = sketchsolver::analyze(s);
        check(ok && sameGeometry(before, s, 0.0) && r.state == "redundant" && r.redundant.size() == 1 && r.redundant[0].constraintIds[0] == "h2" && r.redundant[0].constraintIds.contains("h1") && r.conflicts.empty(),
              "a repeated Horizontal is accepted, reported as redundant, and names the constraint it repeats", r.summary());
        CadSketch d; d.entities = { line("a", 0, 0, 10, 0), line("b", 10, 0, 10, 8) };
        d.constraints = { constraint("c1", "coincident", "a:p2", "b:p1"), constraint("c2", "coincident", "b:p1", "a:p2") };
        const auto rd = sketchsolver::analyze(d); check(rd.state == "redundant" && rd.redundant.size() == 1, "the same join given twice is redundant, not an error", rd.summary());
        // through the service: the second constraint is accepted, the sketch reports it
        juce::String sr, lr; service->createSketch("XY", 0, sr, e); service->addSketchLine(sr, 0, 0, 10, 2, lr, e);
        service->addSketchConstraint(sr, "horizontal", lr, {}, 0, cid, e);
        check(service->addSketchConstraint(sr, "horizontal", lr, {}, 0, cid, e) && status(sr)["state"].toString() == "redundant" && status(sr)["redundant"].size() == 1, "through the service a repeated Horizontal is accepted and the sketch's status says redundant", e);
    }

    // ======== Conflicting constraints ========
    {
        juce::String sc, lc, c1, c2; service->createSketch("XY", 0, sc, e); service->addSketchLine(sc, 0, 0, 10, 0, lc, e);
        service->addSketchConstraint(sc, "length", lc, {}, 10, c1, e); const auto before = sketchOf(sc); const size_t countBefore = before.constraints.size();
        const bool ok = service->addSketchConstraint(sc, "length", lc, {}, 25, c2, e);
        check(!ok && e.contains("Conflicting") && e.contains(c1) && sameGeometry(before, sketchOf(sc), 0.0) && sketchOf(sc).constraints.size() == countBefore, "a second, different length on a line is refused, names both constraints, and the sketch is untouched", e);
        juce::String sd, ld, ch, cv; service->createSketch("XY", 0, sd, e); service->addSketchLine(sd, 0, 0, 10, 0, ld, e);
        service->addSketchConstraint(sd, "horizontal", ld, {}, 0, ch, e); const auto snapshot = sketchOf(sd);
        const bool collapsed = service->addSketchConstraint(sd, "vertical", ld, {}, 0, cv, e);
        check(!collapsed && (e.contains("zero length") || e.contains("Conflicting")) && e.contains(ch) && sameGeometry(snapshot, sketchOf(sd), 0.0), "Horizontal then Vertical on one line would collapse it: refused, both constraints named, sketch untouched", e);
        auto impossible = triangle({ 0, 1, 2, 3, 4, 5, 6 }); impossible.constraints[5].value = 10.0;   // sides 3, 4 and 10 cannot close
        const auto original = impossible; juce::String err; CadSketchSolveReport rep;
        const bool solvedImpossible = sketchsolver::solve(impossible, {}, err, &rep);
        check(!solvedImpossible && err.isNotEmpty() && sameGeometry(original, impossible, 0.0) && rep.state == "conflicting", "a triangle with sides 3, 4 and 10 is reported as unsatisfiable and the sketch is not touched", err);
        check(err.contains("k3") || err.contains("k4") || err.contains("k5"), "and the message names the constraints involved", err);
        CadSketch two; two.entities = { line("a", 0, 0, 10, 0) }; two.constraints = { constraint("p", "length", "a", {}, 10), constraint("q", "length", "a", {}, 25) };
        const auto rc = sketchsolver::analyze(two);
        check(rc.state == "conflicting" && rc.conflicts.size() == 1 && rc.conflicts[0].constraintIds.contains("p") && rc.conflicts[0].constraintIds.contains("q"), "analysis names both lengths of a conflicting pair", rc.summary());
        CadSketch fixedLength; fixedLength.entities = { line("a", 0, 0, 10, 0) }; fixedLength.constraints = { constraint("f", "fixed", "a"), constraint("m", "length", "a", {}, 12) };
        const auto rf = sketchsolver::analyze(fixedLength);
        check(rf.state == "conflicting" && !rf.conflicts.empty() && rf.conflicts[0].constraintIds.contains("f") && rf.conflicts[0].constraintIds.contains("m"), "a length that disagrees with Fixed geometry names both", rf.summary());
    }

    // ======== Degenerate and unsafe input ========
    {
        juce::String err; CadSketchSolveReport rep;
        CadSketch before; before.entities = { line("a", 0, 0, 5, 0) }; before.constraints = { constraint("h", "horizontal", "a") };
        auto after = before; after.constraints.push_back(constraint("v", "vertical", "a")); const auto kept = after;
        sketchsolver::Options options; options.baseline = &before;
        check(!sketchsolver::solve(after, options, err, &rep) && sameGeometry(kept, after, 0.0) && (err.contains("zero length") || err.contains("Conflicting")), "constraints that would collapse a line to a point are refused and leave the sketch alone", err);
        CadSketch bad; bad.entities = { line("a", 0, 0, 5, 0) }; bad.constraints = { constraint("l", "length", "missing", {}, 3) };
        check(!sketchsolver::solve(bad, {}, err) && err.contains("Invalid line length"), "a constraint on a missing entity is refused with a clear message", err);
        CadSketch zeroValue; zeroValue.entities = { line("a", 0, 0, 5, 0) }; zeroValue.constraints = { constraint("l", "length", "a", {}, 0.0) };
        check(!sketchsolver::solve(zeroValue, {}, err), "a length of zero is refused", err);
        CadSketch nan; nan.entities = { line("a", 0, 0, std::nan(""), 0) }; nan.constraints = { constraint("h", "horizontal", "a") };
        check(!sketchsolver::solve(nan, {}, err) && err.contains("finite"), "non-finite coordinates are refused", err);
        CadSketch zeroLine; zeroLine.entities = { line("a", 1, 1, 1, 1) }; zeroLine.constraints = { constraint("l", "length", "a", {}, 4) };
        const bool grew = sketchsolver::solve(zeroLine, {}, err);
        check(grew ? near2(length(zeroLine.entities[0]), 4.0) : true, "a line already collapsed to a point either grows to its length or is refused, never turns to NaN", err);
        CadSketch cycle; cycle.entities = { line("a", 0, 0, 10, 0), line("b", 10, 0, 10, 10), line("c", 10, 10, 0, 10), line("d", 0, 10, 0, 0) };
        cycle.constraints = { constraint("c1", "coincident", "a:p2", "b:p1"), constraint("c2", "coincident", "b:p2", "c:p1"), constraint("c3", "coincident", "c:p2", "d:p1"), constraint("c4", "coincident", "d:p2", "a:p1"), constraint("la", "length", "a", {}, 10), constraint("lb", "length", "b", {}, 10), constraint("lc", "length", "c", {}, 10), constraint("ld", "length", "d", {}, 10) };
        const auto square = cycle; check(sketchsolver::solve(cycle, {}, err) && sameGeometry(square, cycle, 0.0), "a closed four-line loop that already satisfies its constraints is left exactly as drawn", err);
    }

    // ======== A long chain solves quickly ========
    {
        CadSketch chain; const int n = 80;
        for (int i = 0; i < n; ++i) chain.entities.push_back(line("s" + juce::String(i), 5.0 * i + 0.1 * (i % 3), 0.2 * (i % 5), 5.0 * (i + 1) - 0.2 * (i % 4), 0.3 * (i % 2)));
        for (int i = 0; i < n; ++i) chain.constraints.push_back(constraint("L" + juce::String(i), "length", "s" + juce::String(i), {}, 5.0));
        for (int i = 0; i + 1 < n; ++i) chain.constraints.push_back(constraint("J" + juce::String(i), "coincident", "s" + juce::String(i) + ":p2", "s" + juce::String(i + 1) + ":p1"));
        for (int i = 0; i < n; i += 2) chain.constraints.push_back(constraint("H" + juce::String(i), "horizontal", "s" + juce::String(i)));
        juce::String err; const auto t0 = std::chrono::steady_clock::now(); const bool ok = sketchsolver::solve(chain, {}, err);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); bool lengths = ok;
        for (const auto& entity : chain.entities) lengths = lengths && near2(length(entity), 5.0, 1.0e-7);
        check(ok && lengths && seconds < 3.0, "an 80-line chain with 200 constraints is solved accurately", juce::String(seconds, 3) + " s; " + err);
    }

    // ======== Rectangle: the tool's right angles are kept through dimension edits and rotation ========
    {
        juce::String sr, group; service->createSketch("XY", 0, sr, e); service->addSketchRectangle(sr, 5, 5, 40, 20, group, e);
        std::vector<CadSketchEntity> sides; for (const auto& entity : sketchOf(sr).entities) if (entity.groupId == group) sides.push_back(entity);
        const auto rectangular = [&]
        {
            std::vector<CadSketchEntity> s; for (const auto& entity : sketchOf(sr).entities) if (entity.groupId == group) s.push_back(entity);
            bool ok = s.size() == 4;
            for (size_t k = 0; ok && k < 4; ++k)
            {
                const auto& a = s[k]; const auto& b = s[(k + 1) % 4];
                ok = near2(a.x2, b.x1, 1.0e-7) && near2(a.y2, b.y1, 1.0e-7) && near2((a.x2 - a.x1) * (b.x2 - b.x1) + (a.y2 - a.y1) * (b.y2 - b.y1), 0.0, 1.0e-6);
            }
            return ok;
        };
        check(sides.size() == 4 && service->setSketchEntityDimension(sr, sides[0].id, 60, e) && near2(entityOf(sr, sides[0].id).x1, 5.0) && near2(length(entityOf(sr, sides[0].id)), 60.0) && rectangular(), "widening a Rectangle keeps its corner, its right angles and its closure", e);
        check(service->setSketchEntityDimension(sr, sides[1].id, 30, e) && near2(length(entityOf(sr, sides[1].id)), 30.0) && rectangular(), "making it taller does the same", e);
        juce::StringArray all; for (const auto& s2 : sides) all.add(s2.id); juce::StringArray result; const auto params = obj({ { "x", 5.0 }, { "y", 5.0 }, { "angle", 30.0 } });
        const bool rotated = service->document().editSketchGeometry(sr, all, "rotate", params, result, e);
        check(rotated && rectangular(), "a rotated Rectangle is still a rectangle", e);
        check(service->setSketchEntityDimension(sr, sides[0].id, 45, e) && near2(length(entityOf(sr, sides[0].id)), 45.0) && rectangular(), "and a dimension edit on the rotated Rectangle keeps it one", e);
    }

    // ======== Sketch-driven regeneration ========
    {
        juce::String sx, group, solid; service->createSketch("XY", 0, sx, e); service->addSketchRectangle(sx, 0, 0, 40, 20, group, e);
        check(service->createExtrude(sx, 10, false, solid, e) && near2(volumeOf(service->document().find(solid)->shape), 8000.0, 1.0e-3), "a Rectangle extrudes to the expected volume", e);
        std::vector<juce::String> sides; for (const auto& entity : sketchOf(sx).entities) if (entity.groupId == group) sides.push_back(entity.id);
        check(service->setSketchEntityDimension(sx, sides[0], 60, e) && near2(volumeOf(service->document().find(solid)->shape), 12000.0, 1.0e-3), "changing a constrained dimension regenerates the solid (60 x 20 x 10)", e);
        juce::String cons; service->addSketchConstraint(sx, "fixed", sides[1], {}, 0, cons, e);
        check(!cons.isEmpty() && near2(volumeOf(service->document().find(solid)->shape), 12000.0, 1.0e-3), "adding Fixed to an edge does not disturb the solid", e);
        const bool refused = service->setSketchEntityDimension(sx, sides[1], 33, e);
        check(!refused && near2(volumeOf(service->document().find(solid)->shape), 12000.0, 1.0e-3), "a refused edit leaves the solid as it was", e);
    }

    // ======== Undo, redo, save and reopen ========
    {
        juce::String su, lu; service->createSketch("XY", 0, su, e); service->addSketchLine(su, 0, 0, 10, 4, lu, e);
        service->addSketchConstraint(su, "length", lu, {}, 12, cid, e); const auto beforeH = sketchOf(su);
        juce::String hid; service->addSketchConstraint(su, "horizontal", lu, {}, 0, hid, e);
        check(near2(entityOf(su, lu).y2, 0.0) && sketchOf(su).constraints.size() == 2, "constraints added to a sketch are applied", e);
        check(service->undo(e) && sameGeometry(beforeH, sketchOf(su), 0.0) && sketchOf(su).constraints.size() == 1, "undo restores the geometry and the constraint list", e);
        check(service->redo(e) && near2(entityOf(su, lu).y2, 0.0) && sketchOf(su).constraints.size() == 2, "redo restores the solved sketch", e);
        juce::String fx; service->addSketchConstraint(su, "fixed", lu, {}, 0, fx, e); const auto saved = sketchOf(su); const auto file = folder.getChildFile("solver-check.djo"); file.deleteFile();
        check(service->save(file, e), "the document saves", e);
        auto reopened = std::make_shared<CadCommandService>();
        const bool loaded = reopened->load(file, e);
        const auto* back = loaded ? reopened->document().findSketch(su) : nullptr;
        check(back != nullptr && sameGeometry(saved, *back, 0.0) && back->constraints.size() == saved.constraints.size() && back->schema == 2, "and reopens with the same geometry, constraints and sketch schema 2", e);
        juce::var again; juce::String err; if (loaded) reopened->sketchSolveStatus(su, again, err);
        check(loaded && again["state"].toString() == "redundant" && (int) again["degreesOfFreedom"] == 0, "and the reopened sketch reports the same constraint state", again["state"].toString() + " " + err);
        juce::String after; check(loaded && !reopened->moveSketchPoint(su, lu + ":p2", 40, 40, after) && after.contains("Fixed"), "Fixed still holds after reopening (a drag of its end is refused)", after);
    }

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", rows } });
    return failed == 0;
}
}
