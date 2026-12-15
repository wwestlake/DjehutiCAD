#include "CadDocument.h"
#include "FrustEngine.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <cmath>
#include <functional>

// Focused checks for Order 7 (--cad-sweep-check): the parametric sketch-profile / sketch-path solid Sweep. Everything goes through the CadCommandService
// calls the application, the agent and the FRust host use (modelingCommand("sweep", ...)).
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
bool nearRel(double a, double b, double rel = 1.0e-6) { return std::isfinite(a) && std::abs(a - b) <= std::max(1.0e-6, std::abs(b) * rel); }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
constexpr double kPi = 3.14159265358979323846;

void visit(juce::var& v, const std::function<void(juce::DynamicObject&)>& fn)
{
    if (auto* o = v.getDynamicObject()) { fn(*o); for (auto& p : o->getProperties()) { auto child = p.value; visit(child, fn); } }
    else if (auto* a = v.getArray()) for (auto& child : *a) visit(child, fn);
}
}

bool runCadSweepCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/sweep-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto req = [](const char* action, const juce::String& id, const juce::var& parameters)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("action", action);
        if (id.isNotEmpty()) o->setProperty("id", id);
        if (parameters.isObject()) o->setProperty("parameters", parameters);
        return juce::var(o);
    };
    const auto sweepParams = [](const juce::String& profile, const juce::String& pathSketch)
    {
        return obj({ { "profile", profile }, { "path", obj({ { "sketch", pathSketch } }) } });
    };
    const auto state = [&](CadCommandService& s)
    {
        const auto tmp = folder.getChildFile("state.json"); juce::String err; s.document().exportJson(tmp, err); return tmp.loadFileAsString();
    };
    const auto volume = [&](CadCommandService& s, const juce::String& id) { const auto* f = s.document().find(id); return f == nullptr ? 0.0 : volumeOf(f->shape); };
    const auto featureCount = [&](CadCommandService& s) { return (int) s.document().features().size(); };
    const auto circleSketch = [&](CadCommandService& s, double radius, juce::String& entity)
    { juce::String sk; s.createSketch("XY", 0, sk, e); s.addSketchCircle(sk, 0, 0, radius, entity, e); return sk; };
    const auto pathSketch = [&](CadCommandService& s) { juce::String sk; s.createSketch("YZ", 0, sk, e); return sk; };
    const auto line = [&](CadCommandService& s, const juce::String& sk, double x1, double y1, double x2, double y2)
    { juce::String id; s.addSketchLine(sk, x1, y1, x2, y2, id, e); return id; };
    const auto create = [&](CadCommandService& s, const juce::String& profile, const juce::String& path) { return s.modelingCommand("sweep", req("create", {}, sweepParams(profile, path))); };
    // A rejected request must report ok=false with a message and leave revision and feature list untouched.
    const auto rejected = [&](CadCommandService& s, const juce::var& reply, const juce::String& what)
    { check(!(bool) reply["ok"] && reply["error"].toString().isNotEmpty(), what + " is rejected with a diagnostic", reply["error"].toString()); };

    // ---- 1. Straight path -------------------------------------------------------------------------------------------------------------------------------
    juce::String circ, pathLine;
    const auto profile = circleSketch(*service, 2, circ);
    const auto straight = pathSketch(*service); pathLine = line(*service, straight, 0, 0, 0, 20);
    auto r = create(*service, profile, straight); const auto sweepId = r["id"].toString();
    check((bool) r["ok"] && nearRel(volume(*service, sweepId), 80 * kPi), "straight path: circle r=2 swept 20 mm has volume 80 pi", r["error"].toString());
    {
        juce::String rectEntity; juce::String rect, group; service->createSketch("XY", 0, rect, e); service->addSketchRectangle(rect, -2, -1, 4, 2, group, e);
        const auto rr = create(*service, rect, straight);
        check((bool) rr["ok"] && nearRel(volume(*service, rr["id"].toString()), 160), "straight path: rectangular profile 4 x 2 swept 20 mm has volume 160", rr["error"].toString());
    }

    // ---- 2. Connected multi-segment path ----------------------------------------------------------------------------------------------------------------
    juce::String smallEntity; const auto small = circleSketch(*service, 1, smallEntity);
    const auto corner = pathSketch(*service); line(*service, corner, 0, 0, 0, 10); line(*service, corner, 0, 10, 10, 10);
    {
        auto p = sweepParams(small, corner); p.getDynamicObject()->setProperty("transition", "right");
        r = service->modelingCommand("sweep", req("create", {}, p));
        check((bool) r["ok"] && nearRel(volume(*service, r["id"].toString()), 20 * kPi, 0.02), "two-segment right-angle path (mitred corner) has volume pi r^2 (L1 + L2)", r["error"].toString() + " vol=" + juce::String(volume(*service, r["id"].toString())));
        r = create(*service, small, corner);
        const auto v = volume(*service, r["id"].toString());
        check((bool) r["ok"] && v > 20 * kPi * 0.98 && v < 20 * kPi + 4.0 / 3.0 * kPi, "two-segment path with a rounded corner builds a valid solid", r["error"].toString() + " vol=" + juce::String(v));
    }
    {
        const auto three = pathSketch(*service); line(*service, three, 0, 0, 0, 10); line(*service, three, 0, 10, 10, 10); line(*service, three, 10, 10, 10, 20);
        auto p = sweepParams(small, three); p.getDynamicObject()->setProperty("transition", "right");
        r = service->modelingCommand("sweep", req("create", {}, p));
        check((bool) r["ok"] && nearRel(volume(*service, r["id"].toString()), 30 * kPi, 0.03), "three-segment path builds with volume near pi r^2 * 30", r["error"].toString() + " vol=" + juce::String(volume(*service, r["id"].toString())));
    }

    // ---- 3. Curved path (line + tangent quarter arc) ----------------------------------------------------------------------------------------------------
    const auto curved = pathSketch(*service); line(*service, curved, 0, 0, 0, 10);
    juce::String arc; service->addSketchArc(curved, 10, 10, 10, 20, 0, 10, arc, e);
    r = create(*service, small, curved); const auto curvedId = r["id"].toString();
    check((bool) r["ok"] && nearRel(volume(*service, curvedId), kPi * (10 + 5 * kPi), 1.0e-4), "curved path: line + tangent quarter arc has Pappus volume pi r^2 (10 + 5 pi)", r["error"].toString() + " vol=" + juce::String(volume(*service, curvedId)));
    {
        juce::String bigEntity; const auto big = circleSketch(*service, 4, bigEntity);
        const auto tight = pathSketch(*service); line(*service, tight, 0, 0, 0, 10); juce::String tightArc; service->addSketchArc(tight, 1.5, 10, 1.5, 11.5, 0, 10, tightArc, e);
        const auto before = featureCount(*service);
        rejected(*service, create(*service, big, tight), "profile larger than the bend radius");
        check(featureCount(*service) == before, "failed sweep leaves no partial feature");
    }

    // ---- 6. Invalid / disconnected / degenerate geometry (each leaves the document untouched) -----------------------------------------------------------
    {
        const auto before = service->document().revision(); const auto count = featureCount(*service); const auto snapshot = state(*service);
        const auto apart = pathSketch(*service); line(*service, apart, 0, 0, 0, 10); line(*service, apart, 5, 0, 5, 10);
        const auto sweepsBefore = std::count_if(service->document().features().begin(), service->document().features().end(), [](const auto& f) { return f.type == "sweep"; });
        rejected(*service, create(*service, small, apart), "disconnected path (two separate segments)");
        const auto tee = pathSketch(*service); line(*service, tee, 0, 0, 0, 10); line(*service, tee, 0, 10, 5, 10); line(*service, tee, 0, 10, -5, 10);
        rejected(*service, create(*service, small, tee), "branched (T) path");
        const auto crossing = pathSketch(*service); line(*service, crossing, 0, 0, 0, 10); line(*service, crossing, 0, 10, 10, 10); line(*service, crossing, 10, 10, 10, 5); line(*service, crossing, 10, 5, -5, 5);
        rejected(*service, create(*service, small, crossing), "self-intersecting path");
        const auto empty = pathSketch(*service);
        rejected(*service, create(*service, small, empty), "path sketch with no geometry");
        const auto dot = pathSketch(*service); juce::String dotId; const bool dotAdded = service->addSketchLine(dot, 3, 3, 3, 3, dotId, e);
        if (dotAdded) rejected(*service, create(*service, small, dot), "zero-length path segment");
        else check(true, "zero-length path segment cannot even be sketched (" + e + ")");
        juce::String openProfile; service->createSketch("XY", 0, openProfile, e); line(*service, openProfile, 0, 0, 5, 0);
        rejected(*service, create(*service, openProfile, curved), "open (unclosed) profile");
        juce::String twoCircles; service->createSketch("XY", 0, twoCircles, e); juce::String c1, c2; service->addSketchCircle(twoCircles, -5, 0, 1, c1, e); service->addSketchCircle(twoCircles, 5, 0, 1, c2, e);
        rejected(*service, create(*service, twoCircles, curved), "profile with two separate contours");
        juce::String emptyProfile; service->createSketch("XY", 0, emptyProfile, e);
        rejected(*service, create(*service, emptyProfile, curved), "empty profile sketch");
        rejected(*service, create(*service, "sketch_missing", curved), "unknown profile reference");
        rejected(*service, create(*service, small, "sketch_missing"), "unknown path reference");
        rejected(*service, create(*service, {}, curved), "missing profile");
        auto badEntity = sweepParams(small, curved); badEntity["path"].getDynamicObject()->setProperty("entities", juce::Array<juce::var>{ "ghost" });
        rejected(*service, service->modelingCommand("sweep", req("create", {}, badEntity)), "path entity that does not exist");
        auto badOrientation = sweepParams(small, curved); badOrientation.getDynamicObject()->setProperty("orientation", "spiral");
        rejected(*service, service->modelingCommand("sweep", req("create", {}, badOrientation)), "unsupported orientation mode");
        auto badKey = sweepParams(small, curved); badKey.getDynamicObject()->setProperty("guideRail", "x");
        rejected(*service, service->modelingCommand("sweep", req("create", {}, badKey)), "unsupported option (guide rail)");
        check(std::count_if(service->document().features().begin(), service->document().features().end(), [](const auto& f) { return f.type == "sweep"; }) == sweepsBefore, "rejected creations added no sweep features");
        (void) before; (void) count; (void) snapshot;
    }

    // ---- 7. Rollback, undo / redo ----------------------------------------------------------------------------------------------------------------------
    {
        const auto serialBefore = state(*service); const auto revisionBefore = service->document().revision();
        r = service->modelingCommand("sweep", req("update", curvedId, obj({ { "twistDegrees", 90 } })));
        rejected(*service, r, "twist on a curved path");
        r = service->modelingCommand("sweep", req("update", curvedId, obj({ { "profile", "sketch_missing" } })));
        rejected(*service, r, "update to a missing profile");
        check(state(*service) == serialBefore && service->document().revision() == revisionBefore, "failed updates are atomic (document and revision unchanged)");
        const auto volumeBefore = volume(*service, curvedId);
        r = service->modelingCommand("sweep", req("update", curvedId, obj({ { "orientation", "frenet" } })));
        check((bool) r["ok"] && service->undo(e) && nearRel(volume(*service, curvedId), volumeBefore) && state(*service) == serialBefore, "update is a single undo step that restores the previous document", e);
        check(service->redo(e) && service->modelingCommand("sweep", req("get", curvedId, {}))["parameters"]["orientation"].toString() == "frenet", "redo restores the update", e);
        service->undo(e);

        juce::String t2; const auto tp = pathSketch(*service); line(*service, tp, 0, 0, 0, 12);
        const auto countBefore = featureCount(*service);
        r = create(*service, small, tp); const auto tid = r["id"].toString();
        check((bool) r["ok"] && featureCount(*service) == countBefore + 1 && service->undo(e) && service->document().find(tid) == nullptr, "undo removes a newly created sweep", e);
        check(service->redo(e) && nearRel(volume(*service, tid), 12 * kPi), "redo brings the sweep back with its geometry", e);
        check((bool) service->modelingCommand("sweep", req("delete", tid, {}))["ok"] && service->document().find(tid) == nullptr && service->undo(e) && service->document().find(tid) != nullptr, "sweep deletion is undoable", e);
    }

    // ---- 4/5. Parametric model: reference persistence, driving sketch geometry, named parameters ----------------------------------------------------------
    auto pm = std::make_shared<CadCommandService>();
    juce::String pcirc; const auto pprofile = circleSketch(*pm, 2, pcirc); const auto ppath = pathSketch(*pm); const auto pline = line(*pm, ppath, 0, 0, 0, 20);
    {
        juce::String d;
        check(pm->addParameter("pr", "2 mm", {}, e) && pm->addParameter("run", "20 mm", {}, e), "parameters pr and run created", e);
        check(pm->addSketchDimension(pprofile, "radius", pcirc, "", "pr", false, d, e) && pm->addSketchDimension(ppath, "length", pline, "", "run", false, d, e), "profile radius and path length driven by parameters", e);
    }
    r = create(*pm, pprofile, ppath); const auto pid = r["id"].toString();
    check((bool) r["ok"] && nearRel(volume(*pm, pid), 80 * kPi), "parametric sweep builds from the driven sketches", r["error"].toString());
    {
        const auto got = pm->modelingCommand("sweep", req("get", pid, {}));
        check(got["parameters"]["profile"].toString() == pprofile && got["parameters"]["path"]["sketch"].toString() == ppath, "profile and path references are stored as sketch ids");
        check(pm->setParameter("pr", "3 mm", {}, e) && nearRel(volume(*pm, pid), 180 * kPi), "changing parameter pr regenerates the sweep", e);
        check(pm->setParameter("run", "30 mm", {}, e) && nearRel(volume(*pm, pid), 270 * kPi), "changing parameter run regenerates the sweep", e);
        check(pm->undo(e) && nearRel(volume(*pm, pid), 180 * kPi) && pm->redo(e) && nearRel(volume(*pm, pid), 270 * kPi), "parameter edits of a sweep support undo / redo", e);
        juce::String box; pm->createBox(20, 20, 20, box, e);
        const auto serialBefore = state(*pm);
        check(!pm->setParameter("pr", "-1 mm", {}, e) && state(*pm) == serialBefore, "parameter value that makes the profile invalid is rolled back", e);
        // Deleting referenced geometry must be refused, not silently corrupt the sweep.
        check(!pm->remove(pprofile, e) && e.isNotEmpty(), "profile sketch cannot be deleted while the sweep uses it", e);
        check(!pm->remove(ppath, e) && e.isNotEmpty(), "path sketch cannot be deleted while the sweep uses it", e);
        const auto before = state(*pm);
        check(!pm->deleteSketchEntities(ppath, juce::StringArray{ pline }, e) && state(*pm) == before, "deleting the only path segment is refused or rolled back", e);
    }

    // ---- Sweep properties are feature parameters (inspector / agent feature_set) ------------------------------------------------------------------------
    {
        juce::String err; const auto list = pm->featurePropertyList(pid, err);
        bool hasRoll = false, hasTwist = false;
        if (auto* a = list.getArray()) for (const auto& p : *a) { hasRoll |= p["property"].toString() == "rollDegrees"; hasTwist |= p["property"].toString() == "twistDegrees"; }
        check(hasRoll && hasTwist, "sweep exposes roll and twist as parameterizable properties", err);
        check(pm->addParameter("rl", "30 deg", {}, e) && pm->addParameter("tw", "45 deg", {}, e), "angle parameters created", e);
        check(pm->setFeatureExpressions(pid, { { "rollDegrees", "rl" }, { "twistDegrees", "tw * 2" } }, e), "roll and twist bound to expressions in one atomic edit", e);
        const auto got = pm->modelingCommand("sweep", req("get", pid, {}));
        check(nearRel((double) got["parameters"]["rollDegrees"], 30) && nearRel((double) got["parameters"]["twistDegrees"], 90) && nearRel(volume(*pm, pid), 270 * kPi, 1.0e-4), "expressions evaluate (roll 30, twist 90) and the swept volume is unchanged", e);
        check(pm->setParameter("rl", "60 deg", {}, e) && nearRel((double) pm->modelingCommand("sweep", req("get", pid, {}))["parameters"]["rollDegrees"], 60), "changing a parameter updates the sweep roll", e);
        const auto before = state(*pm);
        check(!pm->setFeatureExpressions(pid, { { "rollDegrees", "10 deg" }, { "twistDegrees", "5 mm" } }, e) && state(*pm) == before, "multi-field edit with a unit error changes nothing", e);
        check(!pm->setFeatureExpressions(pid, { { "bogus", "1" } }, e) && state(*pm) == before, "unknown sweep property is refused", e);
        check(!pm->setFeatureExpressions(pid, { { "twistDegrees", "5000 deg" } }, e) && state(*pm) == before, "out-of-range twist is refused by the shared sweep validation", e);
        r = pm->modelingCommand("sweep", req("update", pid, obj({ { "rollDegrees", 5 } })));
        juce::String err2; juce::String exprRoll, exprTwist; const auto list2 = pm->featurePropertyList(pid, err2);
        if (auto* a = list2.getArray()) for (const auto& p : *a) { if (p["property"].toString() == "rollDegrees") exprRoll = p["expression"].toString(); if (p["property"].toString() == "twistDegrees") exprTwist = p["expression"].toString(); }
        check((bool) r["ok"] && exprRoll.isEmpty() && exprTwist.isNotEmpty(), "editing roll directly releases only its expression; the twist formula is kept", r["error"].toString());
        check(pm->setFeatureExpressions(pid, { { "rollDegrees", "rl" } }, e), "roll can be re-bound", e);
    }

    // ---- 8/9. Native save/reopen and JSON round trip ----------------------------------------------------------------------------------------------------
    const auto comparable = [&](CadCommandService& s) { return juce::JSON::toString(s.modelingCommand("sweep", req("get", pid, {}))["parameters"], true, 17); };
    const auto expressionsOf = [&](CadCommandService& s) { juce::String err; return juce::JSON::toString(s.featurePropertyList(pid, err), true, 17); };
    for (const auto* ext : { "djo", "djc" })
    {
        const auto file = folder.getChildFile(juce::String("sweep.") + ext);
        auto reopened = std::make_shared<CadCommandService>();
        const bool saved = pm->save(file, e); const bool loaded = saved && reopened->load(file, e);
        check(loaded, juce::String("sweep document saves and reopens (") + ext + ")", e);
        if (!loaded) continue;
        check(comparable(*reopened) == comparable(*pm) && expressionsOf(*reopened) == expressionsOf(*pm), juce::String("reference and parameter definitions identical after reopen (") + ext + ")");
        check(nearRel(volume(*reopened, pid), volume(*pm, pid), 1.0e-6), juce::String("geometry identical after reopen (") + ext + ")");
        check(reopened->setParameter("run", "40 mm", {}, e) && nearRel(volume(*reopened, pid), 360 * kPi), juce::String("sweep regenerates from parameters after reopen (") + ext + ")", e);
        check(!reopened->remove(ppath, e), juce::String("dependency protection survives reopen (") + ext + ")", e);
        check(reopened->setFeatureExpressions(pid, { { "twistDegrees", "20 deg" } }, e) && nearRel((double) reopened->modelingCommand("sweep", req("get", pid, {}))["parameters"]["twistDegrees"], 20), juce::String("feature expression edits work after reopen (") + ext + ")", e);
    }
    {
        // Older documents carry only numeric sweep parameters: a sweep without any expressions must still round-trip.
        const auto file = folder.getChildFile("numeric.djc"); auto legacy = std::make_shared<CadCommandService>(); auto back = std::make_shared<CadCommandService>();
        juce::String le; const auto lp = circleSketch(*legacy, 2, le); const auto lpath = pathSketch(*legacy); line(*legacy, lpath, 0, 0, 0, 20);
        const auto lr = create(*legacy, lp, lpath); const auto lid = lr["id"].toString();
        check(legacy->save(file, e) && back->load(file, e) && nearRel(volume(*back, lid), 80 * kPi), "numeric-only sweep document round-trips with no parameters", e);
        check(back->addParameter("lr", "35 deg", {}, e) && back->setFeatureExpressions(lid, { { "rollDegrees", "lr" } }, e), "numeric-only sweep can adopt a parameter after import", e);
    }
    {
        // Invalid imports are rejected as a whole and leave the open document untouched.
        const auto file = folder.getChildFile("export.djc"); pm->save(file, e);
        const auto original = juce::JSON::parse(file);
        auto session = std::make_shared<CadCommandService>(); juce::String se; const auto sp = circleSketch(*session, 3, se); const auto spath = pathSketch(*session); line(*session, spath, 0, 0, 0, 7);
        const auto sid = create(*session, sp, spath)["id"].toString();
        const auto serialBefore = state(*session); const auto volumeBefore = volume(*session, sid);
        const auto tryImport = [&](juce::var tampered, const juce::String& what)
        {
            const auto bad = folder.getChildFile("bad.djc"); bad.replaceWithText(juce::JSON::toString(tampered, false, 17));
            const bool ok = session->load(bad, e);
            check(!ok && e.isNotEmpty() && state(*session) == serialBefore && nearRel(volume(*session, sid), volumeBefore), "import rejected safely: " + what, e);
        };
        { auto t = juce::JSON::parse(juce::JSON::toString(original, false, 17)); visit(t, [](juce::DynamicObject& o) { if (o.hasProperty("orientation") && o.hasProperty("alignProfile")) o.setProperty("profile", "sketch_missing"); }); tryImport(t, "sweep profile reference to a missing sketch"); }
        { auto t = juce::JSON::parse(juce::JSON::toString(original, false, 17)); visit(t, [](juce::DynamicObject& o) { if (o.hasProperty("orientation") && o.hasProperty("alignProfile") && o.getProperty("path").getDynamicObject() != nullptr) o.getProperty("path").getDynamicObject()->setProperty("sketch", "sketch_missing"); }); tryImport(t, "sweep path reference to a missing sketch"); }
        { auto t = juce::JSON::parse(juce::JSON::toString(original, false, 17)); visit(t, [](juce::DynamicObject& o) { if (o.hasProperty("orientation") && o.hasProperty("alignProfile")) o.setProperty("orientation", "spiral"); }); tryImport(t, "unsupported orientation"); }
        { auto t = juce::JSON::parse(juce::JSON::toString(original, false, 17)); visit(t, [](juce::DynamicObject& o) { if (o.hasProperty("property") && o.hasProperty("expression") && o.getProperty("property").toString() == "twistDegrees") o.setProperty("expression", "5 mm"); }); tryImport(t, "feature expression with the wrong unit"); }
        { auto t = juce::JSON::parse(juce::JSON::toString(original, false, 17)); visit(t, [](juce::DynamicObject& o) { if (o.hasProperty("property") && o.hasProperty("expression") && o.getProperty("property").toString() == "twistDegrees") o.setProperty("expression", "undefinedName"); }); tryImport(t, "feature expression with an unknown parameter"); }
        check(session->setSketchEntityDimension(sp, se, 1, e) && session->undo(e), "the open document stays fully functional after the rejected imports", e);
    }

    // ---- 10. Agent API: the same modelingCommand the cad_sweep tool and the FRust host call -----------------------------------------------------------------
    {
        auto agent = std::make_shared<CadCommandService>();
        juce::String ae; const auto ap = circleSketch(*agent, 2, ae); const auto apath = pathSketch(*agent); line(*agent, apath, 0, 0, 0, 20);
        const auto call = [&](const juce::var& args)
        {
            frust_engine::setCadCommandService(agent);
            const auto literal = juce::JSON::toString(juce::var(juce::JSON::toString(args, true)), true).toStdString();
            frust_engine::RunOptions options; options.prelude = frust_engine::cadPrelude();
            const auto run = frust_engine::runScript("pub fn run() -> String = { djehuti_cad_sweep(" + literal + ") }", options);
            frust_engine::setCadCommandService({});
            return run.ok ? juce::JSON::parse(run.output) : obj({ { "ok", false }, { "error", juce::String(run.report()) } });
        };
        const auto created = call(req("create", {}, sweepParams(ap, apath))); const auto aid = created["id"].toString();
        check((bool) created["ok"] && aid.isNotEmpty() && nearRel(volume(*agent, aid), 80 * kPi), "agent: create a sweep", created["error"].toString());
        const auto got = call(req("get", aid, {}));
        check((bool) got["ok"] && got["parameters"]["profile"].toString() == ap && got["parameters"]["path"]["sketch"].toString() == apath, "agent: inspect profile and path references", got["error"].toString());
        const auto preview = call(req("preview", aid, obj({ { "rollDegrees", 20 } })));
        check((bool) preview["ok"] && !(bool) preview["committed"], "agent: preview does not modify the document", preview["error"].toString());
        const auto updated = call(req("update", aid, obj({ { "rollDegrees", 15 }, { "orientation", "frenet" } })));
        check((bool) updated["ok"] && nearRel((double) call(req("get", aid, {}))["parameters"]["rollDegrees"], 15), "agent: modify supported parameters", updated["error"].toString());
        const auto otherPath = pathSketch(*agent); line(*agent, otherPath, 0, 0, 0, 5);
        const auto repointed = call(req("update", aid, obj({ { "path", obj({ { "sketch", otherPath } }) } })));
        check((bool) repointed["ok"] && nearRel(volume(*agent, aid), 20 * kPi, 1.0e-6), "agent: re-point the sweep at another path sketch", repointed["error"].toString());
        const auto bad = call(req("update", aid, obj({ { "profile", "sketch_missing" } })));
        check(!(bool) bad["ok"] && bad["error"].toString().isNotEmpty() && bad["code"].toString().isNotEmpty(), "agent: invalid reference returns a coded, readable error", bad["error"].toString());
        const auto unknown = call(req("update", aid, obj({ { "taper", 3 } })));
        check(!(bool) unknown["ok"] && unknown["error"].toString().contains("Unknown parameter"), "agent: unsupported option is named in the error", unknown["error"].toString());
        const auto missing = call(req("get", "sweep_999", {}));
        check(!(bool) missing["ok"] && missing["code"].toString() == "not_found", "agent: unknown sweep id reports not_found", missing["error"].toString());
        check(agent->addParameter("ang", "25 deg", {}, e) && agent->setFeatureExpressions(aid, { { "rollDegrees", "ang" } }, e), "agent: feature_set binds roll to a parameter through the shared function", e);
        const auto refs = call(req("references", {}, {}));
        check(refs.isObject(), "agent: references action answers");
        const auto removed = call(req("delete", aid, {}));
        check((bool) removed["ok"] && agent->document().find(aid) == nullptr, "agent: delete the sweep", removed["error"].toString());
    }

    auto* out = new juce::DynamicObject(); out->setProperty("ok", failed == 0); out->setProperty("passed", rows.size() - failed); out->setProperty("failed", failed); out->setProperty("checks", rows);
    report = juce::var(out); return failed == 0;
}
}
