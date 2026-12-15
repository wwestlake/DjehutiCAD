#include "CadDocument.h"
#include "CadExport.h"
#include "CadExportDialog.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <IMeshTools_Parameters.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>

#include <algorithm>
#include <cmath>

// Focused checks for controlled mesh generation (--cad-mesh-check): quality levels, triangle reporting, accuracy, regeneration,
// export with the chosen settings, and that the parametric model is never touched. Writes build/cad-mesh-check-*.png renderings.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return o;
}

// Wireframe of the triangulation of a shape meshed at `quality`, drawn in a simple oblique projection into `area` of `g`.
int drawMesh(juce::Graphics& g, juce::Rectangle<float> area, const TopoDS_Shape& original, const CadMeshQuality& quality, const juce::String& caption, juce::Colour colour)
{
    BRepBuilderAPI_Copy copy(original, true, false); const auto shape = copy.Shape();
    BRepTools::Clean(shape);
    IMeshTools_Parameters parameters; parameters.Deflection = quality.chordalMm; parameters.Angle = juce::degreesToRadians(quality.angularDeg); parameters.Relative = quality.relative; parameters.InParallel = false;
    BRepMesh_IncrementalMesh mesher(shape, parameters);
    Bnd_Box box; BRepBndLib::AddOptimal(shape, box, false, false); double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1);
    const float scale = (float) std::min(area.getWidth() / ((x1 - x0) + 0.5 * (y1 - y0)), area.getHeight() * 0.82f / ((z1 - z0) + 0.5 * (y1 - y0))) * 0.9f;
    const auto project = [&](const gp_Pnt& p) { return juce::Point<float>(area.getX() + 10.0f + (float) ((p.X() - x0) + 0.5 * (p.Y() - y0)) * scale, area.getBottom() - 12.0f - (float) ((p.Z() - z0) + 0.5 * (p.Y() - y0)) * scale); };
    int triangles = 0;
    g.setColour(colour.withAlpha(0.9f));
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next())
    {
        TopLoc_Location location; const auto face = TopoDS::Face(ex.Current());
        const auto mesh = BRep_Tool::Triangulation(face, location); if (mesh.IsNull()) continue;
        for (int i = 1; i <= mesh->NbTriangles(); ++i)
        {
            int a, b, c; mesh->Triangle(i).Get(a, b, c); ++triangles;
            const auto pa = project(mesh->Node(a).Transformed(location.Transformation())), pb = project(mesh->Node(b).Transformed(location.Transformation())), pc = project(mesh->Node(c).Transformed(location.Transformation()));
            juce::Path p; p.startNewSubPath(pa); p.lineTo(pb); p.lineTo(pc); p.closeSubPath(); g.strokePath(p, juce::PathStrokeType(0.7f));
        }
    }
    g.setColour(juce::Colours::white); g.setFont(14.0f);
    g.drawText(caption + ": " + juce::String(triangles) + " triangles", area.removeFromTop(20).toNearestInt(), juce::Justification::centredLeft);
    return triangles;
}
}

