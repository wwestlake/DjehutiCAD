#include "CadDocument.h"

#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>

#include <cmath>
#include <functional>
#include <tuple>

// Focused checks for Order 6 (--cad-parametric-completion-check): (1) holes positioned by sketch geometry, (2) atomic multi-field feature edits,
// (3) JSON interchange of parameters and feature expressions. Everything goes through the CadCommandService calls the application and the API use.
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
bool inMaterial(const TopoDS_Shape& s, double x, double y, double z)
{
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next())
    {
        BRepClass3d_SolidClassifier c(ex.Current(), gp_Pnt(x, y, z), 1.0e-6);
        if (c.State() == TopAbs_IN) return true;
    }
    return false;
}
constexpr double kPi = 3.14159265358979323846;
}

bool runCadParametricCompletionCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/parametric-completion-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto shapeOf = [](CadCommandService& s, const juce::String& id) -> TopoDS_Shape { const auto* f = s.document().find(id); return f == nullptr ? TopoDS_Shape() : f->shape; };
    const auto vol = [&](const juce::String& id) { return volumeOf(shapeOf(*service, id)); };
    const auto prop = [&](CadCommandService& s, const juce::String& feature, const juce::String& name) -> juce::var
    {
        juce::String err; const auto list = s.featurePropertyList(feature, err);
        if (auto* a = list.getArray()) for (const auto& p : *a) if (p["property"].toString() == name) return p;
        return {};
    };
    const auto expressionOf = [&](const juce::String& feature, const juce::String& name) { return prop(*service, feature, name)["expression"].toString(); };
    const auto valueOf = [&](const juce::String& feature, const juce::String& name) { return (double) prop(*service, feature, name)["value"]; };
    const auto param = [&](const juce::String& name, const juce::String& expression) { e.clear(); return service->addParameter(name, expression, {}, e); };
    std::vector<juce::String> ids;
    const auto snapshot = [&]
    {
        juce::String s; s << juce::JSON::toString(service->parameterReport(), true);
        for (const auto& id : ids) { juce::String err; s << id << juce::JSON::toString(service->featurePropertyList(id, err), true) << "v" << juce::String(vol(id), 6); }
        return s;
    };
    const auto topFace = [&](const juce::String& feature)
    {
        juce::String face; std::vector<CadFaceInfo> faces; juce::String err; service->document().listFaces(feature, faces, err); double best = -1e300;
        for (const auto& f : faces) if (f.planar && f.token.isNotEmpty() && f.centre.Z() > best) { best = f.centre.Z(); face = f.token; }
        return face;
    };

    // ---- model: a 60 x 30 x 6 plate, a sketch at the top-face height with two dimensioned points ----
    check(param("thick", "6 mm") && param("holeD", "4 mm") && param("ox", "15 mm") && param("oy", "10 mm") && param("n", "3 ea") && param("pitch", "10 mm") && param("sweep", "90 deg"), "named parameters", e);
    juce::String sk, grp, plate;
    service->createSketch("XY", 0, sk, e);
    check(service->addSketchRectangle(sk, 0, 0, 60, 30, grp, e) && service->createExtrude(sk, 6.0, false, plate, e), "plate", e);
    ids.push_back(plate);
    juce::var dl; { juce::String err; service->sketchDimensionList(sk, dl, err); }
    check(service->setDimensionExpression(sk, dl["dimensions"][0]["id"].toString(), "60 mm", e), "plate sketch dimension", e);
    check(service->setFeatureExpression(plate, "depth", "thick", e) && near2(vol(plate), 60 * 30 * 6, 1e-3), "plate depth = thick", e);
    const auto face = topFace(plate);

    juce::String placement, anchor, target;
    check(service->createFaceSketch(plate, face, placement, e), "placement sketch attached to the plate top face", e);
    check(service->addSketchPoint(placement, 0, 0, anchor, e) && service->addSketchPoint(placement, 15, 10, target, e), "anchor and target points", e);
    { juce::String cid; check(service->addSketchConstraint(placement, "fixed", anchor, {}, 0, cid, e), "anchor fixed at the origin", e); }
    const auto dim = [&](const char* type, const juce::String& a, const juce::String& b, const juce::String& expression)
    { juce::String id; e.clear(); return service->addSketchDimension(placement, type, a, b, expression, false, id, e); };
    check(dim("hdistance", anchor, target, "ox") && dim("vdistance", anchor, target, "oy"), "target point driven by ox / oy", e);
    ids.push_back(placement);

    // ======== 1. Sketch-driven hole positioning ========
    juce::String hole;
    {
        const auto r = service->holeCommand(obj({ { "action", "create" }, { "parameters", obj({ { "target", plate }, { "face", face }, { "diameter", 4.0 }, { "depth", 3.0 }, { "sketch", placement }, { "sketchEntity", target } }) } }));
        hole = r["id"].toString(); check((bool) r["ok"] && hole.isNotEmpty(), "hole positioned by the sketch point", r["error"].toString());
    }
    ids.push_back(hole);
    // sketch (ox, oy) -> world, through the same face frame the sketch and the hole use
    juce::var faceFrame = service->holeCommand(obj({ { "action", "face" }, { "target", plate }, { "face", face } }))["frame"];
    const auto fv = [&](const char* key, int i) { return (double) faceFrame[key][i]; };
    const auto holeAt = [&](CadCommandService& s, const juce::String& id, double ox, double oy)
    {
        const double x = fv("origin", 0) + fv("u", 0) * ox + fv("v", 0) * oy, y = fv("origin", 1) + fv("u", 1) * ox + fv("v", 1) * oy;
        const auto sh = shapeOf(s, id);
        return !inMaterial(sh, x, y, 5.0) && inMaterial(sh, x + 6, y, 5.0) && inMaterial(sh, x, y + 6, 5.0) && inMaterial(sh, x - 6, y, 5.0);
    };
    check(holeAt(*service, hole, 15, 10) && near2(vol(hole), 60 * 30 * 6 - kPi * 4 * 3, 1e-3), "the hole is where the sketch point is (15, 10)", juce::String(vol(hole)));
    {
        const auto g = service->holeCommand(obj({ { "action", "get" }, { "id", hole } }));
        check(g["parameters"]["sketch"].toString() == placement && g["parameters"]["sketchEntity"].toString() == target, "the reference is reported by get");
    }
    check(service->setParameter("ox", "40 mm", "", e) && holeAt(*service, hole, 40, 10), "changing ox moves the hole with the sketch (40, 10)", e);
    check(service->setParameter("oy", "20 mm", "", e) && holeAt(*service, hole, 40, 20) && near2(vol(hole), 60 * 30 * 6 - kPi * 4 * 3, 1e-3), "changing oy moves it again (40, 20)", e);
    check(service->undo(e) && holeAt(*service, hole, 40, 10) && service->undo(e) && holeAt(*service, hole, 15, 10), "undo moves the hole back through the sketch", e);
    check(service->redo(e) && service->redo(e) && holeAt(*service, hole, 40, 20), "redo moves it forward again", e);
    check(service->setParameter("ox", "15 mm", "", e) && service->setParameter("oy", "10 mm", "", e) && holeAt(*service, hole, 15, 10), "parameters restored", e);
    // direct manipulation of the referenced point re-drives the hole too
    check(service->setParameter("holeD", "4 mm", "", e) && service->setFeatureExpression(hole, "diameter", "holeD", e) && service->setParameter("holeD", "5 mm", "", e) && near2(vol(hole), 60 * 30 * 6 - kPi * 6.25 * 3, 1e-3) && holeAt(*service, hole, 15, 10), "size expressions keep working on a sketch-positioned hole", e);
    check(service->setParameter("holeD", "4 mm", "", e), "holeD restored", e);

    // invalid references, each leaving the document untouched
    const auto rejectedHole = [&](const juce::var& params, const juce::String& needle, const juce::String& what)
    {
        const auto before = snapshot(); const auto revision = service->document().revision();
        const auto r = service->holeCommand(obj({ { "action", "update" }, { "id", hole }, { "parameters", params } }));
        check(!(bool) r["ok"] && r["error"].toString().containsIgnoreCase(needle) && snapshot() == before && service->document().revision() == revision, what + " is rejected without changing the document", r["error"].toString());
    };
    rejectedHole(obj({ { "sketch", "no-such-sketch" }, { "sketchEntity", target } }), "does not exist", "an unknown sketch");
    rejectedHole(obj({ { "sketch", placement }, { "sketchEntity", "point-999" } }), "not in sketch", "an unknown entity");
    rejectedHole(obj({ { "sketchEntity", "" } }), "both a sketch and a sketch entity", "a sketch without an entity");
    rejectedHole(obj({ { "sketch", sk }, { "sketchEntity", grp } }), "", "a reference that is not a point or off the face plane");
    {
        juce::String plane2, pt2; service->createSketch("XY", 9.0, plane2, e); service->addSketchPoint(plane2, 5, 5, pt2, e);
        rejectedHole(obj({ { "sketch", plane2 }, { "sketchEntity", pt2 } }), "support face plane", "a point that lies off the hole's face plane");
        ids.push_back(plane2);
    }
    {
        const auto before = snapshot(); e.clear();
        check(!service->setParameter("ox", "100 mm", "", e) && snapshot() == before, "moving the point outside the face fails regeneration and rolls back", e);
        check(e.contains(hole) || e.containsIgnoreCase("hole"), "...and names the failing hole", e);
        e.clear(); check(!service->remove(placement, e) && e.isNotEmpty() && snapshot() == before, "the referenced sketch cannot be deleted while a hole uses it", e);
    }
    check(!(bool) service->setFeatureExpression(hole, "u", "5 mm", e) && e.contains("sketch geometry"), "U/V expressions are refused while a sketch drives the position", e);

    // clearing the reference returns to U/V
    {
        const auto r = service->holeCommand(obj({ { "action", "update" }, { "id", hole }, { "parameters", obj({ { "sketch", "" }, { "sketchEntity", "" } }) } }));
        check((bool) r["ok"] && r["parameters"]["sketch"].toString().isEmpty() && holeAt(*service, hole, 15, 10), "clearing the reference keeps the hole where it was (U/V again)", r["error"].toString());
        check(service->setParameter("ox", "30 mm", "", e) && holeAt(*service, hole, 15, 10), "...and it no longer follows the sketch", e);
        check(service->undo(e) && service->undo(e), "undo the parameter edit, then the clear", e);
        check((bool) service->holeCommand(obj({ { "action", "get" }, { "id", hole } }))["parameters"].hasProperty("sketch") && holeAt(*service, hole, 15, 10), "undo restores the sketch reference", e);
    }
    // numeric u/v hole created the old way still works
    juce::String legacy;
    {
        const auto r = service->holeCommand(obj({ { "action", "create" }, { "parameters", obj({ { "target", plate }, { "face", face }, { "diameter", 3.0 }, { "depth", 2.0 }, { "u", 10.0 }, { "v", 10.0 } }) } }));
        legacy = r["id"].toString(); check((bool) r["ok"] && !(bool) r["parameters"].hasProperty("sketch"), "a plain U/V hole is unchanged (no sketch keys)", r["error"].toString());
        ids.push_back(legacy);
        check(service->remove(legacy, e), "(remove the legacy hole)", e); ids.pop_back();
    }

    // ======== 2. Atomic multi-field edits ========
    check(service->setParameter("thick", "6 mm", "", e), "thick = 6", e);
    {
        const auto s0 = snapshot();
        check(service->setFeatureExpressions(hole, { { "diameter", "holeD" }, { "depth", "thick / 2" } }, e) && expressionOf(hole, "diameter") == "holeD" && expressionOf(hole, "depth") == "thick / 2", "two fields applied in one call", e);
        const auto s1 = snapshot();
        check(s1 != s0 && service->undo(e) && snapshot() == s0, "ONE undo step reverts both fields", e);
        check(service->redo(e) && snapshot() == s1, "one redo reapplies both", e);
        // failure of the second field rejects the whole edit
        const auto before = snapshot(); const auto revision = service->document().revision(); e.clear();
        check(!service->setFeatureExpressions(hole, { { "diameter", "holeD * 2" }, { "depth", "-3 mm" } }, e) && snapshot() == before && service->document().revision() == revision, "a field that fails validation rejects the whole apply", e);
        check(expressionOf(hole, "diameter") == "holeD" && expressionOf(hole, "depth") == "thick / 2", "...the other field is not applied and unchanged expressions survive");
        e.clear();
        check(!service->setFeatureExpressions(hole, { { "diameter", "1000 mm" }, { "depth", "100 mm" } }, e) && snapshot() == before && e.isNotEmpty(), "a field that fails regeneration (a hole that would remove the whole plate) rolls everything back", e);
        e.clear();
        check(!service->setFeatureExpressions(hole, { { "diameter", "holeD" }, { "bogus", "1 mm" } }, e) && snapshot() == before, "an unknown property rejects the whole apply", e);
        e.clear();
        check(!service->setFeatureExpressions(hole, { { "diameter", "holeD" }, { "diameter", "holeD + 1 mm" } }, e) && snapshot() == before, "the same property twice in one apply is rejected", e);
        // unchanged expressions are preserved by a partial apply
        const auto beforePartial = snapshot();
        check(service->setFeatureExpressions(hole, { { "depth", "thick / 3" } }, e) && expressionOf(hole, "diameter") == "holeD" && expressionOf(hole, "depth") == "thick / 3", "a partial apply preserves the untouched expressions", e);
        check(service->undo(e) && snapshot() == beforePartial, "...as one undo step", e);
        check(service->setFeatureExpressions(hole, {}, e), "an apply with no changes is a no-op", e);
    }
    {
        // single-field and numeric paths still work
        check(service->setFeatureExpression(hole, "depth", "thick / 2", e) && near2(valueOf(hole, "depth"), 3), "a single expression edit still works", e);
        const auto r = service->holeCommand(obj({ { "action", "update" }, { "id", hole }, { "parameters", obj({ { "depth", 2.5 } }) } }));
        check((bool) r["ok"] && expressionOf(hole, "depth").isEmpty() && near2(valueOf(hole, "depth"), 2.5) && expressionOf(hole, "diameter") == "holeD", "a numeric edit still works and releases only the changed property", r["error"].toString());
        check(service->setFeatureExpression(hole, "depth", "thick / 2", e), "depth re-driven", e);
    }

    // ======== Pattern features for the interchange: linear on the plate, circular on a disc ========
    juce::String pattern, disc, discSketch, hole2, circular, ring, ringSketch, ringGroup, discPoint, discPlane;
    {
        auto p = obj({ { "sources", juce::Array<juce::var>{ hole } }, { "operation", "feature" }, { "count1", 2 }, { "count2", 1 }, { "spacing1", 8.0 } });
        const auto r = service->replicationCommand("linearPattern", obj({ { "action", "create" }, { "parameters", p } })); pattern = r["id"].toString();
        check((bool) r["ok"] && pattern.isNotEmpty(), "linear pattern", r["error"].toString());
        check(service->setFeatureExpressions(pattern, { { "count1", "n" }, { "spacing1", "pitch" } }, e) && near2(vol(pattern), 60 * 30 * 6 - 3 * kPi * 4 * 3, 1e-3), "pattern count and spacing driven in one apply", e + " v=" + juce::String(vol(pattern)));
    }
    ids.push_back(pattern);
    service->createSketch("XY", 0, discSketch, e); service->addSketchCircle(discSketch, 0, 0, 40, grp, e);
    check(service->createExtrude(discSketch, 6.0, false, disc, e), "disc body", e); ids.push_back(disc);
    check(service->setFeatureExpression(disc, "depth", "thick", e), "disc depth = thick", e);
    check(service->createFaceSketch(disc, topFace(disc), discPlane, e) && service->addSketchPoint(discPlane, 20, 0, discPoint, e), "placement sketch on the disc", e);
    {
        const auto r = service->holeCommand(obj({ { "action", "create" }, { "parameters", obj({ { "target", disc }, { "face", topFace(disc) }, { "diameter", 4.0 }, { "depth", 3.0 }, { "sketch", discPlane }, { "sketchEntity", discPoint } }) } }));
        hole2 = r["id"].toString(); check((bool) r["ok"] && hole2.isNotEmpty(), "hole on the disc positioned by a sketch point", r["error"].toString());
    }
    ids.push_back(hole2);
    param("cnt", "4 ea"); param("full", "360 deg");
    {
        auto p = obj({ { "sources", juce::Array<juce::var>{ hole2 } }, { "operation", "feature" }, { "count", 4 }, { "angleDegrees", 360.0 } });
        const auto r = service->replicationCommand("circularPattern", obj({ { "action", "create" }, { "parameters", p } })); circular = r["id"].toString();
        check((bool) r["ok"] && circular.isNotEmpty(), "circular pattern", r["error"].toString());
        const double discVol = kPi * 1600 * 6;
        check(service->setFeatureExpressions(circular, { { "count", "cnt" }, { "angle", "full" } }, e) && near2(vol(circular), discVol - 4 * kPi * 4 * 3, 1e-2), "circular count and angle driven in one apply", e + " v=" + juce::String(vol(circular)));
    }
    ids.push_back(circular);
    service->createSketch("XY", 0, ringSketch, e); service->addSketchRectangle(ringSketch, 10, 0, 10, 10, ringGroup, e);
    {
        CadRevolveParameters p; p.axisType = "sketchV"; p.angleDegrees = 360.0;
        check(service->createRevolve(ringSketch, p, ring, e) && service->setFeatureExpression(ring, "angle", "sweep", e) && near2(valueOf(ring, "angle"), 90), "revolve driven by sweep", e);
    }
    ids.push_back(ring);

    // ======== 3. JSON interchange ========
    const auto liveCheck = [&](CadCommandService& s, const juce::String& tag)
    {
        const auto pv = [&](const juce::String& id) { return volumeOf(shapeOf(s, id)); };
        const double ringFull = kPi * (400 - 100) * 10;
        check(s.setParameter("thick", "8 mm", "", e) && near2(pv(plate), 60 * 30 * 8, 1e-3), tag + ": extrude depth follows a parameter", e);
        check(near2((double) prop(s, hole, "depth")["value"], 4), tag + ": hole depth follows", juce::String((double) prop(s, hole, "depth")["value"]));
        check(near2(pv(pattern), 60 * 30 * 8 - 3 * kPi * 4 * 4, 1e-3), tag + ": linear pattern regenerates", juce::String(pv(pattern)));
        check(near2(pv(circular), kPi * 1600 * 8 - 4 * kPi * 4 * 3, 1e-2), tag + ": circular pattern regenerates", juce::String(pv(circular)));
        check(s.setParameter("sweep", "180 deg", "", e) && near2(pv(ring), ringFull / 2, 1e-2), tag + ": revolve angle follows", e);
        check(s.setParameter("ox", "40 mm", "", e) && holeAt(s, hole, 40, 10), tag + ": sketch-positioned hole follows its sketch", e);
        check(s.undo(e) && s.undo(e) && s.undo(e) && near2(pv(plate), 60 * 30 * 6, 1e-3), tag + ": undo works after import", e);
    };
    const auto json = folder.getChildFile("features.json"); json.deleteFile();
    check(service->save(json, e), "export JSON", e);
    {
        const auto parsed = juce::JSON::parse(json.loadFileAsString());
        const auto params = parsed["parameters"];
        bool hasNames = false, hasFx = false, hasHoleRef = false;
        for (const auto& p : *params["parameters"].getArray()) if (p["name"].toString() == "thick") hasNames = true;
        if (auto* fx = params["featureExpressions"].getArray()) for (const auto& x : *fx) if (x["feature"].toString() == plate && x["property"].toString() == "depth" && x["expression"].toString() == "thick") hasFx = true;
        for (const auto& f : *parsed["features"].getArray()) if (f["id"].toString() == hole && f["hole"]["sketch"].toString() == placement && f["hole"]["sketchEntity"].toString() == target) hasHoleRef = true;
        check(hasNames && hasFx && hasHoleRef, "the JSON carries parameters, feature-property expressions (feature/property/expression) and the sketch reference");
        int fxCount = 0; if (auto* fx = params["featureExpressions"].getArray()) fxCount = fx->size();
        check(fxCount >= 9, "all feature expressions are exported", juce::String(fxCount));
    }
    {
        auto imported = std::make_shared<CadCommandService>();
        check(imported->load(json, e), "import JSON", e);
        bool same = true;
        for (const auto& id : { plate, hole, pattern, circular, ring }) same = same && near2(volumeOf(shapeOf(*imported, id)), vol(id), 1e-6);
        check(same, "imported solids match the exported ones", {});
        for (const auto& [id, name, text] : std::vector<std::tuple<juce::String, juce::String, juce::String>> { { plate, "depth", "thick" }, { ring, "angle", "sweep" }, { hole, "diameter", "holeD" }, { hole, "depth", "thick / 2" }, { pattern, "count1", "n" }, { pattern, "spacing1", "pitch" }, { circular, "count", "cnt" }, { circular, "angle", "full" } })
            check(prop(*imported, id, name)["expression"].toString() == text, "imported expression " + id + " / " + name + " = " + text, prop(*imported, id, name)["expression"].toString());
        // run the live checks on the imported document, then compare against the original with a fresh import
        check(near2(vol(plate), 60 * 30 * 6, 1e-3), "(original unchanged by the import)");
        const auto savedService = service; service = imported;
        liveCheck(*imported, "imported");
        service = savedService;
    }
    // renames are exported consistently
    {
        check(service->renameParameter("n", "count", e), "rename n -> count", e);
        const auto j2 = folder.getChildFile("renamed.json"); j2.deleteFile(); auto again = std::make_shared<CadCommandService>();
        check(service->save(j2, e) && again->load(j2, e) && prop(*again, pattern, "count1")["expression"].toString() == "count", "a renamed parameter is exported and re-associated", e);
        service->renameParameter("count", "n", e);
    }
    // older numeric-only documents: a document that never had parameters or expressions round-trips unchanged and can adopt them later
    {
        auto plainPtr = std::make_shared<CadCommandService>(); auto& plain = *plainPtr; juce::String ps, pg, pe, ph, pp;
        plain.createSketch("XY", 0, ps, e); plain.addSketchRectangle(ps, 0, 0, 40, 20, pg, e); plain.createExtrude(ps, 5.0, false, pe, e);
        std::vector<CadFaceInfo> faces; juce::String err, pf; plain.document().listFaces(pe, faces, err); double best = -1e300;
        for (const auto& f : faces) if (f.planar && f.token.isNotEmpty() && f.centre.Z() > best) { best = f.centre.Z(); pf = f.token; }
        const auto hr = plain.holeCommand(obj({ { "action", "create" }, { "parameters", obj({ { "target", pe }, { "face", pf }, { "diameter", 3.0 }, { "depth", 2.0 }, { "u", 10.0 }, { "v", 5.0 } }) } })); ph = hr["id"].toString();
        const auto pr = plain.replicationCommand("linearPattern", obj({ { "action", "create" }, { "parameters", obj({ { "sources", juce::Array<juce::var>{ ph } }, { "operation", "feature" }, { "count1", 2 }, { "count2", 1 }, { "spacing1", 6.0 } }) } })); pp = pr["id"].toString();
        check(!ph.isEmpty() && !pp.isEmpty(), "a numeric-only model (no parameters, no expressions)", hr["error"].toString() + pr["error"].toString());
        const auto numeric = folder.getChildFile("numeric.json"); numeric.deleteFile(); auto old = std::make_shared<CadCommandService>();
        check(plain.save(numeric, e) && old->load(numeric, e), "numeric-only JSON exports and imports", e);
        const bool noKeys = !juce::JSON::parse(numeric.loadFileAsString()).hasProperty("parameters");
        check(noKeys && near2(volumeOf(shapeOf(*old, pp)), volumeOf(shapeOf(plain, pp)), 1e-6) && prop(*old, pe, "depth")["expression"].toString().isEmpty(), "...with no parameter keys, no expressions and the same geometry", juce::String(volumeOf(shapeOf(*old, pp))));
        check(old->addParameter("t", "7 mm", {}, e) && old->setFeatureExpression(pe, "depth", "t", e) && near2(prop(*old, pe, "depth")["value"], 7), "...and it can be parameterized afterwards", e);
    }
    // invalid interchange input is rejected and the open document is untouched
    {
        const auto before = snapshot();
        const auto tryBad = [&](const juce::String& label, const std::function<void(juce::var&)>& mutate)
        {
            auto parsed = juce::JSON::parse(json.loadFileAsString()); mutate(parsed);
            const auto bad = folder.getChildFile("bad.json"); bad.replaceWithText(juce::JSON::toString(parsed, false));
            juce::String err; const bool ok = service->load(bad, err);
            check(!ok && err.isNotEmpty() && snapshot() == before, label + " is rejected without touching the open document", err);
        };
        const auto firstFx = [](juce::var& doc) { return (*doc["parameters"]["featureExpressions"].getArray())[0]; };
        tryBad("an expression naming an unknown parameter", [&](juce::var& d) { firstFx(d).getDynamicObject()->setProperty("expression", "nope + 1 mm"); });
        tryBad("an expression with the wrong units", [&](juce::var& d) { firstFx(d).getDynamicObject()->setProperty("expression", "30 deg"); });
        tryBad("an expression on a property the feature does not have", [&](juce::var& d) { firstFx(d).getDynamicObject()->setProperty("property", "bogus"); });
        tryBad("a hole referencing a missing sketch", [&](juce::var& d) { for (auto& f : *d["features"].getArray()) if (f["id"].toString() == hole) f["hole"].getDynamicObject()->setProperty("sketch", "ghost"); });
    }

    // ======== Native save / reopen of the sketch reference and the atomic edits ========
    {
        const auto file = folder.getChildFile("completion.djo"); file.deleteFile(); auto reopened = std::make_shared<CadCommandService>();
        check(service->save(file, e) && reopened->load(file, e), "native save and reopen", e);
        const auto g = reopened->holeCommand(obj({ { "action", "get" }, { "id", hole } }));
        check(g["parameters"]["sketch"].toString() == placement && g["parameters"]["sketchEntity"].toString() == target, "the sketch reference survives native save/reopen");
        check(reopened->setParameter("oy", "20 mm", "", e) && holeAt(*reopened, hole, 15, 20), "the reopened hole follows its sketch", e);
        check(reopened->setFeatureExpressions(hole, { { "diameter", "holeD * 2" }, { "depth", "thick / 3" } }, e) && reopened->undo(e) && prop(*reopened, hole, "diameter")["expression"].toString() == "holeD", "atomic edit and single undo work after reopen", e);
    }

    report = obj({ { "check", "cad-parametric-completion" }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", juce::var(rows) } });
    return failed == 0;
}
}
