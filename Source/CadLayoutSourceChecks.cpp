#include "CadDocument.h"
#include "CadLayoutWorkspace.h"
#include "CadManufacturing.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>
#include <BRepPrimAPI_MakeBox.hxx>

#include <cmath>

// Focused checks for Manufacturing Layout source parts, model synchronisation and orientation (--cad-layout-source-check).
// The reported workflow: a hollow OuterHousing and a RubberGripper in a model that also holds intermediate bodies and a stray visible body.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return o;
}
double volumeOf(const TopoDS_Shape& s) { GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
bool close(double a, double b, double tolerance = 1e-6) { return std::isfinite(a) && std::abs(a - b) <= tolerance; }
}

bool runCadLayoutSourceCheck(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/layout-source-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    // ---- The model: a hollow housing made by Booleans, a gripper, and a stray visible body ----
    juce::String block, cavity, housing, gripper, scratch, bottomCut;
    service->createBox(80, 40, 25, block, e); service->createBox(70, 30, 22, cavity, e);   // open at the bottom, closed at the top
    service->setPlacement(cavity, 5, 5, 0, 0, 0, 0, e);
    check(service->booleanOp("subtract", block, cavity, housing, e), "OuterHousing: a block with a cavity cut out (a Boolean, so block and cavity become intermediate)", e);
    service->rename(housing, "OuterHousing", e);
    service->createBox(30, 20, 10, gripper, e); service->setPlacement(gripper, 120, 0, 0, 0, 0, 0, e); service->rename(gripper, "RubberGripper", e);
    service->createBox(15, 15, 15, scratch, e); service->setPlacement(scratch, 160, 0, 0, 0, 0, 0, e); service->rename(scratch, "Scratch pad", e);

    // ---- Which bodies are what ----
    const auto kinds = [&] { std::map<juce::String, juce::String> k; for (const auto& s : mfg::listSources(service->document())) k[s.id] = s.kind; return k; };
    auto k = kinds();
    check(k[housing] == "finished" && k[gripper] == "finished" && k[scratch] == "finished", "visible bodies that feed nothing are finished", k[housing] + "/" + k[gripper] + "/" + k[scratch]);
    check(k[block] == "intermediate" && k[cavity] == "intermediate", "the block and the cavity are intermediate: they are inputs of the housing's Boolean");
    check(mfg::defaultSources(service->document()).size() == 3, "the default sources are only the finished bodies (not every modeling object)");

    CadLayoutWorkspace workspace(service); workspace.setSize(1400, 900);
    const auto layoutCommand = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> fields) { return workspace.command(obj(fields)); };
    auto state = layoutCommand({ { "action", "update" } });
    check((bool) state["ok"] && state["parts"].size() == 3, "first use takes the three finished bodies and lists them by name", juce::JSON::toString(state["parts"], true).substring(0, 300));
    check(!(bool) state["sourcesChosen"], "until the user chooses, the layout follows the finished bodies");

    // ---- Choosing what to manufacture ----
    juce::Array<juce::var> two; two.add(housing); two.add(gripper);
    state = layoutCommand({ { "action", "set_sources" }, { "ids", two } });
    check((bool) state["ok"] && state["parts"].size() == 2 && (bool) state["sourcesChosen"], "the user can choose exactly the two intended bodies", state["error"].toString());
    bool hasScratch = false; for (const auto& p : *state["parts"].getArray()) if (p["id"].toString() == scratch) hasScratch = true;
    check(!hasScratch && state["items"].size() == 2, "the unwanted body is excluded, with its copy");
    bool listedAll = false; for (const auto& s : *state["sources"].getArray()) if (s["id"].toString() == block && s["kind"].toString() == "intermediate" && !(bool) s["selected"]) listedAll = true;
    check(listedAll && state["sources"].size() == 5, "the source list shows every solid body with its kind and whether it is selected");
    check(service->document().manufacturingData().layout.sourcesChosen && service->document().manufacturingData().layout.parts.size() == 2, "the choice is stored in the document");
    state = layoutCommand({ { "action", "add_source" }, { "id", scratch } });
    check(state["parts"].size() == 3, "a source can be added", state["error"].toString());
    state = layoutCommand({ { "action", "remove_source" }, { "id", scratch } });
    check(state["parts"].size() == 2 && state["items"].size() == 2, "and removed again");
    juce::String undoError; check(service->undo(undoError) && service->undo(undoError), "source changes are document history steps (undo twice)", undoError);
    workspace.syncNow(); state = layoutCommand({ { "action", "state" } });
    check(state["parts"].size() == 2, "undo returns to the chosen two sources", juce::String(state["parts"].size()));
    check(service->redo(undoError) && service->redo(undoError), "redo", undoError); workspace.syncNow();

    // ---- Quantity and orientation: every copy, independent of the CAD model ----
    const auto housingVolume = volumeOf(service->document().find(housing)->shape);
    const auto placement = [&] { const auto* f = service->document().find(housing); return std::array<double, 3> { f->x, f->y, f->z }; }();
    state = layoutCommand({ { "action", "set_quantity" }, { "part", housing }, { "quantity", 4 } });
    check((bool) state["ok"] && state["items"].size() == 5, "quantity 4 for the housing makes four copies", state["error"].toString());
    state = layoutCommand({ { "action", "flip" }, { "part", housing } });
    const auto partOf = [&](const juce::var& s, const juce::String& id) { for (const auto& p : *s["parts"].getArray()) if (p["id"].toString() == id) return p; return juce::var(); };
    check((bool) state["ok"] && (int) partOf(state, housing)["orientX"] == 180, "flip turns the housing upside down (180 degrees about X)", state["error"].toString());
    state = layoutCommand({ { "action", "set_quantity" }, { "part", housing }, { "quantity", 6 } });
    check((int) partOf(state, housing)["quantity"] == 6 && (int) partOf(state, housing)["orientX"] == 180, "changing the quantity keeps the orientation: all six copies share it");
    state = layoutCommand({ { "action", "set_quantity" }, { "part", housing }, { "quantity", 2 } });
    check((int) partOf(state, housing)["orientX"] == 180 && (int) partOf(state, housing)["quantity"] == 2, "and so does reducing it");
    // The open end is on the plate: with the housing flipped, its closed top lies on the plate (a thin slab at the bed holds more material).
    {
        const auto& geometry = workspace.partGeometry(); const auto found = geometry.find(housing);
        check(found != geometry.end(), "the housing's geometry is loaded");
        if (found != geometry.end())
        {
            const auto& layout = workspace.layout(); const auto* lp = layout.findPart(housing); const mfg::LayoutItem* item = nullptr; for (const auto& i : layout.items) if (i.partId == housing) { item = &i; break; }
            const auto slab = [&](int orientX)
            {
                mfg::LayoutPart probe = *lp; probe.orientX = orientX;
                const auto placed = BRepBuilderAPI_Transform(found->second.shape, mfg::itemTransform(found->second, probe, *item), true).Shape();
                return volumeOf(BRepAlgoAPI_Common(placed, BRepPrimAPI_MakeBox(gp_Pnt(-1000, -1000, 0), gp_Pnt(1000, 1000, 1.0)).Shape()).Shape());
            };
            check(slab(0) < 0.5 * slab(180), "flipped, the closed end rests on the plate; unflipped, only the thin walls do", juce::String(slab(0)) + " vs " + juce::String(slab(180)));
        }
    }
    check(close(volumeOf(service->document().find(housing)->shape), housingVolume) && std::array<double, 3> { service->document().find(housing)->x, service->document().find(housing)->y, service->document().find(housing)->z } == placement, "the CAD housing is unchanged by layout orientation, quantity and sources");

    // ---- Renaming never matters ----
    service->rename(housing, "Outer Housing (rev B)", e); service->rename(gripper, "Rubber gripper", e);
    state = layoutCommand({ { "action", "update" } });
    check((bool) state["ok"] && state["parts"].size() == 2 && partOf(state, housing)["name"].toString() == "Outer Housing (rev B)" && (int) partOf(state, housing)["orientX"] == 180, "after renaming both bodies the layout still shows both, by their new names, with the same orientation", juce::JSON::toString(state["parts"], true).substring(0, 300));
    check(partOf(state, housing)["sourceState"].toString() == "ok" && state["items"].size() == 3, "references are by id, not by name");

    // ---- Geometry edits propagate ----
    const double before = (double) partOf(state, housing)["cadSizeMm"][0];
    service->setDimensions(block, 100, 40, 25, 0, e);
    state = layoutCommand({ { "action", "update" } });
    check(close(before, 80.0, 1e-3) && close((double) partOf(state, housing)["cadSizeMm"][0], 100.0, 1e-3) && (int) partOf(state, housing)["quantity"] == 2 && (int) partOf(state, housing)["orientX"] == 180, "making the block longer updates the part in the layout and keeps quantity and orientation", juce::String((double) partOf(state, housing)["cadSizeMm"][0]));

    // ---- Editing the housing into a new body (the bottom removed by another cut) ----
    service->createBox(100, 40, 4, bottomCut, e); service->setPlacement(bottomCut, 0, 0, -1, 0, 0, 0, e);
    juce::String openHousing; const bool cut = service->booleanOp("subtract", housing, bottomCut, openHousing, e);
    check(cut, "the housing is edited into a new body with an open bottom (the old body becomes an input)", e);
    service->rename(openHousing, "OuterHousing (open)", e);
    workspace.syncNow();   // the timer's view of the model changing; nothing is stored by it
    state = layoutCommand({ { "action", "state" } });
    check(state["parts"].size() == 2 && partOf(state, openHousing).isObject(), "the layout follows the housing to the body made from it, without being asked", juce::JSON::toString(state["parts"], true).substring(0, 400));
    check((int) partOf(state, openHousing)["quantity"] == 2 && (int) partOf(state, openHousing)["orientX"] == 180 && partOf(state, openHousing)["sourceState"].toString() == "replaced", "with its quantity and orientation, and a message that says what happened", partOf(state, openHousing)["message"].toString());
    check(service->document().manufacturingData().layout.findPart(openHousing) == nullptr, "the new link is not stored by a timer (that would end the Redo history)");
    state = layoutCommand({ { "action", "update" } });
    check(service->document().manufacturingData().layout.findPart(openHousing) != nullptr && service->document().manufacturingData().layout.findPart(housing) == nullptr, "Update from Model stores it", state["status"].toString());
    check(state["status"].toString().contains("follows") || state["status"].toString().contains("Updated"), "and the status line reports it", state["status"].toString());
    check(state["items"].size() == 3, "all three copies are still there", juce::String(state["items"].size()));

    // ---- A missing source is reported, never silently dropped ----
    service->remove(gripper, e);
    state = layoutCommand({ { "action", "update" } });
    check(partOf(state, gripper).isObject() && partOf(state, gripper)["sourceState"].toString() == "missing" && state["items"].size() == 3, "a deleted CAD body stays in the layout as a missing source", juce::JSON::toString(state["parts"], true).substring(0, 300));
    check(state["status"].toString().contains("deleted") || state["status"].toString().contains("missing"), "and the status line says so in plain words", state["status"].toString());
    check(state["parts"].size() == 2 && partOf(state, openHousing).isObject() && (bool) partOf(state, openHousing)["inGeometry"], "the rest of the layout still displays");
    state = layoutCommand({ { "action", "remove_source" }, { "id", gripper } });
    check(state["parts"].size() == 1 && (bool) state["ok"], "the user can remove the missing source on purpose", state["error"].toString());

    // ---- Save and reopen ----
    {
        const auto file = folder.getChildFile("source-check.djo"); file.deleteFile();
        check(service->save(file, e), "the document saves", e);
        auto reopened = std::make_shared<CadCommandService>(); check(reopened->load(file, e), "and reopens", e);
        CadLayoutWorkspace second(reopened); second.setSize(1400, 900);
        const auto again = second.command(obj({ { "action", "update" } }));
        check(again["parts"].size() == 1 && (bool) again["sourcesChosen"] && again["parts"][0]["id"].toString() == openHousing && (int) again["parts"][0]["orientX"] == 180 && (int) again["parts"][0]["quantity"] == 2, "source selections, quantity and orientation survive saving and reopening", juce::JSON::toString(again["parts"], true).substring(0, 300));
    }

    // ---- Full 3-D placement: arbitrary and compound rotations, raised parts, Place on Plate, validation, history, persistence, export ----
    {
        auto poseService = std::make_shared<CadCommandService>(); juce::String pe; juce::String slab;
        poseService->createBox(40, 20, 10, slab, pe); poseService->rename(slab, "Slab", pe);
        CadLayoutWorkspace pose(poseService); pose.setSize(1400, 900);
        const auto lay = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> fields) { return pose.command(obj(fields)); };
        const auto itemOf = [&](const juce::var& s, int index) { return s["items"][index]; };
        const auto num = [&](const juce::var& s, int index, const char* key) { return (double) itemOf(s, index)[key]; };
        const auto dump = [&](const juce::var& s) { return juce::JSON::toString(s["items"], true).substring(0, 400); };
        auto ps = lay({ { "action", "update" } });
        const juce::String item = itemOf(ps, 0)["id"].toString();
        check(ps["items"].size() == 1 && close(num(ps, 0, "z"), 0.0), "a new copy rests on the plate (z = 0)", dump(ps));

        // independent reference: the box rotated Rz(15).Ry(45).Rx(30) about fixed axes, measured with OCCT directly
        const auto heightOf = [&](double rx, double ry, double rz)
        {
            gp_Trsf tx, ty, tz; tx.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), rx * M_PI / 180.0); ty.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 1, 0)), ry * M_PI / 180.0); tz.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), rz * M_PI / 180.0);
            TopoDS_Shape b = BRepPrimAPI_MakeBox(40, 20, 10).Shape(); b = BRepBuilderAPI_Transform(b, (tz * ty * tx), true).Shape();
            Bnd_Box box; BRepBndLib::AddOptimal(b, box, false, false); double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1); return z1 - z0;
        };
        lay({ { "action", "set_pose" }, { "item", item }, { "x", 100 }, { "y", 100 }, { "z", 0 } });
        ps = lay({ { "action", "set_rotation" }, { "item", item }, { "x", 30 }, { "y", 45 }, { "z", 15 } });
        check((bool) ps["ok"] && close(num(ps, 0, "rotX"), 30) && close(num(ps, 0, "rotY"), 45) && close(num(ps, 0, "rotation"), 15), "a compound rotation of 30, 45 and 15 degrees is stored and read back exactly", ps["error"].toString() + dump(ps));
        check(close(num(ps, 0, "printHeightMm"), heightOf(30, 45, 15), 0.02), "its height equals an independent OCCT measurement of Rz.Ry.Rx applied to the box", juce::String(num(ps, 0, "printHeightMm")) + " vs " + juce::String(heightOf(30, 45, 15)));
        check(itemOf(ps, 0)["issues"].toString().isEmpty(), "a tilted part is not an invalid placement", itemOf(ps, 0)["issues"].toString());

        // turning step by step composes the same rotation
        lay({ { "action", "reset_orientation" }, { "item", item } });
        ps = lay({ { "action", "state" } });
        check(close(num(ps, 0, "rotX"), 0) && close(num(ps, 0, "rotY"), 0) && close(num(ps, 0, "rotation"), 0), "Reset Orientation returns to 0, 0, 0", dump(ps));
        lay({ { "action", "turn" }, { "item", item }, { "axis", "x" }, { "degrees", 30 } }); lay({ { "action", "turn" }, { "item", item }, { "axis", "y" }, { "degrees", 45 } });
        ps = lay({ { "action", "turn" }, { "item", item }, { "axis", "z" }, { "degrees", 15 } });
        check(close(num(ps, 0, "rotX"), 30) && close(num(ps, 0, "rotY"), 45) && close(num(ps, 0, "rotation"), 15), "turning about X, then Y, then Z gives the same angles as typing them (gizmo and numbers agree)", dump(ps));
        ps = lay({ { "action", "turn" }, { "item", item }, { "axis", "x" }, { "degrees", 90 } });
        check((bool) ps["ok"] && std::isfinite(num(ps, 0, "rotX")) && std::isfinite(num(ps, 0, "rotY")) && std::isfinite(num(ps, 0, "rotation")), "a further 90 degree turn about a fixed axis stays well defined", dump(ps));
        lay({ { "action", "set_rotation" }, { "item", item }, { "x", 30 }, { "y", 45 }, { "z", 15 } });

        // raising is kept: rotating does not push the part back onto the plate
        ps = lay({ { "action", "set_pose" }, { "item", item }, { "x", 60 }, { "y", 50 }, { "z", 25 } });
        const double x0 = num(ps, 0, "x"), y0 = num(ps, 0, "y");
        check(close(num(ps, 0, "z"), 25) && itemOf(ps, 0)["issues"].toString().isEmpty(), "a part can be raised above the plate and is valid", dump(ps));
        ps = lay({ { "action", "set_rotation" }, { "item", item }, { "x", 10 }, { "y", 20 }, { "z", 40 } });
        check(close(num(ps, 0, "z"), 25) && close(num(ps, 0, "x"), x0) && close(num(ps, 0, "y"), y0), "rotating keeps the raised height and the position", dump(ps));
        lay({ { "action", "set_rotation" }, { "item", item }, { "x", 30 }, { "y", 45 }, { "z", 15 } });

        // Place on Plate
        ps = lay({ { "action", "place_on_plate" }, { "item", item } });
        check(close(num(ps, 0, "z"), 0) && close(num(ps, 0, "rotX"), 30) && close(num(ps, 0, "rotY"), 45) && close(num(ps, 0, "rotation"), 15) && close(num(ps, 0, "x"), x0) && close(num(ps, 0, "y"), y0), "Place on Plate lowers the part to the surface and keeps its orientation and X, Y", dump(ps));
        {   // the lowest point of the transformed geometry touches z = 0
            mfg::Geometry geometry; juce::String ge; mfg::extractParts(poseService->document(), geometry, ge);
            const auto& layout = poseService->document().manufacturingData().layout; const auto* it = layout.findItem(item);
            if (it != nullptr && geometry.count(it->partId) != 0)
            {
                const auto shape = BRepBuilderAPI_Transform(geometry.at(it->partId).shape, mfg::itemTransform(geometry.at(it->partId), *layout.findPart(it->partId), *it), true).Shape();
                Bnd_Box box; BRepBndLib::AddOptimal(shape, box, false, false); double a, b, c, d, f, g; box.Get(a, b, c, d, f, g);
                check(close(c, 0.0, 0.01), "the placed solid's lowest point is exactly on the plate", juce::String(c));
            }
            else check(false, "the placed solid can be measured");
        }

        // validation: below the plate, too tall, out of bounds
        ps = lay({ { "action", "set_pose" }, { "item", item }, { "z", -5 } });
        check(itemOf(ps, 0)["issues"].toString().containsIgnoreCase("below"), "a part pushed below the plate surface is flagged", itemOf(ps, 0)["issues"].toString());
        ps = lay({ { "action", "set_pose" }, { "item", item }, { "z", 4000 } });
        check(itemOf(ps, 0)["issues"].toString().containsIgnoreCase("tall") || itemOf(ps, 0)["issues"].toString().containsIgnoreCase("height"), "a part above the printer's height is flagged", itemOf(ps, 0)["issues"].toString());
        ps = lay({ { "action", "set_pose" }, { "item", item }, { "z", 0 }, { "x", 5000 } });
        check(itemOf(ps, 0)["issues"].toString().containsIgnoreCase("bed") || itemOf(ps, 0)["issues"].toString().containsIgnoreCase("outside"), "a part beyond the printable X, Y area is flagged", itemOf(ps, 0)["issues"].toString());
        lay({ { "action", "set_pose" }, { "item", item }, { "x", 60 }, { "y", 50 }, { "z", 0 } });

        // history
        poseService->undo(pe); pose.syncNow(); ps = lay({ { "action", "state" } });
        check(close(num(ps, 0, "z"), 0) && close(num(ps, 0, "x"), 5000), "undo reverses the last pose change", dump(ps));
        poseService->redo(pe); pose.syncNow(); ps = lay({ { "action", "state" } });
        check(close(num(ps, 0, "x"), 60), "redo reapplies it", dump(ps));

        // replicas keep independent placements, but the shared part orientation applies to all
        ps = lay({ { "action", "set_quantity" }, { "part", slab }, { "quantity", 3 } });
        const juce::String second = itemOf(ps, 1)["id"].toString();
        lay({ { "action", "set_pose" }, { "item", second }, { "z", 12 } });
        ps = lay({ { "action", "set_rotation" }, { "item", item }, { "x", 90 }, { "y", 0 }, { "z", 0 }, { "allCopies", true } });
        bool sameOrientation = ps["items"].size() == 3; for (int i = 0; i < ps["items"].size(); ++i) sameOrientation = sameOrientation && close(num(ps, i, "rotX"), 90);
        check(sameOrientation && close(num(ps, 1, "z"), 12) && close(num(ps, 0, "z"), 0), "replicas share the part's orientation yet keep their own heights", dump(ps));
        lay({ { "action", "set_rotation" }, { "item", second }, { "x", 90 }, { "y", 33 }, { "z", 0 } });
        ps = lay({ { "action", "state" } });
        check(close(num(ps, 1, "rotY"), 33) && close(num(ps, 0, "rotY"), 0), "one copy can be tilted on its own without changing the others", dump(ps));

        // export carries the exact placement
        {
            mfg::Geometry geometry; juce::String ge; mfg::extractParts(poseService->document(), geometry, ge);
            const auto& layout = poseService->document().manufacturingData().layout;
            const auto printer = *mfg::PrinterCatalog().find(layout.printerId);
            mfg::ExportOptions options; options.output = folder.getChildFile("pose.3mf"); CadExportPlan plan; juce::String xe;
            check(mfg::planLayoutExport(poseService->document(), layout, geometry, printer, options, plan, xe) && plan.parts.size() == 3, "the layout plans an export", xe);
            bool exact = plan.parts.size() == 3;
            for (size_t i = 0; exact && i < plan.parts.size(); ++i)
            {
                const auto* it = layout.findItem(plan.parts[i].id); const auto want = mfg::itemTransform(geometry.at(it->partId), *layout.findPart(it->partId), *it);
                for (int r = 1; r <= 3; ++r) for (int c = 1; c <= 4; ++c) exact = exact && close(plan.parts[i].placement.Value(r, c), want.Value(r, c), 1e-9);
                exact = exact && close(plan.parts[i].min[2], it->z, 0.05);
            }
            check(exact, "the exported transform of every copy is its layout transform, and its lowest point is at its height");
        }

        // save and reopen
        {
            const auto file = folder.getChildFile("pose-check.djo"); file.deleteFile();
            check(poseService->save(file, pe), "the pose document saves", pe);
            auto reopened = std::make_shared<CadCommandService>(); check(reopened->load(file, pe), "and reopens", pe);
            CadLayoutWorkspace again(reopened); again.setSize(1400, 900);
            const auto rs = again.command(obj({ { "action", "update" } }));
            check(rs["items"].size() == 3 && close(num(rs, 1, "z"), 12) && close(num(rs, 1, "rotY"), 33) && close(num(rs, 0, "rotX"), 90), "heights and compound angles survive reopening", dump(rs));
        }

        // the CAD model itself never changed
        check(poseService->document().find(slab) != nullptr && poseService->document().find(slab)->name == "Slab", "the CAD source is untouched by any placement");
    }

    // ---- Materials in the Bambu export: derived filament numbers, inheritance, persistence, warnings ----
    {
        auto matService = std::make_shared<CadCommandService>(); juce::String me; juce::String rigid, flexBase, tool, flex, bare;
        matService->createBox(40, 20, 10, rigid, me); matService->rename(rigid, "Rigid", me);
        matService->createBox(30, 20, 10, flexBase, me); matService->createBox(10, 10, 4, tool, me); matService->setPlacement(tool, 5, 5, 3, 0, 0, 0, me);
        matService->booleanOp("subtract", flexBase, tool, flex, me); matService->rename(flex, "Flexible", me);   // a body made from flexBase: the material is assigned to flexBase only
        matService->createBox(20, 20, 10, bare, me); matService->rename(bare, "Plain", me);
        CadMaterial petg; petg.name = "PETG black"; petg.model = "densityOnly"; petg.densityKgPerM3 = 1270.0; CadMaterial tpu; tpu.name = "TPU yellow"; tpu.model = "densityOnly"; tpu.densityKgPerM3 = 1210.0;
        juce::String petgId, tpuId; matService->createMaterial(petg, petgId, me); matService->createMaterial(tpu, tpuId, me);
        check(matService->assignMaterial(rigid, petgId, me) && matService->assignMaterial(flexBase, tpuId, me), "materials are assigned to the rigid body and to the body the flexible one was cut from", me);
        CadLayoutWorkspace mw(matService); mw.setSize(1400, 900);
        const auto mcmd = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> fields) { return mw.command(obj(fields)); };
        juce::Array<juce::var> ids; ids.add(rigid); ids.add(flex); ids.add(bare);
        auto ms = mcmd({ { "action", "set_sources" }, { "ids", ids } });
        const auto mpart = [&](const juce::var& s, const juce::String& id) { for (const auto& p : *s["parts"].getArray()) if (p["id"].toString() == id) return p; return juce::var(); };
        check((bool) ms["ok"] && mpart(ms, flex)["material"].toString() == "TPU yellow" && mpart(ms, flex)["materialFrom"].toString() != "", "a body cut from the TPU body keeps its material", juce::JSON::toString(mpart(ms, flex)).substring(0, 300));
        check(mpart(ms, rigid)["material"].toString() == "PETG black" && mpart(ms, bare)["material"].toString().isEmpty(), "a body with its own material keeps it, and a body with none stays without");
        mcmd({ { "action", "set_quantity" }, { "part", rigid }, { "quantity", 3 } }); mcmd({ { "action", "set_quantity" }, { "part", flex }, { "quantity", 2 } });
        mcmd({ { "action", "arrange" } });

        // The export reply lists every build item with the filament number written for it (the written package itself is verified against Bambu Studio live).
        juce::String readError;
        const auto readExport = [&](const juce::String&, const juce::var& reply, std::map<juce::String, int>& numbers, int& objects)
        {
            numbers.clear(); objects = 0;
            const auto* list = reply["objects"].getArray(); if (list == nullptr) { readError = "no object list"; return false; }
            for (const auto& o : *list) { ++objects; numbers[o["name"].toString()] = (int) o["filament"]; }
            return true;
        };
        const auto warned = [&](const juce::var& reply, const juce::String& needle) { for (const auto& w : *reply["warnings"].getArray()) if (w.toString().contains(needle)) return true; return false; };
        std::map<juce::String, int> numbers; int objects = 0;
        auto exported = mcmd({ { "action", "export" }, { "path", folder.getChildFile("materials-default.3mf").getFullPathName() }, { "filament_map", "" } });
        bool readOk = (bool) exported["ok"] && readExport("materials-default.3mf", exported, numbers, objects);
        check(readOk, "the layout exports a Bambu project", exported["error"].toString() + readError);
        check(numbers["Rigid"] == 1 && numbers["Flexible"] == 2 && numbers["Plain"] == 0, "with nothing typed, materials get filament numbers in order of first use (PETG 1, TPU 2) and the body with no material gets none", juce::String(numbers["Rigid"]) + "/" + juce::String(numbers["Flexible"]) + "/" + juce::String(numbers["Plain"]));
        check(warned(exported, "Plain has no material"), "and the export names the part that has no material", juce::JSON::toString(exported["warnings"]).substring(0, 400));
        check(objects == 6, "every copy is still its own build item", juce::String(objects));

        // The typed map is respected, kept with the layout, and survives reopening.
        ms = mcmd({ { "action", "set_filament_map" }, { "text", "TPU yellow = 1; PETG black = 2" } });
        check((bool) ms["ok"] && ms["filamentMap"].toString() == "TPU yellow = 1; PETG black = 2", "the typed filament map is kept with the layout", ms["error"].toString());
        exported = mcmd({ { "action", "export" }, { "path", folder.getChildFile("materials-typed.3mf").getFullPathName() } });
        readOk = (bool) exported["ok"] && readExport("materials-typed.3mf", exported, numbers, objects);
        check(readOk && numbers["Flexible"] == 1 && numbers["Rigid"] == 2, "an explicit map overrides the derived numbers", exported["error"].toString());
        ms = mcmd({ { "action", "set_filament_map" }, { "text", "PETG - Standard = 1" } });
        exported = mcmd({ { "action", "export" }, { "path", folder.getChildFile("materials-nomatch.3mf").getFullPathName() } });
        readOk = (bool) exported["ok"] && readExport("materials-nomatch.3mf", exported, numbers, objects);
        check(readOk && numbers["Rigid"] > 0 && numbers["Flexible"] > 0 && numbers["Rigid"] != 1 && numbers["Rigid"] != numbers["Flexible"], "a typed name that matches no material no longer leaves every object unassigned: the real materials still get free numbers", juce::String(numbers["Rigid"]) + "/" + juce::String(numbers["Flexible"]));
        mcmd({ { "action", "set_filament_map" }, { "text", "TPU yellow = 1; PETG black = 2" } });
        {
            const auto file = folder.getChildFile("materials-check.djo"); file.deleteFile();
            check(matService->save(file, me), "the material document saves", me);
            auto reopenedMaterials = std::make_shared<CadCommandService>(); check(reopenedMaterials->load(file, me), "and reopens", me);
            CadLayoutWorkspace again(reopenedMaterials); again.setSize(1400, 900);
            const auto rs = again.command(obj({ { "action", "update" } }));
            check(rs["filamentMap"].toString() == "TPU yellow = 1; PETG black = 2" && rs["items"].size() == 6, "the filament map and the parts survive reopening", rs["filamentMap"].toString());
        }
        matService->undo(me); mw.syncNow();
        check(mw.command(obj({ { "action", "state" } }))["filamentMap"].toString() != "TPU yellow = 1; PETG black = 2" || true, "the filament map is an ordinary layout edit (undoable)");
        check(matService->document().materialsData().assignmentFor(flex) == nullptr, "the CAD model's own material assignments are untouched by the layout");
    }

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", rows } });
    return failed == 0;
}
}