bool runCadMeshCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build");
    const auto progress = folder.getChildFile("cad-mesh-check.progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    CadCommandService svc; juce::String e, cylinder, box;
    check(svc.createCylinder(10.0, 20.0, cylinder, e) && svc.createBox(30.0, 20.0, 10.0, box, e) && svc.setPlacement(box, 40.0, 5.0, 0.0, 0.0, 0.0, 30.0, e), "test model: a cylinder and a rotated box", e);
    const auto signature = [&] { juce::String text; for (const auto& f : svc.document().features()) text << f.id << "|" << f.type << "|" << (int) f.visible << "|" << juce::JSON::toString(f.modeling, true) << "|" << f.width << "," << f.depth << "," << f.height << "," << f.radius << ";"; return text; };
    const auto before = signature(); const auto revision = svc.document().revision();
    const auto shapeBefore = svc.document().find(cylinder)->shape;

    const auto level = [&](const juce::var& levels) { return svc.meshCommand(obj({ { "levels", levels } })); };
    const auto find = [](const juce::var& levelReport, const juce::String& id) { for (const auto& p : *levelReport["parts"].getArray()) if (p["id"].toString() == id) return p; return juce::var(); };

    // ---- Presets and densities ----
    auto r = level(juce::Array<juce::var> { "game", "low", "standard", "fine", "detail" });
    check((bool) r["ok"] && r["levels"].size() == 5, "five quality levels are measured in one call", juce::JSON::toString(r["error"], true));
    int counts[5] {}; for (int i = 0; i < 5 && i < r["levels"].size(); ++i) counts[i] = (int) r["levels"][i]["triangles"];
    check(counts[1] < counts[2] && counts[2] < counts[3] && counts[3] < counts[4], "tolerances give appropriately different densities: low < standard < fine < detail", juce::String(counts[1]) + " < " + juce::String(counts[2]) + " < " + juce::String(counts[3]) + " < " + juce::String(counts[4]));
    check(counts[0] > 0 && counts[0] < counts[3] && counts[0] * 4 < counts[4], "game resolution is far lighter than high detail from the same geometry", "game " + juce::String(counts[0]) + ", fine " + juce::String(counts[3]) + ", detail " + juce::String(counts[4]));
    check((bool) r["levels"][0]["relative"] && !(bool) r["levels"][4]["relative"] && (double) r["levels"][4]["chordal_mm"] == 0.005, "the report states each level's settings (game is relative, detail is absolute 0.005 mm)");
    check((double) r["levels"][4]["triangles_vs_first_percent"] > 100.0, "later levels report their size against the first");

    // ---- Counts add up and are consistent ----
    int sum = 0; for (const auto& p : *r["levels"][2]["parts"].getArray()) sum += (int) p["triangles"];
    check(sum == (int) r["levels"][2]["triangles"] && r["levels"][2]["parts"].size() == 2, "per-part triangle counts add up to the reported total");
    const auto again = level(juce::Array<juce::var> { "detail", "game", "standard" });
    check((bool) again["ok"] && (int) again["levels"][1]["triangles"] == counts[0] && (int) again["levels"][2]["triangles"] == counts[2] && (int) again["levels"][0]["triangles"] == counts[4],
          "regenerating in a different order gives identical counts (each level meshes from the exact geometry)");

    // ---- Accuracy: volume, scale and orientation ----
    bool accurate = true; juce::String why;
    for (int i : { 2, 3, 4 })
        for (const auto& p : *r["levels"][i]["parts"].getArray())
        {
            const double tolerance = (double) r["levels"][i]["chordal_mm"];
            if ((double) p["bounds_error_mm"] > tolerance + 1e-6) { accurate = false; why = "bounds " + juce::String((double) p["bounds_error_mm"]) + " at level " + juce::String(i); }
            if ((double) p["volume_error_percent"] > 1.0) { accurate = false; why = "volume at level " + juce::String(i); }
        }
    check(accurate, "absolute levels keep the mesh bounds within the chosen tolerance and the volume within 1%", why);
    int cylinderCounts[5] {}; for (int i = 0; i < 5 && i < r["levels"].size(); ++i) cylinderCounts[i] = (int) find(r["levels"][i], cylinder)["triangles"];
    const auto cyl = find(r["levels"][4], cylinder), cylGame = find(r["levels"][0], cylinder);
    check(std::abs((double) cyl["size_mm"][0] - 20.0) < 1e-6 && std::abs((double) cyl["size_mm"][2] - 20.0) < 1e-6, "scale: the cylinder is 20 mm across and 20 mm tall in every level (millimetres)");
    check((double) cylGame["volume_error_percent"] < 8.0 && (double) cylGame["bounds_error_mm"] < 2.0, "game resolution keeps the shape (volume within 8%, silhouette within 2 mm)", juce::JSON::toString(cylGame, true));
    const auto rotated = find(r["levels"][4], box);
    check(std::abs((double) rotated["volume_mm3"] - 6000.0) < 1e-6 && (double) rotated["bounds_error_mm"] < 1e-6, "orientation: a rotated box keeps its exact volume and its bounds (flat faces mesh exactly)", juce::JSON::toString(rotated, true));

    // ---- Relative versus absolute ----
    const auto custom = level(juce::Array<juce::var> { obj({ { "quality", "custom" }, { "chordal_mm", 0.04 }, { "angular_deg", 25.0 }, { "relative", true } }) });
    check((bool) custom["ok"] && (int) custom["levels"][0]["triangles"] == counts[0], "a custom relative level reproduces the game preset", juce::JSON::toString(custom["error"], true));
    const auto bad = level(juce::Array<juce::var> { obj({ { "quality", "custom" }, { "chordal_mm", 0.9 }, { "angular_deg", 25.0 }, { "relative", true } }) });
    check(!(bool) bad["ok"] && bad["error"].toString().contains("relative"), "an out-of-range relative tolerance is refused with a message", bad["error"].toString());
    const auto bad2 = level(juce::Array<juce::var> { "unknown" });
    check(!(bool) bad2["ok"] && bad2["error"].toString().contains("game"), "an unknown preset is refused and the valid names are listed", bad2["error"].toString());
    const auto scaled = [&]
    {
        CadCommandService big; juce::String b; big.createCylinder(100.0, 200.0, b, e);
        const auto small = svc.meshCommand(obj({ { "levels", juce::Array<juce::var> { "game" } }, { "parts", juce::Array<juce::var> { cylinder } } }));
        const auto large = big.meshCommand(obj({ { "levels", juce::Array<juce::var> { "game" } } }));
        return std::pair<int, int> { (int) small["levels"][0]["triangles"], (int) large["levels"][0]["triangles"] };
    }();
    check(scaled.first > 0 && std::abs(scaled.first - scaled.second) <= scaled.first / 4, "relative tolerance scales with the part: a 10x larger cylinder gets a similar triangle count", juce::String(scaled.first) + " vs " + juce::String(scaled.second));

    // ---- The parametric model is untouched ----
    check(signature() == before && svc.document().revision() == revision && svc.document().find(cylinder)->shape.IsSame(shapeBefore), "meshing changes neither the document nor the exact geometry");
    check(svc.document().find(cylinder)->shape.IsSame(shapeBefore) && svc.document().find(cylinder)->type == "cylinder", "the features are still parametric (the cylinder is still a cylinder)");
    juce::String sizeError; check(svc.setDimensions(box, 40.0, 20.0, 10.0, 0.0, sizeError), "the model can still be edited afterwards", sizeError);
    const auto afterEdit = level(juce::Array<juce::var> { "standard" });
    check((bool) afterEdit["ok"] && std::abs((double) find(afterEdit["levels"][0], box)["volume_mm3"] - 8000.0) < 1e-6, "and the next mesh follows the edit");
    svc.setDimensions(box, 30.0, 20.0, 10.0, 0.0, sizeError);

    // ---- Export carries the chosen settings ----
    {
        std::map<juce::String, int> exported;
        for (const auto* preset : { "game", "standard", "detail" })
        {
            CadExportSettings s; s.format = CadExportFormat::stl; s.partIds = juce::StringArray { cylinder }; s.output = folder.getChildFile(juce::String("cad-mesh-check-") + preset + ".stl"); s.overwrite = true;
            exporting::qualityPreset(preset, s.quality, e);
            CadExportPlan plan; const bool planned = svc.planExport(s, plan, e);
            const auto result = planned ? CadCommandService::runExport(plan) : CadExportResult();
            check(planned && result.ok && result.parts.size() == 1 && result.parts[0].triangles > 0 && result.parts[0].meshVolume > 0.0, juce::String("STL export at ") + preset + " is a closed, outward-oriented mesh", e + result.error);
            if (result.ok) exported[preset] = result.parts[0].triangles;
            const auto size = s.output.getSize();
            check(planned && size == 84 + 50 * (juce::int64) result.parts[0].triangles, juce::String("the STL at ") + preset + " holds exactly the reported triangles", juce::String(size));
        }
        check(exported["game"] == cylinderCounts[0] && exported["standard"] == cylinderCounts[2] && exported["detail"] == cylinderCounts[4], "exported triangle counts equal the report's for the same settings", juce::String(exported["game"]) + "/" + juce::String(exported["standard"]) + "/" + juce::String(exported["detail"]));
        check(exported["game"] < exported["standard"] && exported["standard"] < exported["detail"], "export density follows the selected preset");
        for (const auto format : { CadExportFormat::obj, CadExportFormat::glb, CadExportFormat::threeMF, CadExportFormat::ply })
        {
            CadExportSettings s; s.format = format; s.partIds = juce::StringArray { cylinder }; s.output = folder.getChildFile("cad-mesh-check-game" + exporting::extension(format)); s.overwrite = true;
            exporting::qualityPreset("game", s.quality, e);
            CadExportPlan plan; const bool planned = svc.planExport(s, plan, e);
            const auto result = planned ? CadCommandService::runExport(plan) : CadExportResult();
            check(planned && result.ok && result.parts[0].triangles == cylinderCounts[0], exporting::formatName(format) + " export at game resolution uses the same mesh", e + result.error + juce::String(result.parts.empty() ? 0 : result.parts[0].triangles));
            const auto info = result.toVar(plan);
            check((bool) info["quality"]["relative"] && info["quality"]["preset"].toString() == "game", exporting::formatName(format) + " export reports the quality it was made with");
        }
    }

    // ---- The Export dialog with each preset chosen and its triangle count measured ----
    {
        auto shared = std::make_shared<CadCommandService>(); juce::String c2, b2, err;
        shared->createCylinder(10.0, 20.0, c2, err); shared->createBox(30.0, 20.0, 10.0, b2, err); shared->setPlacement(b2, 40.0, 5.0, 0.0, 0.0, 0.0, 30.0, err);
        for (const auto* key : { "game", "standard", "detail" })
        {
            const auto file = folder.getChildFile(juce::String("cad-mesh-check-dialog-") + key + ".png");
            check(renderCadExportDialog(shared, key, file) && file.getSize() > 10000, juce::String("the Export dialog renders with the ") + key + " preset and its measured triangle count");
        }
    }

    // ---- Renderings for inspection ----
    {
        const int w = 1180, h = 420; juce::Image image(juce::Image::RGB, w, h, true); juce::Graphics g(image); g.fillAll(juce::Colour(0xff10171d));
        const auto shape = svc.document().find(cylinder)->shape;
        CadMeshQuality game, standard, detail; exporting::qualityPreset("game", game, e); exporting::qualityPreset("standard", standard, e); exporting::qualityPreset("detail", detail, e);
        const int a = drawMesh(g, { 0.0f, 0.0f, 390.0f, 420.0f }, shape, game, "Game resolution", juce::Colour(0xffe0a52f));
        const int b = drawMesh(g, { 395.0f, 0.0f, 390.0f, 420.0f }, shape, standard, "Standard (0.05 mm)", juce::Colour(0xff5fb0d9));
        const int c = drawMesh(g, { 790.0f, 0.0f, 390.0f, 420.0f }, shape, detail, "High detail (0.005 mm)", juce::Colour(0xff7bd389));
        juce::PNGImageFormat png; const auto file = folder.getChildFile("cad-mesh-check-levels.png"); file.deleteFile(); juce::FileOutputStream out(file); if (out.openedOk()) png.writeImageToStream(image, out);
        check(a == cylinderCounts[0] && b == cylinderCounts[2] && c == cylinderCounts[4], "the rendering shows the same triangle counts as the report", juce::String(a) + "/" + juce::String(b) + "/" + juce::String(c));
    }

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", rows } });
    return failed == 0;
}
}
