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

    report = obj({ { "ok", failed == 0 }, { "passed", rows.size() - failed }, { "failed", failed }, { "checks", rows } });
    return failed == 0;
}
}
