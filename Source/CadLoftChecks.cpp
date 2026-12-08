#include "CadDocument.h"
#include "CadWorkspacePanel.h"
#include "CadSelection.h"

#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <algorithm>
#include <cmath>

// Order 10 (--cad-loft-check): end-to-end Loft verification through the CadCommandService calls used by the application, the agent and the FRust host
// (modelingCommand("loft", ...)), the authoritative undo stack, native .djo save/load, and the workspace panel's automation interface.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
juce::var strings(std::initializer_list<juce::String> ids) { juce::Array<juce::var> a; for (const auto& s : ids) a.add(s); return a; }
juce::StringArray sa(std::initializer_list<juce::String> ids) { juce::StringArray a; for (const auto& s : ids) a.add(s); return a; }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
bool nearRel(double a, double b, double rel = 1.0e-6) { return std::isfinite(a) && std::abs(a - b) <= std::max(1.0e-5, std::abs(b) * rel); }
}

bool runCadLoftCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/loft-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", ok ? juce::String() : detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };
    const auto pi = juce::MathConstants<double>::pi;
    juce::String e;
    const auto req = [](const char* action, const juce::String& id, const juce::var& parameters)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("action", action);
        if (id.isNotEmpty()) o->setProperty("id", id);
        if (parameters.isObject()) o->setProperty("parameters", parameters);
        return juce::var(o);
    };
    const auto circle = [&](CadCommandService& s, double z, double radius)
    { juce::String sk, ent; s.createSketch("XY", z, sk, e); s.addSketchCircle(sk, 0, 0, radius, ent, e); return sk; };
    const auto square = [&](CadCommandService& s, double z, double side)
    { juce::String sk, group; s.createSketch("XY", z, sk, e); s.addSketchRectangle(sk, -side / 2, -side / 2, side, side, group, e); return sk; };
    const auto state = [&](CadCommandService& s)
    { const auto tmp = folder.getChildFile("state.json"); juce::String err; s.document().exportJson(tmp, err); return tmp.loadFileAsString(); };
    const auto feature = [&](CadCommandService& s, const juce::String& id) { return s.document().find(id); };
    const auto volume = [&](CadCommandService& s, const juce::String& id) { const auto* f = feature(s, id); return f == nullptr ? 0.0 : volumeOf(f->shape); };
    const auto valid = [&](CadCommandService& s, const juce::String& id)
    { const auto* f = feature(s, id); return f != nullptr && !f->shape.IsNull() && BRepCheck_Analyzer(f->shape).IsValid(); };
    const auto sectionIds = [&](CadCommandService& s, const juce::String& id)
    { juce::StringArray a; if (const auto* f = feature(s, id)) for (const auto& v : *f->modeling["sections"].getArray()) a.add(v.toString()); return a; };
    const auto loftParams = [&](std::initializer_list<juce::String> ids)
    { return obj({ { "sections", strings(ids) }, { "ruled", true } }); };
    const auto rejected = [&](const juce::var& reply, const juce::String& what, const juce::String& code = {})
    { check(!(bool) reply["ok"] && reply["error"].toString().isNotEmpty() && (code.isEmpty() || reply["code"].toString() == code), what + " is rejected with a diagnostic", reply.toString() + " code=" + reply["code"].toString() + " err=" + reply["error"].toString()); };

    auto service = std::make_shared<CadCommandService>();
    // Radii 2, 5, 4 at z = 0, 10, 20: ruled volume 10pi/3 (4+10+25) + 10pi/3 (25+20+16) = 1000pi/3 (non-linear radius, so removing the middle section changes it).
    const auto s0 = circle(*service, 0, 2), s1 = circle(*service, 10, 5), s2 = circle(*service, 20, 4);

    // ---- A. Basic Loft ---------------------------------------------------------------------------------------------------------------------------------
    auto r = service->modelingCommand("loft", req("create", {}, loftParams({ s0, s1, s2 })));
    const auto id = r["id"].toString();
    check((bool) r["ok"] && id.isNotEmpty(), "A: three-section Loft creation succeeds", r["error"].toString());
    check(valid(*service, id), "A: Loft shape is a valid, non-null B-Rep");
    check(nearRel(volume(*service, id), 1000 * pi / 3), "A: Loft volume matches the analytic ruled volume 1000pi/3", juce::String(volume(*service, id)));
    {
        const auto* f = feature(*service, id);
        check(f != nullptr && f->type == "loft" && sectionIds(*service, id) == sa({ s0, s1, s2 }), "A: Loft feature is in the document with its ordered section references");
        int count = 0; for (const auto& item : service->document().features()) if (item.type == "loft") ++count;
        check(count == 1, "A: exactly one Loft feature is added");
    }

    // ---- B. Section ordering reaches the construction ----------------------------------------------------------------------------------------------------
    r = service->modelingCommand("loft", req("update", id, loftParams({ s2, s1, s0 })));
    check((bool) r["ok"] && sectionIds(*service, id) == sa({ s2, s1, s0 }) && nearRel(volume(*service, id), 1000 * pi / 3), "B: reversing the full section order is stored and rebuilt (same volume by symmetry)", r["error"].toString());
    r = service->modelingCommand("loft", req("update", id, loftParams({ s0, s2, s1 })));
    check((bool) r["ok"] ? (sectionIds(*service, id) == sa({ s0, s2, s1 }) && !nearRel(volume(*service, id), 1000 * pi / 3)) : (r["error"].toString().contains("self-intersect") && sectionIds(*service, id) == sa({ s2, s1, s0 }) && nearRel(volume(*service, id), 1000 * pi / 3)), "B: a different order reaches ThruSections (rebuilt differently or rejected as self-intersecting, leaving the old Loft intact)", r["error"].toString() + " vol=" + juce::String(volume(*service, id)));
    r = service->modelingCommand("loft", req("update", id, loftParams({ s0, s1, s2 })));
    check((bool) r["ok"] && nearRel(volume(*service, id), 1000 * pi / 3), "B: restoring the order restores the volume", r["error"].toString());
    r = service->modelingCommand("loft", req("update", id, loftParams({ s0, s2 })));
    check((bool) r["ok"] && sectionIds(*service, id).size() == 2 && nearRel(volume(*service, id), 560 * pi / 3), "B: removing the middle section rebuilds a two-section Loft (560pi/3)", r["error"].toString() + " vol=" + juce::String(volume(*service, id)));
    const auto s3 = circle(*service, 30, 3);
    r = service->modelingCommand("loft", req("update", id, loftParams({ s0, s1, s2, s3 })));
    check((bool) r["ok"] && sectionIds(*service, id).size() == 4 && nearRel(volume(*service, id), 1000 * pi / 3 + 370 * pi / 3), "B: adding a fourth section extends the Loft (+370pi/3)", r["error"].toString() + " vol=" + juce::String(volume(*service, id)));
    service->modelingCommand("loft", req("update", id, loftParams({ s0, s1, s2 })));

    // ---- C. Section parameters ----------------------------------------------------------------------------------------------------------------------------
    {
        const auto q0 = square(*service, 0, 10), q1 = square(*service, 10, 10), q2 = square(*service, 20, 10);
        auto p = obj({ { "sections", strings({ q0, q1, q2 }) }, { "ruled", true } });
        r = service->modelingCommand("loft", req("create", {}, p)); const auto prism = r["id"].toString();
        check((bool) r["ok"] && nearRel(volume(*service, prism), 2000), "C: aligned square sections give a 10x10x20 prism (2000)", r["error"].toString());
        const auto withParams = [&](const char* key, juce::var values, const char* alignment = "manual")
        { auto q = obj({ { "sections", strings({ q0, q1, q2 }) }, { "ruled", true }, { "alignment", alignment } }); q.getDynamicObject()->setProperty(key, values); return q; };
        // Auto correspondence re-aligns the sections itself (CheckCompatibility), so offsets are stored but have no geometric effect there; manual honours them.
        r = service->modelingCommand("loft", req("update", prism, withParams("offsets", juce::Array<juce::var>{ 0, 1, 2 }, "auto")));
        check((bool) r["ok"] && nearRel(volume(*service, prism), 2000), "C (limitation, documented): with automatic correspondence offsets are stored but do not alter the geometry", r["error"].toString() + " vol=" + juce::String(volume(*service, prism)));
        juce::Array<juce::var> offsets{ 0, 1, 2 };
        r = service->modelingCommand("loft", req("update", prism, withParams("offsets", offsets)));
        check((bool) r["ok"] && valid(*service, prism) && feature(*service, prism)->modeling["offsets"].size() == 3 && (int) feature(*service, prism)->modeling["offsets"][2] == 2, "C: per-section offsets are stored per section and rebuild a valid solid", r["error"].toString());
        const auto twisted = volume(*service, prism);
        check(twisted > 0 && !nearRel(twisted, 2000, 1e-4), "C: nonzero starting-edge offsets change the geometry (twisted correspondence)", juce::String(twisted));
        r = service->modelingCommand("loft", req("update", prism, withParams("offsets", juce::Array<juce::var>{ 0, 0, 0 })));
        check((bool) r["ok"] && nearRel(volume(*service, prism), 2000), "C: zero offsets restore the prism", r["error"].toString());
        r = service->modelingCommand("loft", req("update", prism, withParams("reverseSections", juce::Array<juce::var>{ true, true, true })));
        check((bool) r["ok"] && nearRel(volume(*service, prism), 2000) && (bool) feature(*service, prism)->modeling["reverseSections"][1], "C: reversing every section keeps the prism and stores the flags", r["error"].toString());
        r = service->modelingCommand("loft", req("update", prism, withParams("reverseSections", juce::Array<juce::var>{ false, true, false })));
        const auto mixed = r["ok"] ? volume(*service, prism) : -1.0;
        check(!(bool) r["ok"] ? r["error"].toString().isNotEmpty() : (valid(*service, prism) && !nearRel(mixed, 2000, 1e-4)), "C: reversing one section either changes the geometry or fails with a diagnostic", r["error"].toString() + " vol=" + juce::String(mixed));
        r = service->modelingCommand("loft", req("update", prism, withParams("offsets", juce::Array<juce::var>{ 0, 9, 0 })));
        rejected(r, "C: an offset beyond the section's edge count");
        r = service->modelingCommand("loft", req("update", prism, withParams("seamAngles", juce::Array<juce::var>{ 0, 30, 0 })));
        rejected(r, "C: a numeric seam angle on a polygon section");
        r = service->modelingCommand("loft", req("update", prism, withParams("offsets", juce::Array<juce::var>{ 0, 1 })));
        rejected(r, "C: a per-section array with the wrong length");
        // Seam angle on circular sections: parameter is stored and the solid stays valid with the same volume (a circle's start point does not change its area).
        const auto seamLoft = service->modelingCommand("loft", req("create", {}, obj({ { "sections", strings({ s0, s1, s2 }) }, { "ruled", true }, { "seamAngles", juce::Array<juce::var>{ 0, 45, 90 } } })));
        check((bool) seamLoft["ok"] && valid(*service, seamLoft["id"].toString()) && nearRel(volume(*service, seamLoft["id"].toString()), 1000 * pi / 3) && (double) feature(*service, seamLoft["id"].toString())->modeling["seamAngles"][2] == 90.0, "C: circular seam angles are stored per section and build a valid solid; the swept volume is unchanged by design", seamLoft["error"].toString());
    }

    // ---- D. Editing ------------------------------------------------------------------------------------------------------------------------------------------
    {
        auto panelService = std::make_shared<CadCommandService>();
        const auto a = circle(*panelService, 0, 2), b = circle(*panelService, 10, 3), c = circle(*panelService, 20, 4);
        auto panel = std::make_unique<CadWorkspacePanel>(panelService); panel->setSize(1400, 900);
        auto selection = std::make_shared<CadSelection>(); panel->setSelection(selection);
        const auto selectId = [&](const juce::String& sid) { panel->automation(obj({ { "action", "select" }, { "id", sid } })); };
        const auto click = [&](const juce::String& button) { return panel->automation(obj({ { "action", "click" }, { "button", button } })); };
        const auto setField = [&](const juce::String& field, juce::var value) { return panel->automation(obj({ { "action", "set" }, { "field", field }, { "value", value } })); };
        selectId(a); panel->automation(obj({ { "action", "command" }, { "command", "loft" } }));
        selectId(c); selectId(b);                                  // picking order: a (preselected), c, b
        click("loftUp2");                                          // move b before c
        setField("adv_ruled", true); setField("loftOffset1", 0); setField("loftReverse2", true);
        auto st = click("apply");
        juce::String lid; for (const auto& f : panelService->document().features()) if (f.type == "loft") lid = f.id;
        check((bool) st["ok"] && lid.isNotEmpty() && sectionIds(*panelService, lid) == sa({ a, b, c }), "D: panel Loft creation honours picking order and Move-up", st.toString());
        check(lid.isNotEmpty() && (bool) feature(*panelService, lid)->modeling["reverseSections"][2] && !(bool) feature(*panelService, lid)->modeling["reverseSections"][0], "D: panel stores the reverse flag on the intended section");
        click("modelingEdit");
        check(panel->modelingSettings["sections"].size() == 3 && panel->modelingSettings["sections"][1].toString() == b, "D: reopening the Loft restores its sections in the panel");
        click("loftDown0"); click("loftDown1"); click("loftUp1");   // a,b,c -> b,a,c -> b,c,a -> c,b,a (a monotone order, so the loft stays valid); parameters travel with their sections
        st = click("apply");
        check((bool) st["ok"] && sectionIds(*panelService, lid) == sa({ c, b, a }) && (bool) feature(*panelService, lid)->modeling["reverseSections"][0] && !(bool) feature(*panelService, lid)->modeling["reverseSections"][2], "D: edit regenerates with the new order and the per-section flag stays attached to its sketch", st.toString() + " sections=" + sectionIds(*panelService, lid).joinIntoString(",") + " rev=" + feature(*panelService, lid)->modeling["reverseSections"].toString());
        click("modelingEdit"); click("loftRemove1"); // remove b: remaining c, a
        st = click("apply");
        check((bool) st["ok"] && sectionIds(*panelService, lid) == sa({ c, a }) && (bool) feature(*panelService, lid)->modeling["reverseSections"][0] && feature(*panelService, lid)->modeling["offsets"].size() == 2, "D: removing a section removes its parameter entries and shifts the rest", st.toString());
        const auto before = state(*panelService);
        click("modelingEdit"); setField("adv_ruled", false); click("modelingPreview");
        st = click("cancel");
        check(!(bool) st["state"]["modelingPreview"] && state(*panelService) == before && sectionIds(*panelService, lid) == sa({ c, a }), "D: cancelling an edit preserves the committed Loft exactly");
        // Selection session cancel restores sections and all parameter arrays (Order 9 path), then Done keeps them.
        click("modelingEdit"); selectId(b);
        check(panel->modelingSettings["sections"].size() == 3, "D: re-entering the edit and picking appends a section");
        panel->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        check(panel->modelingSettings["sections"].size() == 2 && panel->modelingSettings["offsets"].size() == 2 && panel->modelingSettings["reverseSections"].size() == 2 && panel->modelingSettings["seamAngles"].size() == 2, "D: Esc restores sections, offsets, reverse flags and seam angles to the session start");
        click("cancel");
    }
    {
        // Failed regeneration leaves the committed feature and document untouched.
        const auto q0 = square(*service, 0, 10), q1 = square(*service, 10, 10);
        r = service->modelingCommand("loft", req("create", {}, loftParams({ q0, q1 }))); const auto lid = r["id"].toString();
        const auto before = state(*service); const auto revision = service->document().revision();
        auto bad = obj({ { "sections", strings({ q0, s1 }) }, { "ruled", true }, { "alignment", "manual" } });
        r = service->modelingCommand("loft", req("update", lid, bad));
        check(!(bool) r["ok"] && state(*service) == before && service->document().revision() == revision, "D: a failed regeneration (manual correspondence, 4 vs 1 edges) is rejected and leaves the document unchanged", r.toString());
        check(valid(*service, lid) && nearRel(volume(*service, lid), 1000), "D: the previously committed geometry is intact after the failed edit", juce::String(volume(*service, lid)));
        service->modelingCommand("loft", req("delete", lid, {}));
    }

    // ---- E. Undo / redo ------------------------------------------------------------------------------------------------------------------------------------
    {
        auto u = std::make_shared<CadCommandService>(); juce::String err;
        const auto a = circle(*u, 0, 2), b = circle(*u, 10, 5), c = circle(*u, 20, 4);
        const auto sketches = (int) u->document().features().size();
        r = u->modelingCommand("loft", req("create", {}, loftParams({ a, b, c }))); const auto lid = r["id"].toString();
        check((bool) r["ok"] && (int) u->document().features().size() == sketches + 1, "E: create adds one feature");
        r = u->modelingCommand("loft", req("update", lid, loftParams({ a, c })));
        check((bool) r["ok"] && sectionIds(*u, lid).size() == 2, "E: edit applies");
        check(u->undo(err) && sectionIds(*u, lid).size() == 3 && nearRel(volume(*u, lid), 1000 * pi / 3), "E: undo of the edit restores three sections and the geometry", err);
        check(u->redo(err) && sectionIds(*u, lid).size() == 2 && nearRel(volume(*u, lid), 560 * pi / 3), "E: redo of the edit reapplies it", err);
        check(u->undo(err) && u->undo(err) && feature(*u, lid) == nullptr && (int) u->document().features().size() == sketches, "E: undo of the create removes the Loft and keeps its source sketches", err);
        check(u->redo(err) && feature(*u, lid) != nullptr && sectionIds(*u, lid).size() == 3 && valid(*u, lid), "E: redo of the create restores a valid Loft", err);
        // An uncommitted preview must not alter history or the document.
        const auto revision = u->document().revision(); const auto before = state(*u);
        r = u->modelingCommand("loft", req("preview", lid, obj({ { "ruled", false } })));
        check((bool) r["ok"] && u->document().revision() == revision && state(*u) == before, "E: a preview is not committed and does not change the revision", r["error"].toString());
        check(u->undo(err) && feature(*u, lid) == nullptr, "E: the undo after a preview undoes the previous committed step, not the preview", err);
    }

    // ---- F. Save and reopen -----------------------------------------------------------------------------------------------------------------------------
    {
        auto saveService = std::make_shared<CadCommandService>(); juce::String err;
        const auto q0 = square(*saveService, 0, 10), q1 = square(*saveService, 10, 6), q2 = square(*saveService, 20, 8);
        auto p = obj({ { "sections", strings({ q0, q1, q2 }) }, { "ruled", true }, { "offsets", juce::Array<juce::var>{ 0, 1, 0 } }, { "reverseSections", juce::Array<juce::var>{ false, false, false } }, { "seamAngles", juce::Array<juce::var>{ 0, 0, 0 } } });
        r = saveService->modelingCommand("loft", req("create", {}, p)); const auto lid = r["id"].toString();
        check((bool) r["ok"], "F: Loft with per-section parameters is created for saving", r["error"].toString());
        const auto volumeBefore = volume(*saveService, lid);
        const auto file = folder.getChildFile("loft.djo"); file.deleteFile();
        check(saveService->save(file, err) && file.existsAsFile() && file.getSize() > 0, "F: native document saves to disk", err);
        auto reopened = std::make_shared<CadCommandService>();
        check(reopened->load(file, err), "F: a fresh document loads the saved file from disk", err);
        const auto* f = feature(*reopened, lid);
        check(f != nullptr && f->type == "loft", "F: the Loft feature survives save/reopen");
        check(f != nullptr && sectionIds(*reopened, lid) == sa({ q0, q1, q2 }) && reopened->document().findSketch(q0) != nullptr && reopened->document().findSketch(q2) != nullptr, "F: ordered section references resolve to the reopened source sketches");
        check(f != nullptr && (int) f->modeling["offsets"][1] == 1 && f->modeling["offsets"].size() == 3 && (bool) f->modeling["ruled"], "F: parameters are preserved");
        check(valid(*reopened, lid) && nearRel(volume(*reopened, lid), volumeBefore), "F: geometry is restored valid with the same volume", juce::String(volume(*reopened, lid)) + " vs " + juce::String(volumeBefore));
        r = reopened->modelingCommand("loft", req("update", lid, obj({ { "sections", strings({ q0, q2 }) }, { "ruled", true }, { "offsets", juce::Array<juce::var>{ 0, 0 } }, { "reverseSections", juce::Array<juce::var>{ false, false } }, { "seamAngles", juce::Array<juce::var>{ 0, 0 } } })));
        check((bool) r["ok"] && sectionIds(*reopened, lid).size() == 2 && valid(*reopened, lid), "F: the reopened Loft remains editable", r["error"].toString());
        check(reopened->undo(err) && sectionIds(*reopened, lid).size() == 3, "F: undo works in the reopened document after an edit", err);
    }

    // ---- G. Failure and edge cases ----------------------------------------------------------------------------------------------------------------------
    {
        auto g = std::make_shared<CadCommandService>(); juce::String err;
        const auto a = circle(*g, 0, 2), b = circle(*g, 10, 3), c = circle(*g, 20, 4);
        r = g->modelingCommand("loft", req("create", {}, loftParams({ a, b, c }))); const auto lid = r["id"].toString();
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a }))), "G: a single section", "invalid_arguments");
        rejected(g->modelingCommand("loft", req("create", {}, obj({ { "sections", juce::Array<juce::var>() }, { "ruled", true } }))), "G: an empty section list");
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a, b, a }))), "G: a duplicate section reference", "invalid_arguments");
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a, "missing_sketch" }))), "G: a missing sketch reference");
        juce::String open, ent; g->createSketch("XY", 30, open, err); g->addSketchLine(open, 0, 0, 5, 0, ent, err); g->addSketchLine(open, 5, 0, 5, 5, ent, err);
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a, open }))), "G: an open profile section");
        juce::String empty; g->createSketch("XY", 40, empty, err);
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a, empty }))), "G: an empty sketch section");
        const auto coplanar = circle(*g, 0, 3);
        const auto before = state(*g); const auto revision = g->document().revision();
        const auto untouched = [&](const juce::String& what) { check(state(*g) == before && g->document().revision() == revision, what + " leaves the document untouched"); };
        rejected(g->modelingCommand("loft", req("create", {}, loftParams({ a, coplanar }))), "G: coplanar, concentric sections (degenerate)");
        rejected(g->modelingCommand("loft", req("create", {}, obj({ { "sections", strings({ a, b }) }, { "ruled", true }, { "alignment", "bogus" } }))), "G: an unknown alignment mode");
        rejected(g->modelingCommand("loft", req("update", lid, loftParams({ a, "missing_sketch", c }))), "G: updating to a missing sketch");
        rejected(g->modelingCommand("loft", req("update", "no_such_loft", loftParams({ a, b }))), "G: updating a nonexistent Loft", "not_found");
        untouched("G: every rejected request");
        const bool removed = g->remove(a, err);
        check(!removed && feature(*g, lid) != nullptr && valid(*g, lid), "G: deleting a source sketch that a Loft depends on is refused and the Loft survives", err);
    }

    auto* out = new juce::DynamicObject();
    out->setProperty("ok", failed == 0); out->setProperty("passed", rows.size() - failed); out->setProperty("failed", failed); out->setProperty("checks", rows);
    report = out; return failed == 0;
}
}
