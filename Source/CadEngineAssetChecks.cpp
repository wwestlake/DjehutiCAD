#include "CadDocument.h"
#include "DjehutiAgent.h"

namespace djehuti::cad
{
namespace
{
// The JSON chunk of a .glb file (header 12 bytes, then chunk length, chunk type "JSON", JSON text).
juce::var glbJson(const juce::File& file)
{
    juce::MemoryBlock data;
    if (!file.loadFileAsData(data) || data.getSize() < 20) return {};
    const auto* bytes = static_cast<const std::uint8_t*>(data.getData());
    const auto u32 = [bytes](size_t at) { return (std::uint32_t) bytes[at] | ((std::uint32_t) bytes[at + 1] << 8) | ((std::uint32_t) bytes[at + 2] << 16) | ((std::uint32_t) bytes[at + 3] << 24); };
    if (u32(0) != 0x46546C67u || u32(16) != 0x4E4F534Au) return {};
    const auto length = (size_t) u32(12);
    if (20 + length > data.getSize()) return {};
    return juce::JSON::parse(juce::String::fromUTF8(reinterpret_cast<const char*>(bytes + 20), (int) length));
}
}

// Djehuti Engine asset ids in glTF/GLB export (CadEngineAsset.h). Run with --cad-engine-asset-check; writes only under
// build/engine-asset-check.
bool runCadEngineAssetCheck(juce::var& report)
{
    juce::Array<juce::var> checks; int failures = 0;
    const auto record = [&](bool ok, const juce::String& name, const juce::String& detail = juce::String())
    { auto* r = new juce::DynamicObject(); r->setProperty("check", name); r->setProperty("ok", ok); if (detail.isNotEmpty()) r->setProperty("detail", detail); checks.add(r); if (!ok) ++failures; };
    const auto parse = [](const juce::String& text) { return juce::JSON::parse(text); };
    const auto text = [](const juce::var& value) { return juce::JSON::toString(value, true); };
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/engine-asset-check").getChildFile(juce::Uuid().toDashedString());
    folder.createDirectory();

    const juce::String idA = "asset:1b2c3d4e-0000-4000-8000-00000000000a", idB = "asset:1b2c3d4e-0000-4000-8000-00000000000b";
    juce::String error;

    // Pure helpers.
    record(engineasset::isValidId(idA) && engineasset::isValidId("asset:1B2C3D4E000040008000000000000000") && !engineasset::isValidId("ASSET:1b2c3d4e-0000-4000-8000-00000000000a") && !engineasset::isValidId("asset:123")
               && !engineasset::isValidId("1b2c3d4e-0000-4000-8000-00000000000a") && !engineasset::isValidId("asset:1b2c3d4e-0000-4000-8000-00000000000g"),
           "asset id validation accepts asset:<uuid> (dashed or plain) only");
    record(engineasset::parseIdOrBridgeResult(R"({"ok":true,"assetId":")" + idA + R"("})", error) == idA,
           "Bridge result JSON yields its assetId verbatim", error);
    error.clear();
    record(engineasset::parseIdOrBridgeResult(R"({"ok":false,"error":"Unsupported format"})", error).isEmpty() && error.contains("Unsupported format"),
           "failed Bridge result is refused with the Engine's reason", error);
    record(engineasset::scopeKey({}) == "assembly" && engineasset::scopeKey({ "inst-9", "box-1", "box-1" }) == "box-1,inst-9", "scope keys: assembly, or sorted unique part ids");

    juce::StringArray registered;
    const auto catalogue = DjehutiAgentPanel::toolCatalogue();
    for (const auto& tool : *catalogue.getArray()) if (tool["parameters"].isObject()) registered.add(tool["name"].toString());
    record(registered.contains("cad_engine_asset"), "cad_engine_asset is registered with a valid schema");

    CadCommandService svc;
    juce::String box, cyl;
    svc.createBox(50, 40, 30, box, error);
    svc.createCylinder(10, 20, cyl, error);
    svc.setPlacement(cyl, 100, 0, 0, 0, 0, 0, error);

    const auto planGlb = [&](CadCommandService& service, const juce::String& argsJson, CadExportPlan& plan, juce::String& why)
    {
        CadExportSettings settings;
        return exporting::settingsFromJson(parse(argsJson), settings, why) && service.planExport(settings, plan, why);
    };
    const auto exportGlb = [&](CadCommandService& service, const juce::String& name, const juce::String& extraArgs, CadExportPlan& plan, juce::var& json, juce::String& why)
    {
        const auto file = folder.getChildFile(name);
        const auto args = R"({"format":"glb","overwrite":true,"path":")" + file.getFullPathName().replace("\\", "/") + "\"" + extraArgs + "}";
        if (!planGlb(service, args, plan, why)) return false;
        const auto result = CadCommandService::runExport(plan);
        if (!result.ok) { why = result.error; return false; }
        json = glbJson(file);
        return json.isObject();
    };

