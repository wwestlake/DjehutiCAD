#include "CadDocument.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <cmath>

// Focused checks for Order 5 (--cad-feature-parameters-check): extrude depth, revolve angle, hole and pattern properties driven by named parameters
// and expressions, propagation through sketches to solids, rename, diagnostics, transactional rollback, undo/redo, save/reopen and compatibility with
// numeric features, all through the CadCommandService calls the application and its API use.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
bool near2(double a, double b, double tolerance = 1.0e-5) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance; }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
constexpr double kPi = 3.14159265358979323846;
}

bool runCadFeatureParametersCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/feature-parameters-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto vol = [&](const juce::String& id) { const auto* f = service->document().find(id); return f == nullptr ? -1.0 : volumeOf(f->shape); };
    const auto prop = [&](const juce::String& feature, const juce::String& name) -> juce::var
    {
        juce::String err; const auto list = service->featurePropertyList(feature, err);
        if (auto* a = list.getArray()) for (const auto& p : *a) if (p["property"].toString() == name) return p;
        return {};
    };
    const auto expressionOf = [&](const juce::String& feature, const juce::String& name) { return prop(feature, name)["expression"].toString(); };
    const auto valueOf = [&](const juce::String& feature, const juce::String& name) { return (double) prop(feature, name)["value"]; };
    const auto param = [&](const juce::String& name, const juce::String& expression) { e.clear(); return service->addParameter(name, expression, {}, e); };
    const auto drive = [&](const juce::String& feature, const char* name, const juce::String& expression) { e.clear(); return service->setFeatureExpression(feature, name, expression, e); };
    std::vector<juce::String> ids;
    const auto snapshot = [&]
    {
        juce::String s; s << juce::JSON::toString(service->parameterReport(), true);
        for (const auto& id : ids) { juce::String err; s << id << juce::JSON::toString(service->featurePropertyList(id, err), true) << "v" << juce::String(vol(id), 6); }
        return s;
    };

    // ---- model: a 60 x 30 plate (sketch rectangle driven by parameters) extruded to `thick`, a blind hole, a hole array, and a revolved ring ----
    check(param("plateW", "60 mm") && param("thick", "6 mm") && param("holeD", "4 mm") && param("n", "3 ea") && param("pitch", "10 mm") && param("sweep", "90 deg"), "named parameters for the model", e);
    juce::String rectGroup, sk;
    service->createSketch("XY", 0, sk, e);
    check(service->addSketchRectangle(sk, 0, 0, 60, 30, rectGroup, e), "plate sketch", e);
    juce::var dimsList; { juce::String err; service->sketchDimensionList(sk, dimsList, err); }
    const auto widthDim = dimsList["dimensions"][0]["id"].toString();
    check(service->setDimensionExpression(sk, widthDim, "plateW", e), "sketch width dimension = plateW", e);

    // ======== 1. Expression-driven extrude depth ========
    juce::String plate;
    check(service->createExtrude(sk, 5.0, false, plate, e), "extrude the plate with a plain number", e);
    ids.push_back(plate);
    check(near2(vol(plate), 60 * 30 * 5, 1e-3) && expressionOf(plate, "depth").isEmpty() && near2(valueOf(plate, "depth"), 5), "a numeric extrude has no expression (existing definitions are untouched)", juce::String(vol(plate)));
    check(drive(plate, "depth", "thick") && near2(valueOf(plate, "depth"), 6) && near2(vol(plate), 60 * 30 * 6, 1e-3) && expressionOf(plate, "depth") == "thick", "depth = thick (6 mm) rebuilds the plate", e + " v=" + juce::String(vol(plate)));
    check(drive(plate, "depth", "thick + 1 mm") && near2(vol(plate), 60 * 30 * 7, 1e-3), "depth = thick + 1 mm (unit-aware expression)", e);
    check(drive(plate, "depth", "thick") && near2(vol(plate), 60 * 30 * 6, 1e-3), "back to depth = thick", e);

    // ======== 3. Hole: parameterized diameter and depth ========
    juce::String face;
    { std::vector<CadFaceInfo> faces; juce::String err; service->document().listFaces(plate, faces, err); double best = -1e300; for (const auto& f : faces) if (f.planar && f.token.isNotEmpty() && f.centre.Z() > best) { best = f.centre.Z(); face = f.token; } }
    juce::String hole;
    {
        auto args = obj({ { "action", "create" }, { "parameters", obj({ { "target", plate }, { "face", face }, { "diameter", 4.0 }, { "depth", 3.0 } }) } });
        const auto r = service->holeCommand(args); hole = r["id"].toString(); check((bool)r["ok"] && hole.isNotEmpty(), "blind hole on the top face", r["error"].toString());
    }
    ids.push_back(hole);
    const double plateVolume = 60 * 30 * 6, holeVolume0 = kPi * 4 * 3;
    check(near2(vol(hole), plateVolume - holeVolume0, 1e-3), "numeric hole: volume = plate - pi r^2 d", juce::String(vol(hole)));
    check(drive(hole, "diameter", "holeD") && drive(hole, "depth", "thick / 2") && near2(vol(hole), plateVolume - kPi * 4 * 3, 1e-3) && near2(valueOf(hole, "depth"), 3), "hole diameter = holeD, depth = thick / 2", e + " v=" + juce::String(vol(hole)));
    check(drive(hole, "diameter", "holeD * 2") && near2(vol(hole), plateVolume - kPi * 16 * 3, 1e-3), "hole diameter = holeD * 2", e);
    check(drive(hole, "diameter", "holeD") && near2(vol(hole), plateVolume - kPi * 4 * 3, 1e-3), "back to holeD", e);
    check(drive(hole, "u", juce::String(valueOf(hole, "u"), 9) + " mm") && near2(vol(hole), plateVolume - kPi * 4 * 3, 1e-3), "hole position U accepts an expression (here its own value)", e);
    check(drive(hole, "u", ""), "an empty expression releases the property", e);

    // ======== 4. Pattern: count and spacing ========
    juce::String pattern;
    {
        auto p = obj({ { "sources", juce::Array<juce::var>{ hole } }, { "operation", "feature" }, { "count1", 2 }, { "count2", 1 }, { "spacing1", 8.0 } });
        const auto r = service->replicationCommand("linearPattern", obj({ { "action", "create" }, { "parameters", p } })); pattern = r["id"].toString();
        check((bool)r["ok"] && pattern.isNotEmpty(), "linear pattern of the hole (2 instances, spacing 8)", r["error"].toString());
    }
    ids.push_back(pattern);
    const auto expected = [&](int count) { return plateVolume - count * kPi * 4 * 3; };
    check(near2(vol(pattern), expected(2), 1e-3), "numeric pattern volume", juce::String(vol(pattern)));
    check(drive(pattern, "count1", "n") && drive(pattern, "spacing1", "pitch") && near2(valueOf(pattern, "count1"), 3) && near2(vol(pattern), expected(3), 1e-3), "count1 = n (3), spacing1 = pitch (10 mm)", e + " v=" + juce::String(vol(pattern)));
    check(drive(pattern, "count1", "n - 1") && near2(vol(pattern), expected(2), 1e-3) && drive(pattern, "count1", "n") && near2(vol(pattern), expected(3), 1e-3), "a count may be an expression that comes out whole", e);

    // ======== 2. Revolve angle ========
    juce::String ringSketch, ring, grp;
    service->createSketch("XY", 0, ringSketch, e);
    check(service->addSketchRectangle(ringSketch, 10, 0, 10, 10, grp, e), "ring profile", e);
    {
        CadRevolveParameters p; p.axisType = "sketchV"; p.angleDegrees = 360.0;
        check(service->createRevolve(ringSketch, p, ring, e), "revolve with a plain 360", e);
    }
    ids.push_back(ring);
    const double ringFull = kPi * (400 - 100) * 10;
    check(near2(vol(ring), ringFull, 1e-2), "numeric revolve volume", juce::String(vol(ring)));
    check(drive(ring, "angle", "sweep") && near2(valueOf(ring, "angle"), 90) && near2(vol(ring), ringFull / 4, 1e-2), "angle = sweep (90 deg) -> quarter ring", e + " v=" + juce::String(vol(ring)));
    check(drive(ring, "angle", "sweep * 2") && near2(vol(ring), ringFull / 2, 1e-2), "angle = sweep * 2", e);
    check(drive(ring, "angle", "pi rad") && near2(vol(ring), ringFull / 2, 1e-2), "angle accepts radians (pi rad)", e);
    check(drive(ring, "angle", "sweep") && near2(vol(ring), ringFull / 4, 1e-2), "back to sweep", e);

    // ======== 5/6. Propagation: one parameter updates the final solid; sketch -> feature ========
    const double volBefore = vol(pattern), ringBefore = vol(ring);
    check(service->setParameter("thick", "8 mm", "", e), "thick = 8 mm", e);
    check(near2(vol(plate), 60 * 30 * 8, 1e-3) && near2(valueOf(hole, "depth"), 4) && near2(vol(pattern), 60 * 30 * 8 - 3 * kPi * 4 * 4, 1e-3), "direct parameter -> extrude depth, hole depth and the pattern result (one change, final solid updated)", juce::String(vol(pattern)));
    check(near2(vol(ring), ringBefore, 1e-6) && volBefore != vol(pattern), "unrelated geometry (the ring) is untouched");
    check(service->setParameter("plateW", "55 mm", "", e) && near2(vol(plate), 55 * 30 * 8, 1e-3), "sketch dimension -> solid: plateW re-solves the sketch and regenerates the extrude", e + " plate=" + juce::String(vol(plate)));
    check(near2(vol(hole), 55 * 30 * 8 - kPi * 4 * 4, 1e-3), "...and the hole built on it", juce::String(vol(hole)));
    check(near2(vol(pattern), 55 * 30 * 8 - 3 * kPi * 4 * 4, 1e-3), "...and the pattern built on the hole (sketch -> extrude -> hole -> pattern)", juce::String(vol(pattern)));
    check(service->setParameter("holeD", "5 mm", "", e) && service->setParameter("n", "2 ea", "", e) && near2(vol(pattern), 55 * 30 * 8 - 2 * kPi * 6.25 * 4, 1e-3), "several parameters, one final solid (holeD = 5, n = 2)", juce::String(vol(pattern)));
    check(service->setParameter("thick", "6 mm", "", e) && service->setParameter("holeD", "4 mm", "", e) && service->setParameter("n", "3 ea", "", e) && service->setParameter("plateW", "60 mm", "", e), "parameters restored", e);

    // ======== 7. Rename ========
    check(service->renameParameter("thick", "plateThickness", e), "rename thick -> plateThickness", e);
    check(expressionOf(plate, "depth") == "plateThickness" && expressionOf(hole, "depth") == "plateThickness / 2", "feature expressions follow the rename", expressionOf(plate, "depth") + " | " + expressionOf(hole, "depth"));
    {
        const auto report = service->parameterReport(); bool listed = false;
        for (const auto& p : *report["parameters"].getArray()) if (p["name"].toString() == "plateThickness") for (const auto& u : *p["usedBy"].getArray()) if (u.toString().contains(plate)) listed = true;
        check(listed, "the parameter lists the features that use it");
    }
    check(!service->deleteParameter("plateThickness", e) && e.contains(plate), "deleting a parameter used by a feature is refused, naming the feature", e);
    check(service->setParameter("plateThickness", "7 mm", "", e) && near2(vol(plate), 60 * 30 * 7, 1e-3), "edits after the rename still propagate", e);
    check(service->setParameter("plateThickness", "6 mm", "", e), "restore", e);

    // ======== 8. Invalid expressions, units, ranges and counts - each leaves the document untouched ========
    const auto rejected = [&](const juce::String& feature, const char* name, const juce::String& expression, const juce::String& fragment, const juce::String& label)
    {
        const auto before = snapshot(); const auto revision = service->document().revision(); e.clear(); const bool ok = service->setFeatureExpression(feature, name, expression, e);
        check(!ok && e.containsIgnoreCase(fragment) && snapshot() == before && service->document().revision() == revision, label, ok ? "was accepted" : e);
    };
    rejected(plate, "depth", "nope * 2", "unknown parameter", "unknown parameter in an extrude depth");
    rejected(plate, "depth", "plateThickness / 0", "division by zero", "division by zero");
    rejected(plate, "depth", "3 deg", "invalid units", "an angle is not a depth");
    rejected(plate, "depth", "0 mm", "greater than zero", "zero depth");
    rejected(plate, "depth", "-4 mm", "greater than zero", "negative depth");
    rejected(plate, "depth", "2000000 mm", "limit", "absurd depth");
    rejected(plate, "depth", "plateThickness +", "", "a syntax error");
    rejected(ring, "angle", "400 deg", "angle", "revolve angle above 360");
    rejected(ring, "angle", "0 deg", "angle", "revolve angle of zero");
    rejected(ring, "angle", "5 mm", "invalid units", "a length is not an angle");
    rejected(pattern, "count1", "2.5", "whole number", "a fractional count is not rounded");
    rejected(pattern, "count1", "n / 2", "whole number", "n / 2 = 1.5 is not rounded");
    rejected(pattern, "count1", "3 mm", "invalid units", "a count with units");
    rejected(pattern, "count1", "0", "count", "count of zero");
    rejected(pattern, "count1", "300", "count", "count above the operational limit");
    rejected(pattern, "spacing1", "-5 mm", "spacing", "negative spacing");
    rejected(hole, "diameter", "0 mm", "diameter", "zero hole diameter");
    rejected(hole, "diameter", "holeD / 0", "division by zero", "hole diameter divided by zero");
    {
        const auto before = snapshot(); e.clear();
        check(!service->setFeatureExpression(plate, "width", "5 mm", e) && e.contains("no parameterizable") && snapshot() == before, "a property the feature does not have is refused", e);
        check(!service->setFeatureExpression("nothing-1", "depth", "5 mm", e) && snapshot() == before, "an unknown feature is refused", e);
    }

    // ======== 9. Transactional rollback after a failed regeneration ========
    {
        const auto before = snapshot(); e.clear();
        const bool ok = service->setParameter("holeD", "80 mm", "", e);
        check(!ok && snapshot() == before && near2(vol(pattern), expected(3), 1e-3), "a parameter that makes regeneration fail changes nothing (hole larger than the plate)", e);
        check(e.contains("Hole") || e.contains(hole) || e.contains(pattern), "the failure names the feature that could not regenerate", e);
    }
    {
        const auto before = snapshot(); e.clear();
        const bool ok = service->setParameter("pitch", "500 mm", "", e);
        check(!ok && snapshot() == before, "a pattern pushed off the plate is rejected without partial results", e);
    }
    {
        const auto before = snapshot(); e.clear();
        const bool ok = service->setParameter("sweep", "500 deg", "", e);
        check(!ok && e.contains(ring) && snapshot() == before, "a parameter breaking the revolve names the revolve and rolls back", e);
    }
    {
        const auto before = snapshot(); e.clear();
        const bool ok = service->setParameter("n", "2.5 ea", "", e);
        check(!ok && e.containsIgnoreCase("whole") && snapshot() == before, "a parameter edit that makes a count fractional is rejected as a whole", e);
    }

    // ======== 10. Undo / redo ========
    {
        const auto base = snapshot();
        check(service->setParameter("plateThickness", "9 mm", "", e) && near2(vol(plate), 60 * 30 * 9, 1e-3), "edit before undo", e);
        const auto edited = snapshot();
        check(service->undo(e) && snapshot() == base, "undo restores parameters, feature values and solids", e);
        check(service->redo(e) && snapshot() == edited, "redo reapplies them", e);
        check(service->undo(e) && snapshot() == base, "undo again", e);
        const auto beforeExpr = snapshot();
        check(drive(pattern, "spacing1", "pitch / 2") && near2(valueOf(pattern, "spacing1"), 5), "edit a feature expression", e);
        check(service->undo(e) && snapshot() == beforeExpr && expressionOf(pattern, "spacing1") == "pitch", "undo restores the feature expression", e);
        check(service->redo(e) && expressionOf(pattern, "spacing1") == "pitch / 2", "redo restores it again", e);
        check(service->undo(e) && expressionOf(pattern, "spacing1") == "pitch", "back to the saved state", e);
        check(service->renameParameter("pitch", "step", e) && expressionOf(pattern, "spacing1") == "step" && service->undo(e) && expressionOf(pattern, "spacing1") == "pitch", "undo of a rename restores feature expressions", e);
    }

    // ======== 12. Compatibility: numeric features keep working and release expressions on numeric edits ========
    {
        juce::String sk2, plain, g2; service->createSketch("XY", 0, sk2, e); service->addSketchRectangle(sk2, 100, 0, 10, 10, g2, e);
        check(service->createExtrude(sk2, 4.0, false, plain, e), "a second extrude with no expression", e);
        ids.push_back(plain);
        check(service->setParameter("plateThickness", "8 mm", "", e) && near2(valueOf(plain, "depth"), 4) && near2(vol(plain), 400, 1e-3), "its depth ignores parameter changes", juce::String(vol(plain)));
        service->setParameter("plateThickness", "6 mm", "", e);
        check(service->setDimensions(plain, 10, 4, 7, 5, e) && near2(vol(plain), 700, 1e-3), "the older numeric edit path still works", e);
        check(service->setDimensions(plate, 60, 6, 6, 5, e) && expressionOf(plate, "depth") == "plateThickness", "a numeric edit that changes nothing leaves the expression", e);
        check(service->setDimensions(plate, 60, 5, 5, 5, e) && expressionOf(plate, "depth").isEmpty() && near2(vol(plate), 60 * 30 * 5, 1e-3), "a numeric edit that changes the depth releases the expression (no hidden override)", e);
        check(drive(plate, "depth", "plateThickness") && near2(vol(plate), 60 * 30 * 6, 1e-3), "and it can be driven again", e);
        const auto r = service->holeCommand(obj({ { "action", "update" }, { "id", hole }, { "parameters", obj({ { "diameter", 3.0 } }) } }));
        check((bool)r["ok"] && expressionOf(hole, "diameter").isEmpty() && near2(valueOf(hole, "diameter"), 3) && expressionOf(hole, "depth") == "plateThickness / 2", "a numeric hole edit releases only the property it changed", r["error"].toString());
        check(drive(hole, "diameter", "holeD"), "re-drive the hole diameter", e);
        const auto p = service->replicationCommand("linearPattern", obj({ { "action", "update" }, { "id", pattern }, { "parameters", obj({ { "count1", 2 } }) } }));
        check((bool)p["ok"] && expressionOf(pattern, "count1").isEmpty() && expressionOf(pattern, "spacing1") == "pitch", "a numeric pattern edit releases only the count", p["error"].toString());
        check(drive(pattern, "count1", "n"), "re-drive the pattern count", e);
    }

    // ======== 11. Save / reopen with live dependencies ========
    {
        const auto file = folder.getChildFile("features.djo"); file.deleteFile();
        auto reopened = std::make_shared<CadCommandService>();
        check(service->save(file, e) && reopened->load(file, e), "save and reopen", e);
        const auto rprop = [&](const juce::String& feature, const juce::String& name) -> juce::var
        {
            juce::String err; const auto list = reopened->featurePropertyList(feature, err);
            if (auto* a = list.getArray()) for (const auto& p : *a) if (p["property"].toString() == name) return p;
            return {};
        };
        check(rprop(plate, "depth")["expression"].toString() == "plateThickness" && rprop(hole, "depth")["expression"].toString() == "plateThickness / 2" && rprop(pattern, "count1")["expression"].toString() == "n" && rprop(pattern, "spacing1")["expression"].toString() == "pitch" && rprop(ring, "angle")["expression"].toString() == "sweep" && rprop(hole, "diameter")["expression"].toString() == "holeD", "every feature expression survives");
        const auto rvol = [&](const juce::String& id) { const auto* f = reopened->document().find(id); return f == nullptr ? -1.0 : volumeOf(f->shape); };
        check(near2(rvol(pattern), vol(pattern), 1e-6) && near2(rvol(ring), vol(ring), 1e-6), "solids are regenerated identically on load", juce::String(rvol(pattern)) + " vs " + juce::String(vol(pattern)));
        check(reopened->setParameter("plateThickness", "10 mm", "", e) && near2(rvol(plate), 60 * 30 * 10, 1e-3) && near2(rvol(pattern), 60 * 30 * 10 - 3 * kPi * 4 * 5, 1e-3), "the reopened document is live: a parameter edit updates the final solid", e + " v=" + juce::String(rvol(pattern)));
        check(reopened->setParameter("sweep", "180 deg", "", e) && near2(rvol(ring), ringFull / 2, 1e-2), "...including the revolve", e);
        check(reopened->undo(e) && near2(rvol(ring), ringFull / 4, 1e-2), "undo works in the reopened document", e);
        check(reopened->renameParameter("n", "count", e) && rprop(pattern, "count1")["expression"].toString() == "count", "rename works in the reopened document", e);
        check(near2(vol(plate), 60 * 30 * 6, 1e-3), "the original document is independent");
        // a second reopen of a file saved after rename keeps working (container rewritten)
        const auto file2 = folder.getChildFile("features2.djo"); file2.deleteFile(); auto third = std::make_shared<CadCommandService>();
        check(reopened->save(file2, e) && third->load(file2, e), "save the reopened document and open it again", e);
        juce::String err; const auto list = third->featurePropertyList(pattern, err); bool found = false; if (auto* a = list.getArray()) for (const auto& p : *a) if (p["property"].toString() == "count1" && p["expression"].toString() == "count") found = true;
        check(found, "renamed expressions persist across a second save");
    }

    report = obj({ { "check", "cad-feature-parameters" }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", juce::var(rows) } });
    return failed == 0;
}
}
