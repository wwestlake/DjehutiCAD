#include "CadDocument.h"
#include "CadText.h"
#include "CadManufacturing.h"
#include "CadSelection.h"
#include "CadWorkspacePanel.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>

// Focused checks for parametric lettering (--cad-text-check): standalone, raised, engraved and inlaid text, editing,
// save/load, undo/redo, export and the Manufacturing Layout parts.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return o;
}
double volume(const TopoDS_Shape& shape) { GProp_GProps p; BRepGProp::VolumeProperties(shape, p); return p.Mass(); }
double volume(const CadCommandService& s, const juce::String& id) { const auto* f = s.document().find(id); return f == nullptr || f->shape.IsNull() ? -1.0 : volume(f->shape); }
int solids(const CadCommandService& s, const juce::String& id)
{
    int n = 0; if (const auto* f = s.document().find(id)) for (TopExp_Explorer ex(f->shape, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}
bool valid(const CadCommandService& s, const juce::String& id) { const auto* f = s.document().find(id); return f != nullptr && !f->shape.IsNull() && BRepCheck_Analyzer(f->shape, true).IsValid(); }
bool closeTo(double a, double b, double relative) { return std::isfinite(a) && std::abs(a - b) <= relative * std::max(1.0, std::abs(b)); }
// Top-down shaded rendering of some features' meshes, for visual inspection (build/cad-text-check-*.png).
void renderTop(const CadCommandService& s, const std::vector<std::pair<juce::String, juce::Colour>>& parts, const juce::File& file, double pixelsPerMm)
{
    const auto view = s.snapshot();
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9, z0 = 1e9, z1 = -1e9;
    struct Tri { float x[3], y[3], z[3]; float nz; juce::Colour colour; };
    std::vector<Tri> triangles;
    for (const auto& mesh : view->meshes)
        for (const auto& part : parts)
            if (mesh.featureId == part.first)
                for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
                {
                    Tri t; t.colour = part.second; t.nz = 0;
                    for (int k = 0; k < 3; ++k)
                    {
                        const auto* v = &mesh.vertices[(size_t) mesh.indices[i + (size_t) k] * 6];
                        t.x[k] = v[0]; t.y[k] = v[1]; t.z[k] = v[2]; t.nz += v[5] / 3.0f;
                        x0 = std::min(x0, (double) v[0]); x1 = std::max(x1, (double) v[0]); y0 = std::min(y0, (double) v[1]); y1 = std::max(y1, (double) v[1]); z0 = std::min(z0, (double) v[2]); z1 = std::max(z1, (double) v[2]);
                    }
                    triangles.push_back(t);
                }
    if (triangles.empty()) return;
    std::sort(triangles.begin(), triangles.end(), [](const Tri& a, const Tri& b) { return a.z[0] + a.z[1] + a.z[2] < b.z[0] + b.z[1] + b.z[2]; });
    const int w = (int) ((x1 - x0) * pixelsPerMm) + 20, h = (int) ((y1 - y0) * pixelsPerMm) + 20;
    juce::Image image(juce::Image::RGB, w, h, true); juce::Graphics g(image); g.fillAll(juce::Colour(0xff1b2229));
    for (const auto& t : triangles)
    {
        juce::Path p; const auto map = [&](int k) { return juce::Point<float>(10.0f + (float) ((t.x[k] - x0) * pixelsPerMm), (float) h - 10.0f - (float) ((t.y[k] - y0) * pixelsPerMm)); };
        p.startNewSubPath(map(0)); p.lineTo(map(1)); p.lineTo(map(2)); p.closeSubPath();
        const float height = z1 > z0 ? (float) (((t.z[0] + t.z[1] + t.z[2]) / 3.0 - z0) / (z1 - z0)) : 1.0f;
        g.setColour(t.colour.withMultipliedBrightness(0.35f + 0.65f * height * (t.nz > 0.5f ? 1.0f : 0.8f)));
        g.fillPath(p); g.strokePath(p, juce::PathStrokeType(0.4f));
    }
    juce::PNGImageFormat png; file.deleteFile(); juce::FileOutputStream out(file);
    if (out.openedOk()) png.writeImageToStream(image, out);
}
}

// part 0: geometry, editing, undo, export and layout checks (safe off the message thread); part 1: the interactive tool through the workspace panel.
bool runCadTextCheck(juce::var& report, int part)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto started = juce::Time::getMillisecondCounter();
    const auto progress = juce::File::getCurrentWorkingDirectory().getChildFile(part == 0 ? "build/cad-text-check.progress.log" : "build/cad-text-check-ui.progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String((juce::Time::getMillisecondCounter() - started) / 1000.0, 1) + " s " + juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };
    const auto finish = [&] { report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", rows } }); return failed == 0; };

    if (part != 1)
    {
        CadCommandService svc; juce::String e;
        const auto text = [&](const juce::String& action, const juce::String& id, juce::var parameters)
        {
            return svc.modelingCommand("text", obj({ { "action", action }, { "id", id }, { "parameters", parameters } }));
        };
        const auto topFace = [&](const juce::String& feature)
        {
            std::vector<CadFaceInfo> faces; juce::String error; juce::String token;
            if (svc.document().listFaces(feature, faces, error)) { double best = -1e9; for (const auto& f : faces) if (f.planar && f.token.isNotEmpty() && f.normal.Z() > 0.99 && f.centre.Z() > best) { best = f.centre.Z(); token = f.token; } }
            return token;
        };

        // ---- Letter geometry: holes are kept ----
        {
            const auto faceCount = [&](const juce::String& s, int& wires)
            {
                auto p = text::defaults(); p.getDynamicObject()->setProperty("text", s); text::LetterFaces l; juce::String err; wires = 0;
                if (!text::buildLetterFaces(p, l, err)) return -1;
                for (const auto& f : l.faces) for (TopExp_Explorer ex(f, TopAbs_WIRE); ex.More(); ex.Next()) ++wires;
                return (int) l.faces.size();
            };
            int w = 0;
            check(faceCount("O", w) == 1 && w == 2, "O is one face with a hole", "wires " + juce::String(w));
            check(faceCount("B", w) == 1 && w == 3, "B is one face with two holes", "wires " + juce::String(w));
            check(faceCount("ADPR", w) == 4 && w == 8, "A, D, P and R each keep their hole", "wires " + juce::String(w));
            check(faceCount("i", w) == 2, "i has a separate dot", juce::String(w));
            const int multi = faceCount("AB\nCD  E", w); check(multi == 5, "multiline text with spaces gives one face per letter", juce::String(multi));
            for (const auto* font : { "sans", "condensed", "monospaced", "stencil" })
            {
                auto p = text::defaults(); p.getDynamicObject()->setProperty("font", font); p.getDynamicObject()->setProperty("text", "Hello, World 0123456789 !?-"); text::LetterFaces l; juce::String err;
                bool all = text::buildLetterFaces(p, l, err) && l.area > 0;
                if (!all) for (auto c : juce::String("Hello, World 0123456789 !?-")) { if (c == ' ') continue; auto q = p; q.getDynamicObject()->setProperty("text", juce::String::charToString(c)); text::LetterFaces one; juce::String e1; if (!text::buildLetterFaces(q, one, e1)) err += " [" + juce::String::charToString(c) + ": " + e1 + "]"; }
                check(all, juce::String(font) + " font converts upper and lower case, digits and punctuation", err);
            }
        }

        // ---- 1. Standalone extruded text ----
        juce::String boxId; check(svc.createBox(60, 30, 10, boxId, e), "test body: 60 x 30 x 10 mm box", e);
        const double boxVolume = volume(svc, boxId);
        text::LetterFaces reference; { auto p = text::defaults(); p.getDynamicObject()->setProperty("text", "DjehutiCAD"); juce::String err; text::buildLetterFaces(p, reference, err); }
        auto r = text(juce::String("create"), {}, obj({ { "text", "DjehutiCAD" }, { "heightMm", 10.0 }, { "depthMm", 2.0 }, { "operation", "extrude" } }));
        const juce::String solidId = r["id"].toString();
        check((bool) r["ok"] && valid(svc, solidId) && solids(svc, solidId) == 12, "standalone extruded text is valid, one solid per letter part (j and i have dots)", r["error"].toString() + " solids " + juce::String(solids(svc, solidId)));
        check(closeTo(volume(svc, solidId), reference.area * 2.0, 1e-6), "extruded volume = letter area x thickness", juce::String(volume(svc, solidId)) + " vs " + juce::String(reference.area * 2.0));

        // ---- 2. Embossing onto a planar face ----
        const auto face = topFace(boxId);
        const auto reference_ = obj({ { "type", "face" }, { "feature", boxId }, { "face", face } });
        r = text("create", {}, obj({ { "text", "ABC" }, { "heightMm", 8.0 }, { "depthMm", 1.0 }, { "operation", "emboss" }, { "target", boxId }, { "reference", reference_ }, { "align", "center" } }));
        const juce::String embossId = r["id"].toString();
        text::LetterFaces abc; { auto p = text::defaults(); p.getDynamicObject()->setProperty("text", "ABC"); p.getDynamicObject()->setProperty("heightMm", 8.0); juce::String err; text::buildLetterFaces(p, abc, err); }
        check((bool) r["ok"] && valid(svc, embossId) && solids(svc, embossId) == 1, "embossed text fuses into one valid solid", r["error"].toString());
        check(closeTo(volume(svc, embossId), boxVolume + abc.area * 1.0, 1e-5), "raised volume = body + letter area x height", juce::String(volume(svc, embossId)) + " vs " + juce::String(boxVolume + abc.area));
        {
            const auto* f = svc.document().find(embossId); if (f == nullptr) { check(false, "embossed feature exists"); return finish(); } Bnd_Box box; double x0, y0, z0, x1, y1, z1; BRepBndLib::Add(f->shape, box); box.Get(x0, y0, z0, x1, y1, z1);
            check(closeTo(z1, 11.0, 1e-6), "the lettering stands 1 mm proud of the face", "top z " + juce::String(z1));
            const auto* src = svc.document().find(boxId); check(src != nullptr && !src->visible, "the source body is consumed (hidden) by the operation");
        }

        // ---- 3. Engraving ----
        juce::String box2; svc.createBox(60, 30, 10, box2, e); const auto face2 = topFace(box2);
        r = text("create", {}, obj({ { "text", "ABC" }, { "heightMm", 8.0 }, { "depthMm", 1.5 }, { "operation", "engrave" }, { "target", box2 }, { "reference", obj({ { "type", "face" }, { "feature", box2 }, { "face", face2 } }) }, { "align", "center" } }));
        const juce::String engraveId = r["id"].toString();
        check((bool) r["ok"] && valid(svc, engraveId), "engraved text cuts a valid solid", r["error"].toString());
        check(closeTo(volume(svc, engraveId), 60.0 * 30.0 * 10.0 - abc.area * 1.5, 1e-5), "engraved volume = body - letter area x depth", juce::String(volume(svc, engraveId)));

        // ---- 4. Recessed lettering with a separate inlay solid ----
        juce::String box3; svc.createBox(60, 30, 10, box3, e); const auto face3 = topFace(box3);
        r = text("create", {}, obj({ { "text", "ABC" }, { "heightMm", 8.0 }, { "depthMm", 1.5 }, { "clearanceMm", 0.15 }, { "operation", "inlay" }, { "target", box3 }, { "reference", obj({ { "type", "face" }, { "feature", box3 }, { "face", face3 } }) }, { "align", "center" } }));
        const juce::String recessId = r["id"].toString(), inlayId = r["inlayId"].toString();
        check((bool) r["ok"] && inlayId.isNotEmpty() && valid(svc, recessId) && valid(svc, inlayId), "inlay creates a valid recess and a valid companion lettering solid", r["error"].toString());
        const double inlayVolume = volume(svc, inlayId);
        check(closeTo(volume(svc, recessId), 60.0 * 30.0 * 10.0 - abc.area * 1.5, 1e-5), "the recess is exactly the letter shape", juce::String(volume(svc, recessId)));
        check(inlayVolume > 0 && inlayVolume < abc.area * 1.5 && inlayVolume > abc.area * 1.5 * 0.4, "the inlay letters are smaller than the recess by the clearance", juce::String(inlayVolume) + " vs " + juce::String(abc.area * 1.5));
        {
            const auto* f = svc.document().find(inlayId); if (f == nullptr) { check(false, "inlay feature exists"); return finish(); } Bnd_Box box; double x0, y0, z0, x1, y1, z1; BRepBndLib::Add(f->shape, box); box.Get(x0, y0, z0, x1, y1, z1);
            check(closeTo(z1, 10.0, 1e-6) && closeTo(z0, 8.5, 1e-6), "the inlay sits flush with the face and fills the recess depth", "z " + juce::String(z0) + ".." + juce::String(z1));
            check(f->type == "text" && svc.document().find(inlayId)->id != recessId, "the inlay is its own feature so it can have its own material or colour");
        }

        // ---- Inlay is one logical operation: create, edit, delete, undo and redo each take one step ----
        {
            const size_t count = svc.document().features().size();
            const double recessBefore = volume(svc, recessId), inlayBefore = volume(svc, inlayId);
            check(svc.undo(e) && svc.document().find(recessId) == nullptr && svc.document().find(inlayId) == nullptr && svc.document().features().size() == count - 2 && svc.document().find(box3) != nullptr && svc.document().find(box3)->visible,
                  "one Undo removes the whole inlay (recess and lettering) and restores the body", e + " features " + juce::String((int) svc.document().features().size()));
            check(svc.redo(e) && svc.document().find(recessId) != nullptr && svc.document().find(inlayId) != nullptr && svc.document().find(inlayId)->modeling["inlayOf"].toString() == recessId
                  && closeTo(volume(svc, recessId), recessBefore, 1e-9) && closeTo(volume(svc, inlayId), inlayBefore, 1e-9), "one Redo restores both, still related to each other", e);
            r = text("update", recessId, obj({ { "depthMm", 1.0 } }));
            const double editedRecess = volume(svc, recessId), editedInlay = volume(svc, inlayId);
            check((bool) r["ok"] && !closeTo(editedRecess, recessBefore, 1e-6) && !closeTo(editedInlay, inlayBefore, 1e-6), "editing an inlay changes both solids", r["error"].toString());
            check(svc.undo(e) && closeTo(volume(svc, recessId), recessBefore, 1e-9) && closeTo(volume(svc, inlayId), inlayBefore, 1e-9), "one Undo reverts an inlay edit of both solids", e);
            check(svc.redo(e) && closeTo(volume(svc, recessId), editedRecess, 1e-9) && closeTo(volume(svc, inlayId), editedInlay, 1e-9), "one Redo reapplies it", e);
            r = text("update", recessId, obj({ { "depthMm", 1.5 } }));
            r = text("delete", recessId, obj({}));
            check((bool) r["ok"] && svc.document().find(recessId) == nullptr && svc.document().find(inlayId) == nullptr, "deleting the recess deletes its lettering solid", r["error"].toString());
            check(svc.undo(e) && svc.document().find(recessId) != nullptr && svc.document().find(inlayId) != nullptr && svc.document().find(inlayId)->modeling["inlayOf"].toString() == recessId, "one Undo restores the deleted inlay pair", e);
            check(valid(svc, recessId) && valid(svc, inlayId) && closeTo(volume(svc, recessId), recessBefore, 1e-9), "the restored pair is valid and unchanged");
            int companions = 0; for (const auto& f : svc.document().features()) if (f.type == "text" && f.modeling["inlayOf"].toString() == recessId) ++companions;
            check(companions == 1, "exactly one lettering solid belongs to the recess", juce::String(companions));
            // Changing the operation away from inlay removes the lettering solid in the same step; changing back makes it again.
            r = text("update", recessId, obj({ { "operation", "engrave" } }));
            check((bool) r["ok"] && svc.document().find(inlayId) == nullptr, "switching an inlay to engraving removes the lettering solid", r["error"].toString());
            check(svc.undo(e) && svc.document().find(inlayId) != nullptr, "one Undo brings the inlay back", e);
        }

        // ---- 5/6. Editing: text, font, size, spacing, depth ----
        auto before = volume(svc, inlayId);
        r = text("update", recessId, obj({ { "text", "ABCD" } }));
        check((bool) r["ok"] && volume(svc, inlayId) > before, "editing the text regenerates the recess and the inlay", r["error"].toString());
        before = volume(svc, recessId);
        r = text("update", recessId, obj({ { "font", "condensed" } })); check((bool) r["ok"] && volume(svc, recessId) != before, "changing the font regenerates the geometry", r["error"].toString());
        r = text("update", recessId, obj({ { "font", "monospaced" } })); check((bool) r["ok"] && valid(svc, recessId), "monospaced font", r["error"].toString());
        r = text("update", recessId, obj({ { "font", "stencil" } })); check((bool) r["ok"] && valid(svc, recessId) && valid(svc, inlayId), "stencil font", r["error"].toString());
        r = text("update", recessId, obj({ { "font", "sans" }, { "heightMm", 6.0 } })); const double smaller = volume(svc, recessId);
        check((bool) r["ok"] && smaller > before, "a smaller height removes less material", r["error"].toString());
        r = text("update", recessId, obj({ { "spacingPercent", 30.0 } })); check((bool) r["ok"] && valid(svc, recessId), "character spacing", r["error"].toString());
        r = text("update", recessId, obj({ { "depthMm", 2.5 } })); check((bool) r["ok"] && volume(svc, recessId) < smaller, "a greater depth removes more material", r["error"].toString());
        r = text("update", recessId, obj({ { "uMm", 3.0 }, { "vMm", 1.0 }, { "rotationDegrees", 10.0 } })); check((bool) r["ok"] && valid(svc, recessId), "position and rotation", r["error"].toString());

        // ---- 7. Save, reopen, undo, redo ----
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile("build/cad-text-check.djo"); file.deleteFile();
            const double v1 = volume(svc, recessId), v2 = volume(svc, inlayId);
            check(svc.save(file, e), "document with lettering saves", e);
            CadCommandService reopened; check(reopened.load(file, e), "document with lettering reopens", e);
            check(closeTo(volume(reopened, recessId), v1, 1e-9) && closeTo(volume(reopened, inlayId), v2, 1e-9) && reopened.document().find(recessId)->modeling["text"].toString() == "ABCD", "reopened lettering is identical and still editable", juce::String(volume(reopened, recessId)));
            const auto edited = reopened.modelingCommand("text", obj({ { "action", "update" }, { "id", recessId }, { "parameters", obj({ { "text", "XYZ" }, { "operation", "inlay" } }) } }));
            check((bool) edited["ok"] && valid(reopened, recessId), "lettering can be edited after reopening", edited["error"].toString());
        }
        {
            const double v = volume(svc, recessId);
            check(svc.undo(e) && volume(svc, recessId) != v, "undo reverts the last lettering edit", e);
            check(svc.redo(e) && closeTo(volume(svc, recessId), v, 1e-9), "redo restores it", e);
        }

        // ---- 8. Export and Manufacturing Layout ----
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile("build/cad-text-check.3mf"); file.deleteFile();
            CadExportSettings s; s.format = CadExportFormat::threeMF; s.partIds = juce::StringArray { recessId, inlayId, solidId }; s.output = file; s.overwrite = true;
            CadExportPlan plan; const bool planned = svc.planExport(s, plan, e);
            const auto result = planned ? CadCommandService::runExport(plan) : CadExportResult();
            check(planned && result.ok && file.existsAsFile() && result.parts.size() == 3, "3MF export carries the recess body, the separate inlay and the standalone text", e + result.error);
            s.format = CadExportFormat::stl; s.output = juce::File::getCurrentWorkingDirectory().getChildFile("build/cad-text-check.stl"); CadExportPlan stlPlan;
            const auto stl = svc.planExport(s, stlPlan, e) ? CadCommandService::runExport(stlPlan) : CadExportResult();
            check(stl.ok, "STL export of the lettering parts", stl.error);
            s.format = CadExportFormat::step; s.output = juce::File::getCurrentWorkingDirectory().getChildFile("build/cad-text-check.step"); CadExportPlan stepPlan;
            const auto step = svc.planExport(s, stepPlan, e) ? CadCommandService::runExport(stepPlan) : CadExportResult();
            check(step.ok, "STEP export of the lettering parts", step.error);
            mfg::Geometry geometry; const bool extracted = mfg::extractParts(svc.document(), geometry, e);
            check(extracted && geometry.count(recessId) == 1 && geometry.count(inlayId) == 1 && geometry.count(solidId) == 1, "Manufacturing Layout extracts the recess body, the inlay and the standalone text as separate parts", e + " parts " + juce::String((int) geometry.size()));
            if (extracted && geometry.count(inlayId) == 1)
            {
                const auto catalog = mfg::PrinterCatalog(); const auto* p2s = catalog.find("bambu-p2s");
                if (p2s != nullptr) { auto layout = mfg::createFromParts(geometry, *p2s); check(layout.items.size() >= 3 && layout.parts.size() >= 3, "a layout is built from the lettering parts", juce::String((int) layout.items.size())); }
            }
        }

        // ---- Errors are reported, and the document is left unchanged ----
        {
            const auto revision = svc.document().revision();
            r = text("create", {}, obj({ { "text", "   " } })); check(!(bool) r["ok"] && r["error"].toString().isNotEmpty() && svc.document().revision() == revision, "blank text is refused with a message", r["error"].toString());
            r = text("create", {}, obj({ { "text", juce::String::fromUTF8("\xe6\xbc\xa2") } }));
            check(!(bool) r["ok"] && r["error"].toString().isNotEmpty() && svc.document().revision() == revision, "an unsupported character is reported by name", r["error"].toString());
            juce::String box4; svc.createBox(20, 10, 5, box4, e); const auto face4 = topFace(box4); const auto revision2 = svc.document().revision();
            r = text("create", {}, obj({ { "text", "TOO WIDE FOR THIS FACE" }, { "heightMm", 8.0 }, { "operation", "emboss" }, { "target", box4 }, { "reference", obj({ { "type", "face" }, { "feature", box4 }, { "face", face4 } }) } }));
            check(!(bool) r["ok"] && r["error"].toString().contains("face") && svc.document().revision() == revision2, "raised text that overhangs its face is refused with a message", r["error"].toString());
            r = text("create", {}, obj({ { "text", "ab" }, { "heightMm", 3.0 }, { "clearanceMm", 1.4 }, { "depthMm", 1.0 }, { "operation", "inlay" }, { "target", box4 }, { "reference", obj({ { "type", "face" }, { "feature", box4 }, { "face", face4 } }) } }));
            check(!(bool) r["ok"] && r["error"].toString().isNotEmpty(), "a clearance larger than the strokes is refused", r["error"].toString());
        }

        // ---- Small lettering ----
        juce::String smallId;
        {
            r = text("create", {}, obj({ { "text", "KWEST KARZ 01" }, { "heightMm", 2.0 }, { "depthMm", 0.4 }, { "operation", "extrude" }, { "font", "condensed" } }));
            smallId = r["id"].toString();
            check((bool) r["ok"] && valid(svc, r["id"].toString()), "2 mm lettering at 0.4 mm thickness is valid", r["error"].toString());
        }
        {
            const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile("build");
            renderTop(svc, { { embossId, juce::Colour(0xff9aa7b3) } }, dir.getChildFile("cad-text-check-emboss.png"), 12);
            renderTop(svc, { { engraveId, juce::Colour(0xff9aa7b3) } }, dir.getChildFile("cad-text-check-engrave.png"), 12);
            renderTop(svc, { { recessId, juce::Colour(0xff9aa7b3) }, { inlayId, juce::Colour(0xffe0a52f) } }, dir.getChildFile("cad-text-check-inlay.png"), 12);
            renderTop(svc, { { smallId, juce::Colour(0xff9aa7b3) } }, dir.getChildFile("cad-text-check-small.png"), 40);
        }
    }

    if (part != 0)
    {
        // ---- The interactive Text tool, driven through the workspace panel's own automation (toolbar, menu, face pick, form, Preview, Apply, Cancel) ----
        {
            auto service = std::make_shared<CadCommandService>(); juce::String body, body2, body3, err;
            service->createBox(60, 30, 10, body, err); service->createBox(60, 30, 10, body2, err); service->createBox(60, 30, 10, body3, err);
            auto panel = std::make_shared<CadWorkspacePanel>(service); panel->setSize(1400, 900);
            auto selection = std::make_shared<CadSelection>(); panel->setSelection(selection);
            const auto ui = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> fields) { return panel->automation(obj(fields)); };
            const auto set = [&](const char* field, const juce::var& value) { const auto reply = ui({ { "action", "set" }, { "field", field }, { "value", value } }); if (!(bool) reply["ok"]) check(false, juce::String("set ") + field, juce::JSON::toString(reply, false)); return (bool) reply["ok"]; };
            const auto click = [&](const char* button) { return ui({ { "action", "click" }, { "button", button } }); };
            const auto topIndex = [&](const juce::String& feature) { std::vector<CadFaceInfo> faces; juce::String x; int top = -1; if (service->document().listFaces(feature, faces, x)) for (int i = 0; i < (int) faces.size(); ++i) if (faces[(size_t) i].normal.Z() > 0.9) top = i; return top; };
            const auto textFeatures = [&](const juce::String& operation) { std::vector<const CadFeature*> found; for (const auto& f : service->document().features()) if (f.type == "text" && f.modeling["operation"].toString() == operation) found.push_back(&f); return found; };

            auto reply = ui({ { "action", "state" } });
            bool listed = false; if (const auto* commands = reply["state"]["modifyToolbar"]["controls"].getArray()) for (const auto& c : *commands) if (c["command"].toString() == "text") listed = true;
            check(listed, "the Modify toolbar lists the Text tool");
            reply = ui({ { "action", "toolbar" }, { "field", "modify" }, { "command", "text" } });
            check((bool) reply["ok"] && reply["state"]["task"].toString().containsIgnoreCase("text"), "Text opens from the toolbar", juce::JSON::toString(reply["state"]["task"], false));
            check((bool) click("cancel")["ok"], "Cancel closes the Text task");
            panel->workspaceMenu.invoke(175);
            reply = ui({ { "action", "state" } });
            check(reply["state"]["task"].toString().containsIgnoreCase("text") && (bool) reply["state"]["canCancel"], "Text opens from the Create menu", reply["state"]["task"].toString());
            check((bool) click("cancel")["ok"] && service->document().features().size() == 3, "Cancel leaves the document unchanged");

        // Raised text on a picked face, with every parameter set through the form.
            ui({ { "action", "select" }, { "id", body } });
            reply = ui({ { "action", "command" }, { "command", "text" } });
            check((bool) reply["ok"], "Text opens with a body selected", juce::JSON::toString(reply, false));
        const int top = topIndex(body);
            selection->setSelected(CadPick { body, body, top, -1 });   // the face pick
        const bool fields = set("advTextContent", "UI TEST") && set("advTextFont", "Condensed") && set("adv_heightMm", 6) && set("adv_spacingPercent", 10) && set("advTextAlign", "Center") && set("advTextOperation", "Raised / embossed")
                                && set("adv_depthMm", 1) && set("adv_uMm", 2) && set("adv_vMm", 1) && set("adv_rotationDegrees", 5);
            check(fields, "text, font, height, spacing, alignment, operation, depth, position and rotation can all be entered");
        reply = click("modelingPreview");
            check((bool) reply["ok"] && (bool) reply["state"]["modelingPreview"] && service->document().features().size() == 3, "Preview shows the lettering without changing the document", juce::JSON::toString(reply["error"], false) + reply["state"]["message"].toString());
            reply = click("apply");
        const auto raised = textFeatures("emboss");
            check((bool) reply["ok"] && raised.size() == 1 && raised[0]->modeling["text"].toString() == "UI TEST" && raised[0]->modeling["font"].toString() == "condensed" && closeTo((double) raised[0]->modeling["heightMm"], 6, 1e-9)
                      && raised[0]->modeling["align"].toString() == "center" && closeTo((double) raised[0]->modeling["rotationDegrees"], 5, 1e-9) && raised[0]->modeling["reference"]["type"].toString() == "face" && raised[0]->modeling["target"].toString() == body,
                  "Apply creates the raised text from the form and the picked face", juce::JSON::toString(reply, false).substring(0, 300));
            const auto raisedId = raised.empty() ? juce::String() : raised[0]->id;
            check(valid(*service, raisedId) && volume(*service, raisedId) > 60.0 * 30.0 * 10.0, "the raised text is real geometry added to the body");

        // Selecting the result and editing it.
            ui({ { "action", "select" }, { "id", raisedId } });
            ui({ { "action", "command" }, { "command", "text" } });
            const auto before = service->document().features().size();
            const bool edited = set("advTextContent", "EDITED") && set("adv_depthMm", 1.5) && set("advTextFont", "Monospaced");
            reply = click("apply");
            const auto* after = service->document().find(raisedId);
            check(edited && (bool) reply["ok"] && after != nullptr && after->modeling["text"].toString() == "EDITED" && closeTo((double) after->modeling["depthMm"], 1.5, 1e-9) && service->document().features().size() == before, "selecting the feature and editing it updates the same feature", juce::JSON::toString(reply, false).substring(0, 300));

        // Standalone extrusion.
            selection->setSelected(CadPick {}); ui({ { "action", "select" }, { "id", "" } });
            ui({ { "action", "command" }, { "command", "text" } });
            const bool standalone = set("advTextContent", "FREE") && set("advTextOperation", "Extruded text (new solid)") && set("adv_depthMm", 3);
            reply = click("apply");
            const auto extruded = textFeatures("extrude");
            check(standalone && (bool) reply["ok"] && extruded.size() == 1 && valid(*service, extruded[0]->id), "standalone extruded text from the form", juce::JSON::toString(reply, false).substring(0, 300));

            // Engraving on a second body.
            selection->setSelected(CadPick {}); ui({ { "action", "select" }, { "id", body2 } });
            ui({ { "action", "command" }, { "command", "text" } }); selection->setSelected(CadPick { body2, body2, topIndex(body2), -1 });
            const bool engraveFields = set("advTextContent", "ENGRAVE") && set("advTextOperation", "Engraved") && set("adv_depthMm", 1) && set("adv_heightMm", 7);
            reply = click("apply");
            const auto engraved = textFeatures("engrave");
            check(engraveFields && (bool) reply["ok"] && engraved.size() == 1 && volume(*service, engraved[0]->id) < 60.0 * 30.0 * 10.0, "engraving from the form removes material", juce::JSON::toString(reply, false).substring(0, 300));

        // Inlay on a third body: one Apply creates the pair, one Undo removes it.
            selection->setSelected(CadPick {}); ui({ { "action", "select" }, { "id", body3 } });
            ui({ { "action", "command" }, { "command", "text" } }); selection->setSelected(CadPick { body3, body3, topIndex(body3), -1 });
            const bool inlayFields = set("advTextContent", "INLAY") && set("advTextOperation", "Recessed with inlay solid") && set("adv_depthMm", 1) && set("adv_heightMm", 7) && set("adv_clearanceMm", 0.1);
            const size_t featuresBefore = service->document().features().size();
            reply = click("apply");
            const auto recesses = textFeatures("inlay"), inlays = textFeatures("inlay_body");
            check(inlayFields && (bool) reply["ok"] && recesses.size() == 1 && inlays.size() == 1 && service->document().features().size() == featuresBefore + 2, "inlay from the form creates the recess and the separate lettering solid", juce::JSON::toString(reply, false).substring(0, 300));
            const auto recessUiId = recesses.empty() ? juce::String() : recesses[0]->id;
            juce::String undoError;
            check(service->undo(undoError) && textFeatures("inlay").empty() && textFeatures("inlay_body").empty() && service->document().features().size() == featuresBefore, "a single Undo removes the inlay pair created by the tool", undoError);
            check(service->redo(undoError) && textFeatures("inlay").size() == 1 && textFeatures("inlay_body").size() == 1, "a single Redo restores it", undoError);

        // Errors are reported and nothing changes.
            selection->setSelected(CadPick {}); ui({ { "action", "select" }, { "id", body } }); ui({ { "action", "command" }, { "command", "text" } });
            set("advTextContent", "THIS TEXT IS FAR TOO LARGE TO FIT ON THIS FACE"); set("advTextOperation", "Raised / embossed"); set("adv_heightMm", 12);
            const auto revision = service->document().revision();
            reply = click("apply");
            const auto message = reply["state"]["message"].toString() + reply["error"].toString();
            check(service->document().revision() == revision && message.isNotEmpty(), "text that does not fit its face is refused with a message and changes nothing", message);
            set("advTextContent", "   ");
            reply = click("apply");
            check(service->document().revision() == revision, "blank text cannot be applied", reply["state"]["message"].toString() + reply["error"].toString());
            click("cancel");

        // Save, close, reopen, edit again.
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile("build/cad-text-ui.djo"); file.deleteFile();
            juce::String saveError; check(service->save(file, saveError), "the document with lettering saves", saveError);
            auto reopened = std::make_shared<CadCommandService>(); check(reopened->load(file, saveError), "the document reopens", saveError);
            auto panel2 = std::make_shared<CadWorkspacePanel>(reopened); panel2->setSize(1400, 900);
            auto selection2 = std::make_shared<CadSelection>(); panel2->setSelection(selection2);
            panel2->automation(obj({ { "action", "select" }, { "id", recessUiId } }));
            auto again = panel2->automation(obj({ { "action", "command" }, { "command", "text" } }));
            const bool opened = (bool) again["ok"];
            panel2->automation(obj({ { "action", "set" }, { "field", "advTextContent" }, { "value", "REOPENED" } }));
            again = panel2->automation(obj({ { "action", "click" }, { "button", "apply" } }));
            const auto* reopenedFeature = reopened->document().find(recessUiId);
            check(opened && (bool) again["ok"] && reopenedFeature != nullptr && reopenedFeature->modeling["text"].toString() == "REOPENED", "after reopening, the lettering opens in the Text tool and can be edited again", juce::JSON::toString(again, false).substring(0, 300));
        }

    }
    return finish();
}
}