    svc.document().markSaved();
    const auto revisionBeforeExport = svc.document().revision();
    CadExportPlan plan; juce::var json;
    bool ok = exportGlb(svc, "first.glb", "", plan, json, error);
    record(ok && plan.djehutiAssetScope == "assembly" && plan.djehutiAssetId.isEmpty() && json["asset"]["extras"].isObject() && json["asset"]["extras"]["djehuti_asset_id"].isVoid(),
           "first export without a link writes no djehuti_asset_id", error + " " + text(json["asset"]));
    record(!svc.document().modified() && svc.document().revision() == revisionBeforeExport,
           "exporting does not modify the document");

    auto reply = svc.engineAssetCommand(parse(R"({"action":"set","bridge_result":"{\"ok\":true,\"assetId\":\")" + idA + R"(\"}"})"));
    record((bool) reply["ok"] && reply["scope"] == "assembly" && reply["asset_id"] == idA, "cad_engine_asset set stores the Bridge result id for the whole assembly", text(reply));
    record(svc.document().modified(), "recording a link is a document edit (unsaved until saved)");

    ok = exportGlb(svc, "second.glb", "", plan, json, error);
    record(ok && plan.djehutiAssetSource == "document" && json["asset"]["extras"]["djehuti_asset_id"] == idA && json["asset"]["version"] == "2.0",
           "re-export writes asset.extras.djehuti_asset_id from the document link", error + " " + text(json["asset"]));
    const auto resultVar = CadCommandService::runExport(plan).toVar(plan);
    record(resultVar["djehuti_asset_id"] == idA && resultVar["djehuti_asset_scope"] == "assembly", "cad_export result reports the id and scope", text(resultVar));

    reply = svc.engineAssetCommand(parse(R"({"action":"set","parts":[")" + box + R"("],"asset_id":")" + idB + "\"}"));
    ok = exportGlb(svc, "box.glb", R"(,"parts":[")" + box + "\"]", plan, json, error);
    record((bool) reply["ok"] && ok && plan.djehutiAssetScope == box && json["asset"]["extras"]["djehuti_asset_id"] == idB, "a single-part export uses that part's own link", error + " " + text(reply));
    record(svc.engineAssetCommand(parse(R"({"action":"get"})"))["asset_id"] == idA, "the assembly link is unchanged by a part link");

    ok = exportGlb(svc, "override.glb", R"(,"djehuti_asset_id":"asset:1b2c3d4e-0000-4000-8000-0000000000cc")", plan, json, error);
    record(ok && plan.djehutiAssetSource == "settings" && json["asset"]["extras"]["djehuti_asset_id"] == "asset:1b2c3d4e-0000-4000-8000-0000000000cc",
           "an explicit djehuti_asset_id overrides the link for one export", error);
    record(svc.engineAssetCommand(parse(R"({"action":"get"})"))["asset_id"] == idA, "an override does not change the stored link");
    CadExportSettings refused;
    record(!exporting::settingsFromJson(parse(R"({"format":"glb","path":"C:/x.glb","djehuti_asset_id":"not-an-id"})"), refused, error)
               && !exporting::settingsFromJson(parse(R"({"format":"stl","path":"C:/x.stl","djehuti_asset_id":")" + idA + "\"}"), refused, error),
           "invalid ids and ids on non-glTF formats are refused");
    record(!(bool) svc.engineAssetCommand(parse(R"({"action":"set","parts":["no-such-part"],"asset_id":")" + idA + "\"}"))["ok"], "links to missing parts are refused");

    svc.undo(error);
    record(svc.engineAssetCommand(parse(R"({"action":"get","parts":[")" + box + "\"]}"))["asset_id"].isVoid(), "undo removes the last link", error);
    svc.redo(error);
    record(svc.engineAssetCommand(parse(R"({"action":"get","parts":[")" + box + "\"]}"))["asset_id"] == idB, "redo restores it", error);

    const auto saved = folder.getChildFile("linked.djo");
    record(svc.save(saved, error), "save native document", error);
    CadCommandService reopened;
    record(reopened.load(saved, error), "reopen native document", error);
    const auto list = reopened.engineAssetCommand(parse(R"({"action":"list"})"));
    record(list["links"].size() == 2, "links survive save and reopen", text(list));
    ok = exportGlb(reopened, "reopened.glb", "", plan, json, error);
    record(ok && json["asset"]["extras"]["djehuti_asset_id"] == idA, "a reopened document exports the stored id", error);

    const auto savedJson = folder.getChildFile("linked.json");
    record(svc.document().exportJson(savedJson, error) && savedJson.loadFileAsString().contains(idA), "JSON document form carries the links", error);

    reply = reopened.engineAssetCommand(parse(R"({"action":"clear"})"));
    ok = exportGlb(reopened, "cleared.glb", "", plan, json, error);
    record((bool) reply["ok"] && reply["asset_id"].isVoid() && ok && json["asset"]["extras"].isObject() && json["asset"]["extras"]["djehuti_asset_id"].isVoid(), "clearing a link stops writing the id", error);

    auto* root = new juce::DynamicObject(); root->setProperty("ok", failures == 0); root->setProperty("failures", failures); root->setProperty("checks", checks); root->setProperty("folder", folder.getFullPathName());
    report = root;
    return failures == 0;
}
}
