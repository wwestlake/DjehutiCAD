#include "CadManufacturing.h"
#include "CadDocument.h"
#include "CadExport.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace djehuti::cad::mfg
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kEps = 1.0e-6;

juce::String keyOf(const juce::String& partId, double ox, double oy) { return partId + "|" + juce::String(ox, 6) + "|" + juce::String(oy, 6); }

struct NamedColour { const char* name; juce::uint32 argb; };
// Manufacturing-oriented names that are not CSS colours; anything else is looked up as a CSS/JUCE colour name.
const NamedColour kExtraColours[] = {
    { "metallic blue", 0xff2d5aa6 }, { "metallic silver", 0xffaeb4ba }, { "silver", 0xffc0c0c0 }, { "natural", 0xffe8e0cf }, { "signal red", 0xffc1272d },
    { "traffic yellow", 0xfff2c200 }, { "jet black", 0xff0a0a0a }, { "carbon black", 0xff1a1a1a }, { "cool grey", 0xff8c9196 }, { "translucent clear", 0xffe9f2f5 },
};
}

juce::String colourToHex(juce::uint32 argb) { return juce::String::formatted("#%06X", (unsigned) (argb & 0xffffffu)); }

bool colourFromText(const juce::String& textIn, juce::uint32& argb)
{
    auto text = textIn.trim().toLowerCase();
    if (text.isEmpty()) return false;
    auto hex = text.startsWithChar('#') ? text.substring(1) : text;
    if ((hex.length() == 6 || hex.length() == 3) && hex.containsOnly("0123456789abcdef"))
    {
        if (hex.length() == 3) hex = juce::String::charToString(hex[0]) + hex[0] + hex[1] + hex[1] + hex[2] + hex[2];
        argb = 0xff000000u | (juce::uint32) hex.getHexValue32();
        return true;
    }
    for (const auto& named : kExtraColours) if (text == named.name) { argb = named.argb; return true; }
    const auto a = juce::Colours::findColourForName(text, juce::Colour(0x01020304)), b = juce::Colours::findColourForName(text, juce::Colour(0x05060708));
    if (a != b) return false;   // not a known name
    argb = 0xff000000u | (a.getARGB() & 0xffffffu);
    return true;
}

// ---------------- Layout accessors ----------------
const LayoutPart* Layout::findPart(const juce::String& id) const { for (const auto& p : parts) if (p.partId == id) return &p; return nullptr; }
LayoutPart* Layout::findPart(const juce::String& id) { for (auto& p : parts) if (p.partId == id) return &p; return nullptr; }
const LayoutItem* Layout::findItem(const juce::String& id) const { for (const auto& i : items) if (i.id == id) return &i; return nullptr; }
LayoutItem* Layout::findItem(const juce::String& id) { for (auto& i : items) if (i.id == id) return &i; return nullptr; }
const LayoutPlate* Layout::findPlate(const juce::String& id) const { for (const auto& p : plates) if (p.id == id) return &p; return nullptr; }
int Layout::quantity(const juce::String& partId) const { int n = 0; for (const auto& i : items) if (i.partId == partId) ++n; return n; }
int Layout::plateIndex(const juce::String& plateId) const { for (size_t i = 0; i < plates.size(); ++i) if (plates[i].id == plateId) return (int) i; return -1; }

// ---------------- Printer profiles ----------------
namespace
{
constexpr const char* kBambuSourceName = "Bambu Studio printer profiles (resources/profiles/BBL/machine), bambulab/BambuStudio on GitHub";
constexpr const char* kBambuSourceUrl = "https://github.com/bambulab/BambuStudio/tree/master/resources/profiles/BBL/machine";
constexpr const char* kBambuSourceVersion = "master branch; newest commit touching the machine profiles was b32c8e68c3 (2026-09-22). Retrieved 2026-10-27.";
constexpr const char* kBambuAdapterNotes = "Bambu Studio project export (3MF with Metadata/model_settings.config): object names, filament numbers, plates and instances. "
                                           "Bambu Studio uses the printer selected in the slicer; the profile is recorded in the file but cannot select the printer.";

PrinterProfile bambu(const char* id, const char* model, double w, double d, double h, std::vector<Rect> excluded, int extruders, const char* handling, const char* note)
{
    PrinterProfile p;
    p.id = id; p.manufacturer = "Bambu Lab"; p.model = model; p.technology = "FDM";
    p.bedWidthMm = w; p.bedDepthMm = d; p.maxHeightMm = h; p.excluded = std::move(excluded); p.extruders = extruders;
    p.materialHandling = handling; p.exportAdapter = "bambu-3mf"; p.exportNotes = kBambuAdapterNotes;
    p.sourceName = kBambuSourceName; p.sourceUrl = kBambuSourceUrl; p.sourceVersion = kBambuSourceVersion;
    p.builtIn = true;
    p.exportNotes += juce::String(" ") + note;
    return p;
}
}

std::vector<PrinterProfile> builtInPrinters()
{
    std::vector<PrinterProfile> list;
    list.push_back(bambu("bambu-p2s", "P2S", 256, 256, 256, {}, 1,
                         "Single direct-drive extruder (variants: Standard, High Flow, E3D High Flow per the slicer profile); AMS multi-spool feeding and an external spool are supported by the printer family.",
                         "Profile: printable_height 256, bed_exclude_area empty, bed 256 x 256 (inherited from the common Bambu profile; build volume 256 x 256 x 256 mm also stated on wiki.bambulab.com/en/p2s/manual/p2s-faq)."));
    list.push_back(bambu("bambu-p1s", "P1S", 256, 256, 256, { { 0, 0, 18, 28 } }, 1,
                         "Single direct-drive extruder; AMS multi-spool feeding and an external spool are supported by the printer family.",
                         "Profile: bed_exclude_area is the 18 x 28 mm front-left corner. The 256 mm height is from published specifications (third-party listings), not stated in the profile file: verify."));
    list.push_back(bambu("bambu-x1c", "X1 Carbon", 256, 256, 256, { { 0, 0, 18, 28 } }, 1,
                         "Single direct-drive extruder; AMS multi-spool feeding and an external spool are supported by the printer family.",
                         "Profile: bed_exclude_area is the 18 x 28 mm front-left corner. The 256 mm height is from published specifications (third-party listings), not stated in the profile file: verify."));
    list.push_back(bambu("bambu-a1", "A1", 256, 256, 256, {}, 1,
                         "Single direct-drive extruder; AMS lite multi-spool feeding and an external spool are supported by the printer family.",
                         "Profile: printable_height 256, bed_exclude_area empty, bed 256 x 256 (inherited from the common Bambu profile)."));
    list.push_back(bambu("bambu-a1-mini", "A1 mini", 180, 180, 180, {}, 1,
                         "Single direct-drive extruder; AMS lite multi-spool feeding and an external spool are supported by the printer family.",
                         "Profile: printable_area 180 x 180, printable_height 180, bed_exclude_area empty."));
    // H2D: two nozzles over a 350 x 320 bed; each nozzle reaches only part of it (profile extruder_printable_area). The usable region here is
    // the area both nozzles can reach, so a part can be printed with either; the slicer may allow wider areas for one nozzle.
    list.push_back(bambu("bambu-h2d", "H2D", 350, 320, 325, { { 0, 0, 25, 320 }, { 325, 0, 350, 320 } }, 2,
                         "Two direct-drive nozzles (left and right) with AMS multi-spool feeding supported by the printer family.",
                         "Profile: printable_area 350 x 320, printable_height 325 (common H2 profile), extruder_printable_area 0..325 and 25..350 (X). Restricted areas here are the strips outside the overlap of the two nozzles' reach (x < 25 and x > 325): conservative, derived from the profile."));
    return list;
}

namespace
{
juce::var rectToVar(const Rect& r) { juce::Array<juce::var> a; a.add(r.x0); a.add(r.y0); a.add(r.x1); a.add(r.y1); return a; }
bool rectFromVar(const juce::var& v, Rect& r) { const auto* a = v.getArray(); if (a == nullptr || a->size() != 4) return false; r = { (double) (*a)[0], (double) (*a)[1], (double) (*a)[2], (double) (*a)[3] }; return true; }
}

juce::var printerToJson(const PrinterProfile& p)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("id", p.id); o->setProperty("manufacturer", p.manufacturer); o->setProperty("model", p.model); o->setProperty("technology", p.technology);
    o->setProperty("bedWidthMm", p.bedWidthMm); o->setProperty("bedDepthMm", p.bedDepthMm); o->setProperty("maxHeightMm", p.maxHeightMm);
    juce::Array<juce::var> excluded; for (const auto& r : p.excluded) excluded.add(rectToVar(r));
    o->setProperty("excluded", excluded);
    o->setProperty("extruders", p.extruders); o->setProperty("materialHandling", p.materialHandling);
    o->setProperty("exportAdapter", p.exportAdapter); o->setProperty("exportNotes", p.exportNotes);
    o->setProperty("sourceName", p.sourceName); o->setProperty("sourceUrl", p.sourceUrl); o->setProperty("sourceVersion", p.sourceVersion);
    o->setProperty("builtIn", p.builtIn);
    return juce::var(o);
}

bool validatePrinter(const PrinterProfile& p, juce::String& error)
{
    if (p.id.isEmpty() || !p.id.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")) { error = "A printer profile needs an id of letters, digits, '-', '_' or '.'."; return false; }
    if (p.model.trim().isEmpty()) { error = "A printer profile needs a model name."; return false; }
    for (double v : { p.bedWidthMm, p.bedDepthMm, p.maxHeightMm })
        if (!std::isfinite(v) || v <= 0.0 || v > 5000.0) { error = "Bed width, depth and maximum height must be between 0 and 5000 mm."; return false; }
    if (p.extruders < 1 || p.extruders > 16) { error = "Extruders must be 1 to 16."; return false; }
    for (const auto& r : p.excluded)
        if (!(r.x1 > r.x0 && r.y1 > r.y0) || r.x0 < -kEps || r.y0 < -kEps || r.x1 > p.bedWidthMm + kEps || r.y1 > p.bedDepthMm + kEps) { error = "Each restricted area must be a rectangle inside the bed."; return false; }
    return true;
}

bool printerFromJson(const juce::var& json, PrinterProfile& p, juce::String& error)
{
    if (!json.isObject()) { error = "A printer profile must be an object."; return false; }
    p = {};
    p.id = json["id"].toString(); p.manufacturer = json["manufacturer"].toString(); p.model = json["model"].toString();
    if (json.hasProperty("technology")) p.technology = json["technology"].toString();
    p.bedWidthMm = json["bedWidthMm"]; p.bedDepthMm = json["bedDepthMm"]; p.maxHeightMm = json["maxHeightMm"];
    if (const auto* list = json["excluded"].getArray()) for (const auto& v : *list) { Rect r; if (!rectFromVar(v, r)) { error = "A restricted area must be [x0, y0, x1, y1]."; return false; } p.excluded.push_back(r); }
    if (json.hasProperty("extruders")) p.extruders = json["extruders"];
    p.materialHandling = json["materialHandling"].toString(); p.exportAdapter = json["exportAdapter"].toString(); p.exportNotes = json["exportNotes"].toString();
    p.sourceName = json["sourceName"].toString(); p.sourceUrl = json["sourceUrl"].toString(); p.sourceVersion = json["sourceVersion"].toString();
    p.builtIn = false;
    return validatePrinter(p, error);
}

juce::File PrinterCatalog::defaultUserFile() { return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("DjehutiCAD").getChildFile("printer-profiles.json"); }

PrinterCatalog::PrinterCatalog(juce::File userFile) : file(std::move(userFile)) { load(); }

void PrinterCatalog::load()
{
    profiles = builtInPrinters();
    if (file == juce::File() || !file.existsAsFile()) return;
    const auto root = juce::JSON::parse(file.loadFileAsString());
    if (const auto* list = root["printers"].getArray())
        for (const auto& item : *list)
        {
            PrinterProfile p; juce::String ignored;
            if (printerFromJson(item, p, ignored) && find(p.id) == nullptr) profiles.push_back(p);
        }
}

const PrinterProfile* PrinterCatalog::find(const juce::String& id) const { for (const auto& p : profiles) if (p.id == id) return &p; return nullptr; }

bool PrinterCatalog::save(const PrinterProfile& custom, juce::String& error)
{
    auto copy = custom; copy.builtIn = false;
    if (!validatePrinter(copy, error)) return false;
    if (const auto* existing = find(copy.id); existing != nullptr && existing->builtIn) { error = "\"" + copy.id + "\" is a built-in profile. Save your changes under a new id."; return false; }
    for (auto& p : profiles) if (p.id == copy.id) { p = copy; goto write; }
    profiles.push_back(copy);
write:
    if (file == juce::File()) return true;
    juce::Array<juce::var> list; for (const auto& p : profiles) if (!p.builtIn) list.add(printerToJson(p));
    auto* root = new juce::DynamicObject(); root->setProperty("schemaVersion", 1); root->setProperty("printers", list);
    if (!file.getParentDirectory().createDirectory().wasOk() || !file.replaceWithText(juce::JSON::toString(juce::var(root), false))) { error = "Could not write " + file.getFullPathName(); return false; }
    return true;
}

bool PrinterCatalog::remove(const juce::String& id, juce::String& error)
{
    const auto* existing = find(id);
    if (existing == nullptr) { error = "Unknown printer profile " + id; return false; }
    if (existing->builtIn) { error = "Built-in profiles cannot be deleted."; return false; }
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(), [&](const PrinterProfile& p) { return p.id == id; }), profiles.end());
    if (file == juce::File()) return true;
    juce::Array<juce::var> list; for (const auto& p : profiles) if (!p.builtIn) list.add(printerToJson(p));
    auto* root = new juce::DynamicObject(); root->setProperty("schemaVersion", 1); root->setProperty("printers", list);
    return file.replaceWithText(juce::JSON::toString(juce::var(root), false));
}

// ---------------- Document record JSON ----------------
juce::var toJson(const ManufacturingData& data)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("schemaVersion", ManufacturingData::kSchemaVersion);
    auto* appearance = new juce::DynamicObject();
    for (const auto& [id, argb] : data.appearance) appearance->setProperty(id, colourToHex(argb));
    root->setProperty("appearance", juce::var(appearance));
    const auto& l = data.layout;
    auto* layout = new juce::DynamicObject();
    layout->setProperty("printerId", l.printerId); layout->setProperty("spacingMm", l.spacingMm); layout->setProperty("snapMm", l.snapMm); layout->setProperty("nextNumber", l.nextNumber);
    juce::Array<juce::var> plates, parts, items;
    for (const auto& p : l.plates) { auto* o = new juce::DynamicObject(); o->setProperty("id", p.id); o->setProperty("name", p.name); if (p.surfaceId.isNotEmpty()) o->setProperty("surface", p.surfaceId); plates.add(juce::var(o)); }
    layout->setProperty("units", l.displayUnit); layout->setProperty("grid", l.showGrid); layout->setProperty("cards", l.showCards);
    if (l.sourcesChosen) layout->setProperty("sourcesChosen", true);
    if (l.filamentMap.isNotEmpty()) layout->setProperty("filamentMap", l.filamentMap);
    juce::Array<juce::var> surfaces;
    for (const auto& s : l.customSurfaces)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", s.id); o->setProperty("name", s.name);
        for (const auto& [key, text] : { std::pair<const char*, const juce::String&> { "manufacturer", s.manufacturer }, { "material", s.material }, { "compatible", s.compatibleMaterials } }) if (text.isNotEmpty()) o->setProperty(key, text);
        if (s.tempMinC > 0.0) o->setProperty("tempMinC", s.tempMinC);
        if (s.tempMaxC > 0.0) o->setProperty("tempMaxC", s.tempMaxC);
        if (s.usableWidthMm > 0.0) o->setProperty("usableWidthMm", s.usableWidthMm);
        if (s.usableDepthMm > 0.0) o->setProperty("usableDepthMm", s.usableDepthMm);
        surfaces.add(juce::var(o));
    }
    layout->setProperty("surfaces", surfaces);
    for (const auto& p : l.parts)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("partId", p.partId); o->setProperty("orientX", p.orientX); o->setProperty("orientY", p.orientY);
        if (p.colourOverride.has_value()) o->setProperty("colour", colourToHex(*p.colourOverride));
        if (p.name.isNotEmpty()) o->setProperty("name", p.name);
        parts.add(juce::var(o));
    }
    for (const auto& i : l.items)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", i.id); o->setProperty("partId", i.partId); o->setProperty("plateId", i.plateId);
        o->setProperty("x", i.x); o->setProperty("y", i.y); o->setProperty("rotZ", i.rotZ);
        if (i.rotX != 0.0) o->setProperty("rotX", i.rotX);
        if (i.rotY != 0.0) o->setProperty("rotY", i.rotY);
        if (i.z != 0.0) o->setProperty("z", i.z);
        items.add(juce::var(o));
    }
    layout->setProperty("plates", plates); layout->setProperty("parts", parts); layout->setProperty("items", items);
    root->setProperty("layout", juce::var(layout));
    return juce::var(root);
}

bool fromJson(const juce::var& json, ManufacturingData& data, juce::String& error)
{
    data = {};
    if (!json.isObject()) { error = "The manufacturing record is not an object."; return false; }
    const int version = json["schemaVersion"];
    if (version < 1 || version > ManufacturingData::kSchemaVersion) { error = "The manufacturing record uses schema version " + juce::String(version) + ", which this build cannot read."; return false; }
    if (const auto* appearance = json["appearance"].getDynamicObject())
        for (const auto& property : appearance->getProperties())
        {
            juce::uint32 argb = 0;
            if (!colourFromText(property.value.toString(), argb)) { error = "Invalid appearance colour for " + property.name.toString(); return false; }
            data.appearance[property.name.toString()] = argb;
        }
    const auto& l = json["layout"];
    auto& out = data.layout;
    out.printerId = l["printerId"].toString();
    if (l.hasProperty("spacingMm")) out.spacingMm = l["spacingMm"];
    if (l.hasProperty("snapMm")) out.snapMm = l["snapMm"];
    if (l.hasProperty("nextNumber")) out.nextNumber = l["nextNumber"];
    if (const auto* list = l["plates"].getArray()) for (const auto& v : *list) out.plates.push_back({ v["id"].toString(), v["name"].toString(), v["surface"].toString() });
    // Older projects have none of these: millimetres, grid and cards on, no custom surfaces.
    if (l.hasProperty("units")) { const auto u = l["units"].toString(); if (u != "mm" && u != "in") { error = "Unknown display unit '" + u + "' in the layout."; return false; } out.displayUnit = u; }
    if (l.hasProperty("grid")) out.showGrid = (bool) l["grid"];
    if (l.hasProperty("cards")) out.showCards = (bool) l["cards"];
    if (l.hasProperty("sourcesChosen")) out.sourcesChosen = (bool) l["sourcesChosen"];
    if (l.hasProperty("filamentMap")) out.filamentMap = l["filamentMap"].toString();
    if (const auto* list = l["surfaces"].getArray())
        for (const auto& v : *list)
        {
            BuildSurface s; s.id = v["id"].toString(); s.name = v["name"].toString(); s.manufacturer = v["manufacturer"].toString(); s.material = v["material"].toString(); s.compatibleMaterials = v["compatible"].toString();
            s.tempMinC = v["tempMinC"]; s.tempMaxC = v["tempMaxC"]; s.usableWidthMm = v["usableWidthMm"]; s.usableDepthMm = v["usableDepthMm"];
            if (s.id.isEmpty() || s.name.isEmpty()) { error = "A custom build surface needs an id and a name."; return false; }
            out.customSurfaces.push_back(s);
        }
    if (const auto* list = l["parts"].getArray())
        for (const auto& v : *list)
        {
            LayoutPart p; p.partId = v["partId"].toString(); p.orientX = (double) v["orientX"]; p.orientY = (double) v["orientY"];
            if (v.hasProperty("name")) p.name = v["name"].toString();
            if (v.hasProperty("colour")) { juce::uint32 argb = 0; if (!colourFromText(v["colour"].toString(), argb)) { error = "Invalid colour override for " + p.partId; return false; } p.colourOverride = argb; }
            out.parts.push_back(p);
        }
    if (const auto* list = l["items"].getArray())
        for (const auto& v : *list)
            out.items.push_back({ v["id"].toString(), v["partId"].toString(), v["plateId"].toString(), v["x"], v["y"], v["rotZ"],
                                  v.hasProperty("rotX") ? (double) v["rotX"] : 0.0, v.hasProperty("rotY") ? (double) v["rotY"] : 0.0, v.hasProperty("z") ? (double) v["z"] : 0.0 });
    std::set<juce::String> plateIds, itemIds, partIds;
    for (const auto& p : out.plates) if (p.id.isEmpty() || !plateIds.insert(p.id).second) { error = "Duplicate or empty plate id in the layout."; return false; }
    for (const auto& p : out.parts) if (p.partId.isEmpty() || !partIds.insert(p.partId).second) { error = "Duplicate or empty part id in the layout."; return false; }
    for (const auto& i : out.items)
    {
        if (i.id.isEmpty() || !itemIds.insert(i.id).second) { error = "Duplicate or empty item id in the layout."; return false; }
        if (plateIds.count(i.plateId) == 0 || partIds.count(i.partId) == 0) { error = "Layout item " + i.id + " refers to a missing plate or part."; return false; }
        if (!std::isfinite(i.x) || !std::isfinite(i.y) || !std::isfinite(i.rotZ) || !std::isfinite(i.rotX) || !std::isfinite(i.rotY) || !std::isfinite(i.z)) { error = "Layout item " + i.id + " has a non-finite pose."; return false; }
    }
    return true;
}

// ---------------- Build surfaces and display units ----------------
const BuildSurface* Layout::findCustomSurface(const juce::String& id) const { for (const auto& s : customSurfaces) if (s.id == id) return &s; return nullptr; }

std::vector<BuildSurface> builtInSurfaces(const PrinterProfile& printer)
{
    std::vector<BuildSurface> out;
    if (printer.exportAdapter != "bambu-3mf") return out;
    // The surface choices Bambu Studio offers for its printers (the bed_type setting). Bambu's machine profiles publish no
    // per-surface size, material or temperature, so those stay unspecified here rather than being guessed.
    for (const char* name : { "Cool Plate", "Engineering Plate", "High Temp Plate", "Textured PEI Plate" })
    {
        BuildSurface s; s.name = name; s.id = "bambu-" + juce::String(name).toLowerCase().replaceCharacter(' ', '-'); s.manufacturer = "Bambu Lab";
        s.sourceName = "Bambu Studio bed_type setting (surface name only; no size or temperature published in the machine profiles)"; s.builtIn = true;
        out.push_back(s);
    }
    return out;
}

const BuildSurface* surfaceOf(const Layout& layout, const juce::String& plateId, const PrinterProfile& printer, std::vector<BuildSurface>& storage)
{
    const auto* plate = layout.findPlate(plateId);
    if (plate == nullptr || plate->surfaceId.isEmpty()) return nullptr;
    if (const auto* custom = layout.findCustomSurface(plate->surfaceId)) return custom;
    storage = builtInSurfaces(printer);
    for (const auto& s : storage) if (s.id == plate->surfaceId) return &s;
    return nullptr;
}

std::pair<double, double> usableArea(const BuildSurface* surface, const PrinterProfile& printer)
{
    const double w = surface != nullptr && surface->usableWidthMm > 0.0 ? std::min(surface->usableWidthMm, printer.bedWidthMm) : printer.bedWidthMm;
    const double d = surface != nullptr && surface->usableDepthMm > 0.0 ? std::min(surface->usableDepthMm, printer.bedDepthMm) : printer.bedDepthMm;
    return { w, d };
}

bool isInches(const Layout& layout) { return layout.displayUnit == "in"; }
double toDisplay(double mm, const Layout& layout) { return isInches(layout) ? mm / 25.4 : mm; }
double fromDisplay(double value, const Layout& layout) { return isInches(layout) ? value * 25.4 : value; }
juce::String unitSuffix(const Layout& layout) { return isInches(layout) ? "in" : "mm"; }
juce::String formatNumber(double mm, const Layout& layout)
{
    const auto text = juce::String(toDisplay(mm, layout), isInches(layout) ? 3 : 2);
    return text.contains(".") ? text.trimCharactersAtEnd("0").trimCharactersAtEnd(".") : text;   // only fractional zeros go
}
juce::String formatLength(double mm, const Layout& layout) { return formatNumber(mm, layout) + " " + unitSuffix(layout); }
GridSteps gridSteps(const Layout& layout) { return isInches(layout) ? GridSteps { 2.54, 25.4, 127.0 } : GridSteps { 1.0, 10.0, 50.0 }; }

// ---------------- Geometry ----------------
namespace
{
std::vector<Pt> convexHull(std::vector<Pt> pts)
{
    std::sort(pts.begin(), pts.end(), [](const Pt& a, const Pt& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    pts.erase(std::unique(pts.begin(), pts.end(), [](const Pt& a, const Pt& b) { return std::abs(a.x - b.x) < 1e-9 && std::abs(a.y - b.y) < 1e-9; }), pts.end());
    if (pts.size() < 3) return pts;
    const auto cross = [](const Pt& o, const Pt& a, const Pt& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<Pt> hull(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) { while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k; hull[k++] = pts[i]; }
    for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i) { while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k; hull[k++] = pts[i - 1]; }
    hull.resize(k - 1);
    return hull;   // counter-clockwise
}

gp_Trsf rotation(char axis, double degrees)
{
    gp_Trsf t;
    if (std::abs(std::fmod(degrees, 360.0)) < 1e-12) return t;
    const gp_Dir d = axis == 'x' ? gp_Dir(1, 0, 0) : axis == 'y' ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1);
    t.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), d), degrees * kPi / 180.0);
    return t;
}

gp_Trsf orientTrsf(double ox, double oy)
{
    gp_Trsf t = rotation('y', oy);
    t.Multiply(rotation('x', ox));   // X first, then Y
    return t;
}

std::vector<Pt> turned(const std::vector<Pt>& hull, double degrees)
{
    const double c = std::cos(degrees * kPi / 180.0), s = std::sin(degrees * kPi / 180.0);
    std::vector<Pt> out; out.reserve(hull.size());
    for (const auto& p : hull) out.push_back({ p.x * c - p.y * s, p.x * s + p.y * c });
    return out;
}

Pt centreOf(const Rect& r) { return { 0.5 * (r.x0 + r.x1), 0.5 * (r.y0 + r.y1) }; }

// Separating-axis test with margin: true when some edge normal separates the convex polygons by at least gap.
bool separated(const std::vector<Pt>& a, const std::vector<Pt>& b, double gap)
{
    // Each polygon's outward edge normals against the other polygon.
    const auto oneWay = [&](const std::vector<Pt>& owner, const std::vector<Pt>& other)
    {
        const size_t n = owner.size();
        for (size_t i = 0; i < n; ++i)
        {
            const Pt& p = owner[i]; const Pt& q = owner[(i + 1) % n];
            double nx = q.y - p.y, ny = p.x - q.x;
            const double len = std::hypot(nx, ny);
            if (len < 1e-12) continue;
            nx /= len; ny /= len;
            double ownerMax = -1e300, otherMin = 1e300;
            for (const auto& v : owner) ownerMax = std::max(ownerMax, v.x * nx + v.y * ny);
            for (const auto& v : other) otherMin = std::min(otherMin, v.x * nx + v.y * ny);
            if (otherMin - ownerMax >= gap) return true;
        }
        return false;
    };
    return oneWay(a, b) || oneWay(b, a);
}

std::vector<Pt> rectPolygon(const Rect& r) { return { { r.x0, r.y0 }, { r.x1, r.y0 }, { r.x1, r.y1 }, { r.x0, r.y1 } }; }
}

Rect boundsOf(const std::vector<Pt>& poly)
{
    Rect r { 1e300, 1e300, -1e300, -1e300 };
    for (const auto& p : poly) { r.x0 = std::min(r.x0, p.x); r.y0 = std::min(r.y0, p.y); r.x1 = std::max(r.x1, p.x); r.y1 = std::max(r.y1, p.y); }
    return r;
}

double hullArea(const std::vector<Pt>& poly)
{
    double a = 0.0;
    for (size_t i = 0; i < poly.size(); ++i) { const auto& p = poly[i]; const auto& q = poly[(i + 1) % poly.size()]; a += p.x * q.y - q.x * p.y; }
    return std::abs(a) * 0.5;
}

namespace
{
// Copies the planned parts into placed, measured geometry (the live document is untouched).
// A body made from another (a cut, a fillet, a Boolean) keeps that body's material when it has none of its own: the assignment stays on the body it was made on
// when the model is edited into a new one. Only the body that is modified counts (a Boolean's first operand, a cut or fillet's target), never a tool body.
juce::String inheritedMaterialName(const CadDocument& document, const juce::String& sourceId, juce::String& from)
{
    juce::String id = sourceId;
    if (const auto* instance = document.mechanicsData().findInstance(id)) id = instance->featureId;
    const auto& materials = document.materialsData();
    for (int depth = 0; depth < 64; ++depth)
    {
        const auto* feature = document.find(id); if (feature == nullptr) return {};
        const auto base = feature->firstOperand.isNotEmpty() ? feature->firstOperand : feature->targetFeatureId;
        if (base.isEmpty() || base == id) return {};
        const auto* ancestor = document.find(base); if (ancestor == nullptr) return {};
        if (const auto* assignment = materials.assignmentFor(base))
            if (const auto* material = materials.find(assignment->materialId)) { from = ancestor->name; return material->name; }
        id = base;
    }
    return {};
}

bool appendPlanned(const CadDocument& document, const CadExportPlan& plan, Geometry& geometry, juce::String& error)
{
    const auto& appearance = document.manufacturingData().appearance;
    for (const auto& part : plan.parts)
    {
        const CadExportSource* source = nullptr;
        for (const auto& s : plan.sources) if (s.id == part.sourceId) source = &s;
        if (source == nullptr) continue;
        PartGeometry g;
        g.partId = part.id; g.name = part.name; g.materialName = part.materialName;
        if (g.materialName.isEmpty()) g.materialName = inheritedMaterialName(document, part.sourceId, g.materialFrom);
        if (const auto found = appearance.find(part.sourceId); found != appearance.end()) g.cadColour = found->second;
        BRepBuilderAPI_Transform placed(source->shape, part.placement, Standard_True);   // copy; the live document is untouched
        g.shape = placed.Shape();
        BRepMesh_IncrementalMesh mesher(g.shape, 0.3, Standard_False, 0.5, Standard_False);
        for (TopExp_Explorer faces(g.shape, TopAbs_FACE); faces.More(); faces.Next())
        {
            TopLoc_Location location;
            const auto triangulation = BRep_Tool::Triangulation(TopoDS::Face(faces.Current()), location);
            if (triangulation.IsNull()) continue;
            const gp_Trsf transform = location.Transformation();
            for (int i = 1; i <= triangulation->NbNodes(); ++i) g.points.push_back(triangulation->Node(i).Transformed(transform));
        }
        if (g.points.empty()) { error = part.name + " has no mesh to measure."; return false; }
        geometry[g.partId] = std::move(g);
    }
    return true;
}

bool solidBody(const CadFeature& f) { return f.type != "sketch" && !f.shape.IsNull() && TopExp_Explorer(f.shape, TopAbs_SOLID).More(); }

// Does feature f take body `id` as an input (consume it)? The lettering solid of an inlay is its own part, not a consumer of the recess.
bool takesInput(const CadFeature& f, const juce::String& id)
{
    if (f.id == id) return false;
    if (f.type == "text" && f.modeling["operation"].toString() == "inlay_body") return false;
    if (f.firstOperand == id || f.secondOperand == id || f.targetFeatureId == id) return true;
    if (replicationDependencies(f.replication).contains(id)) return true;
    return modelingDependencies(f.modeling).contains(id);
}

std::vector<const CadFeature*> consumersOf(const CadDocument& document, const juce::String& id)
{
    std::vector<const CadFeature*> found;
    for (const auto& f : document.features()) if (solidBody(f) && takesInput(f, id)) found.push_back(&f);
    return found;
}
}

bool extractParts(const CadDocument& document, Geometry& geometry, juce::String& error)
{
    geometry.clear();
    CadExportSettings settings; settings.format = CadExportFormat::step;   // no output: parts and bounds only
    CadExportPlan plan;
    if (!exporting::plan(document, settings, plan, error)) return false;
    return appendPlanned(document, plan, geometry, error);
}

std::vector<SourceInfo> listSources(const CadDocument& document)
{
    std::vector<SourceInfo> out;
    std::map<juce::String, std::vector<const CadMechanicalInstance*>> instancesOf;
    for (const auto& instance : document.mechanicsData().instances) instancesOf[instance.featureId].push_back(&instance);
    for (const auto& f : document.features())
    {
        if (!solidBody(f)) continue;
        const auto consumers = consumersOf(document, f.id);
        juce::String kind = !consumers.empty() ? "intermediate" : f.visible ? "finished" : "hidden", note;
        if (!consumers.empty()) { juce::StringArray names; for (const auto* c : consumers) names.add(c->name); note = "Input to " + names.joinIntoString(", "); if (!f.visible) note += " (hidden)"; }
        else if (!f.visible) note = "Hidden in the CAD workspace";
        const auto found = instancesOf.find(f.id);
        if (found == instancesOf.end()) { out.push_back({ f.id, f.name, kind, note, false }); continue; }
        for (const auto* instance : found->second) out.push_back({ instance->id, instance->name + " (" + f.name + ")", kind, note, true });
    }
    return out;
}

std::vector<juce::String> defaultSources(const CadDocument& document)
{
    std::vector<juce::String> ids;
    for (const auto& s : listSources(document)) if (s.kind == "finished") ids.push_back(s.id);
    return ids;
}

std::vector<SourceState> resolveSources(const CadDocument& document, const std::vector<juce::String>& ids)
{
    std::vector<SourceState> out;
    for (const auto& id : ids)
    {
        SourceState s; s.id = id; s.resolvedId = id; s.state = "ok";
        if (const auto* instance = document.mechanicsData().findInstance(id))
        {
            const auto* f = document.find(instance->featureId);
            s.name = instance->name;
            if (f == nullptr || !solidBody(*f)) { s.state = "missing"; s.message = instance->name + " has no solid body any more."; }
            out.push_back(s); continue;
        }
        const auto* f = document.find(id);
        if (f == nullptr) { s.state = "missing"; s.name = id; s.message = "The CAD body " + id + " was deleted from the model. Remove it from the layout or choose another source."; out.push_back(s); continue; }
        s.name = f->name;
        if (!solidBody(*f)) { s.state = "notSolid"; s.message = f->name + " has no solid geometry (it may have failed to rebuild)."; out.push_back(s); continue; }
        // A body that is hidden because other features consumed it stands for what was made from it.
        const CadFeature* current = f; std::set<juce::String> seen { f->id };
        while (!current->visible)
        {
            const auto consumers = consumersOf(document, current->id);
            if (consumers.empty()) break;
            if (consumers.size() > 1)
            {
                juce::StringArray names; for (const auto* c : consumers) names.add(c->name);
                s.state = "ambiguous"; s.message = f->name + " was used to make " + names.joinIntoString(" and ") + ". Choose which one to manufacture.";
                break;
            }
            current = consumers.front();
            if (!seen.insert(current->id).second) break;
        }
        if (s.state == "ok" && current != f)
        {
            s.state = "replaced"; s.resolvedId = current->id;
            s.message = f->name + " was used to make " + current->name + "; the layout now follows " + current->name + ".";
        }
        out.push_back(s);
    }
    return out;
}

bool extractSources(const CadDocument& document, const std::vector<juce::String>& ids, Geometry& geometry, std::vector<SourceProblem>& problems)
{
    geometry.clear(); problems.clear();
    for (const auto& id : ids)
    {
        CadExportSettings settings; settings.format = CadExportFormat::step; settings.partIds.add(id); settings.includeHidden = true;
        CadExportPlan plan; juce::String error;
        if (!exporting::plan(document, settings, plan, error) || !appendPlanned(document, plan, geometry, error)) problems.push_back({ id, error });
    }
    return true;
}

bool relinkSource(Layout& layout, const juce::String& oldId, const juce::String& newId)
{
    if (oldId == newId) return false;
    bool changed = false;
    const bool exists = layout.findPart(newId) != nullptr;
    for (auto& item : layout.items) if (item.partId == oldId) { item.partId = newId; changed = true; }
    if (auto* part = layout.findPart(oldId))
    {
        if (exists) layout.parts.erase(std::remove_if(layout.parts.begin(), layout.parts.end(), [&](const LayoutPart& p) { return &p == part; }), layout.parts.end());
        else part->partId = newId;
        changed = true;
    }
    return changed;
}

SourceChange applySources(Layout& layout, const std::vector<juce::String>& ids, const Geometry& geometry, const PrinterProfile& printer)
{
    SourceChange change; layout.sourcesChosen = true;
    std::set<juce::String> wanted(ids.begin(), ids.end());
    std::vector<juce::String> leaving;
    for (const auto& p : layout.parts) if (wanted.count(p.partId) == 0) leaving.push_back(p.partId);
    for (const auto& id : leaving)
    {
        layout.items.erase(std::remove_if(layout.items.begin(), layout.items.end(), [&](const LayoutItem& i) { return i.partId == id; }), layout.items.end());
        layout.parts.erase(std::remove_if(layout.parts.begin(), layout.parts.end(), [&](const LayoutPart& p) { return p.partId == id; }), layout.parts.end());
        ++change.removed;
    }
    if (layout.plates.empty()) addPlate(layout);
    for (const auto& id : ids)
        if (layout.findPart(id) == nullptr)
        {
            layout.parts.push_back({ id, 0, 0, std::nullopt });
            layout.items.push_back({ "copy-" + juce::String(layout.nextNumber++), id, layout.plates.front().id, 0.0, 0.0, 0.0 });   // the same id scheme as newItemId
            ++change.added;
        }
    if (change.added > 0) arrange(layout, geometry, printer, true);
    return change;
}

gp_Trsf rotationTrsf(const Rotation& r)
{
    gp_Trsf t = rotation('z', r.z);
    t.Multiply(orientTrsf(r.x, r.y));   // X first, then Y, then Z
    return t;
}

Rotation decomposeRotation(const gp_Trsf& trsf)
{
    // R = Rz(c) Ry(b) Rx(a):  m31 = -sin b, m32 = cos b sin a, m33 = cos b cos a, m21 = sin c cos b, m11 = cos c cos b.
    const auto m = trsf.VectorialPart();
    Rotation out;
    const double sinB = juce::jlimit(-1.0, 1.0, -m.Value(3, 1)), b = std::asin(sinB);
    if (std::abs(std::cos(b)) > 1e-9) { out.x = std::atan2(m.Value(3, 2), m.Value(3, 3)); out.z = std::atan2(m.Value(2, 1), m.Value(1, 1)); }
    else { out.x = std::atan2(-m.Value(2, 3), m.Value(2, 2)); out.z = 0.0; }   // looking straight up or down: the turns about X and Z are the same axis
    out.y = b;
    const auto degrees = [](double radians) { double d = radians * 180.0 / kPi; if (std::abs(d) < 1e-9) d = 0.0; return d; };
    out.x = degrees(out.x); out.y = degrees(out.y); out.z = degrees(out.z);
    return out;
}

Rotation rotationOf(const LayoutPart& part, const LayoutItem& item) { return { part.orientX + item.rotX, part.orientY + item.rotY, item.rotZ }; }

OrientedPart orient(const PartGeometry& part, double ox, double oy)
{
    const gp_Trsf t = orientTrsf(ox, oy);
    OrientedPart out; out.zMin = 1e300; out.zMax = -1e300;
    std::vector<Pt> pts; pts.reserve(part.points.size());
    for (const auto& p : part.points) { const auto q = p.Transformed(t); pts.push_back({ q.X(), q.Y() }); out.zMin = std::min(out.zMin, q.Z()); out.zMax = std::max(out.zMax, q.Z()); }
    out.hull = convexHull(std::move(pts));
    // The lowest and highest points from the exact solid, not the display mesh, so a tilted curved part touches the plate where it really does.
    if (!part.shape.IsNull())
    {
        try
        {
            const auto turnedShape = BRepBuilderAPI_Transform(part.shape, t, Standard_True).Shape();
            Bnd_Box box; BRepBndLib::AddOptimal(turnedShape, box, Standard_False, Standard_False);
            if (!box.IsVoid()) { double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1); out.zMin = z0; out.zMax = z1; }
        }
        catch (const Standard_Failure&) {}
    }
    return out;
}

OrientedPart orientItem(const PartGeometry& part, const LayoutPart& lp, const LayoutItem& item)
{
    const auto r = rotationOf(lp, item);
    return orient(part, r.x, r.y);
}

std::vector<Pt> footprint(const OrientedPart& part, const LayoutItem& item)
{
    auto poly = turned(part.hull, item.rotZ);
    const auto c = centreOf(boundsOf(poly));
    for (auto& p : poly) { p.x += item.x - c.x; p.y += item.y - c.y; }
    return poly;
}

gp_Trsf itemTransform(const PartGeometry& part, const LayoutPart& lp, const LayoutItem& item)
{
    return itemTransform(orientItem(part, lp, item), lp, item);
}

gp_Trsf itemTransform(const OrientedPart& oriented, const LayoutPart& lp, const LayoutItem& item)
{
    const auto turnedHull = turned(oriented.hull, item.rotZ);
    const auto c = centreOf(boundsOf(turnedHull));
    gp_Trsf move; move.SetTranslation(gp_Vec(item.x - c.x, item.y - c.y, item.z - oriented.zMin));   // lowest point z above the plate
    gp_Trsf t = rotationTrsf(rotationOf(lp, item));
    move.Multiply(t);
    return move;
}

juce::String describeIssues(int issues)
{
    juce::StringArray words;
    if (issues & outsideBed) words.add("outside the build area");
    if (issues & tooTall) words.add("taller than the printer allows");
    if (issues & collides) words.add("overlaps another part");
    if (issues & inRestrictedArea) words.add("in a restricted area");
    if (issues & sourceMissing) words.add("its CAD part no longer exists");
    if (issues & belowPlate) words.add("below the plate surface");
    return words.joinIntoString(", ");
}

std::map<juce::String, int> evaluate(const Layout& layout, const Geometry& geometry, const PrinterProfile& printer)
{
    std::map<juce::String, int> issues;
    std::map<juce::String, OrientedPart> cache;
    std::map<juce::String, std::vector<Pt>> shapes;
    std::map<juce::String, std::pair<double, double>> heights;   // each copy's lowest and highest point above the plate
    for (const auto& item : layout.items)
    {
        int flags = 0;
        const auto found = geometry.find(item.partId); const auto* lp = layout.findPart(item.partId);
        if (found == geometry.end() || lp == nullptr) { issues[item.id] = sourceMissing; continue; }
        const auto rotation = rotationOf(*lp, item);
        const auto key = keyOf(item.partId, rotation.x, rotation.y);
        auto cached = cache.find(key);
        if (cached == cache.end()) cached = cache.emplace(key, orient(found->second, rotation.x, rotation.y)).first;
        const auto& oriented = cached->second;
        const double height = oriented.zMax - oriented.zMin;
        heights[item.id] = { item.z, item.z + height };
        if (item.z + height > printer.maxHeightMm + 1e-6) flags |= tooTall;     // a raised part is checked against the printer's height too
        if (item.z < -1e-6) flags |= belowPlate;                                // the lowest point is under the plate surface
        auto poly = footprint(oriented, item);
        const auto box = boundsOf(poly);
        if (box.x0 < -1e-6 || box.y0 < -1e-6 || box.x1 > printer.bedWidthMm + 1e-6 || box.y1 > printer.bedDepthMm + 1e-6) flags |= outsideBed;
        for (const auto& r : printer.excluded) if (!separated(poly, rectPolygon(r), 0.0)) { flags |= inRestrictedArea; break; }
        shapes[item.id] = std::move(poly);
        issues[item.id] = flags;
    }
    for (size_t i = 0; i < layout.items.size(); ++i)
        for (size_t j = i + 1; j < layout.items.size(); ++j)
        {
            const auto& a = layout.items[i]; const auto& b = layout.items[j];
            if (a.plateId != b.plateId || shapes.count(a.id) == 0 || shapes.count(b.id) == 0) continue;
            const auto ha = heights[a.id], hb = heights[b.id];
            if (ha.second <= hb.first + 1e-6 || hb.second <= ha.first + 1e-6) continue;   // one is entirely above the other: no contact in height
            const auto boxA = boundsOf(shapes[a.id]), boxB = boundsOf(shapes[b.id]);
            if (boxA.x1 <= boxB.x0 || boxB.x1 <= boxA.x0 || boxA.y1 <= boxB.y0 || boxB.y1 <= boxA.y0) continue;
            if (!separated(shapes[a.id], shapes[b.id], 0.0)) { issues[a.id] |= collides; issues[b.id] |= collides; }
        }
    return issues;
}

// ---------------- Layout operations ----------------
juce::String addPlate(Layout& layout, const juce::String& name)
{
    LayoutPlate plate; plate.id = "plate-" + juce::String(layout.nextNumber++);
    plate.name = name.isNotEmpty() ? name : "Plate " + juce::String((int) layout.plates.size() + 1);
    layout.plates.push_back(plate);
    return plate.id;
}

namespace
{
juce::String newItemId(Layout& layout) { return "copy-" + juce::String(layout.nextNumber++); }
}

bool removePlate(Layout& layout, const juce::String& plateId, const juce::String& moveTo, juce::String& error)
{
    if (layout.findPlate(plateId) == nullptr) { error = "Unknown plate " + plateId; return false; }
    if (layout.plates.size() == 1) { error = "A layout needs at least one plate."; return false; }
    bool hasItems = false; for (const auto& i : layout.items) hasItems = hasItems || i.plateId == plateId;
    if (hasItems)
    {
        if (moveTo.isEmpty() || moveTo == plateId || layout.findPlate(moveTo) == nullptr) { error = "That plate holds parts. Choose another plate to move them to, or remove them first."; return false; }
        for (auto& i : layout.items) if (i.plateId == plateId) i.plateId = moveTo;
    }
    layout.plates.erase(std::remove_if(layout.plates.begin(), layout.plates.end(), [&](const LayoutPlate& p) { return p.id == plateId; }), layout.plates.end());
    return true;
}

juce::String duplicatePlate(Layout& layout, const juce::String& plateId, juce::String& error)
{
    const auto* source = layout.findPlate(plateId);
    if (source == nullptr) { error = "Unknown plate " + plateId; return {}; }
    const auto name = source->name + " copy";
    const auto surface = source->surfaceId;
    const auto id = addPlate(layout, name);
    for (auto& p : layout.plates) if (p.id == id) p.surfaceId = surface;   // a copy of a plate keeps its build surface
    std::vector<LayoutItem> copies;
    for (const auto& i : layout.items) if (i.plateId == plateId) { auto c = i; c.plateId = id; copies.push_back(c); }
    for (auto& c : copies) { c.id = newItemId(layout); layout.items.push_back(c); }
    return id;
}

bool setPlateSurface(Layout& layout, const juce::String& plateId, const juce::String& surfaceId, const PrinterProfile& printer, juce::String& error)
{
    for (auto& p : layout.plates) if (p.id == plateId)
    {
        if (surfaceId.isNotEmpty() && layout.findCustomSurface(surfaceId) == nullptr)
        {
            const auto builtIn = builtInSurfaces(printer);
            if (std::none_of(builtIn.begin(), builtIn.end(), [&](const BuildSurface& s) { return s.id == surfaceId; })) { error = "Unknown build surface " + surfaceId; return false; }
        }
        p.surfaceId = surfaceId; return true;
    }
    error = "Unknown plate " + plateId; return false;
}

bool saveCustomSurface(Layout& layout, const BuildSurface& surface, juce::String& error)
{
    if (surface.id.isEmpty() || surface.name.trim().isEmpty()) { error = "A build surface needs a name."; return false; }
    if (surface.id.startsWith("bambu-")) { error = "The id 'bambu-...' is reserved for built-in surfaces."; return false; }
    if (surface.usableWidthMm < 0.0 || surface.usableDepthMm < 0.0 || surface.tempMinC < 0.0 || surface.tempMaxC < surface.tempMinC) { error = "Sizes must not be negative and the maximum temperature must not be below the minimum."; return false; }
    auto stored = surface; stored.builtIn = false; stored.name = surface.name.trim();
    for (auto& s : layout.customSurfaces) if (s.id == stored.id) { s = stored; return true; }
    layout.customSurfaces.push_back(stored); return true;
}

bool setDisplayUnit(Layout& layout, const juce::String& unit, juce::String& error)
{
    if (unit != "mm" && unit != "in") { error = "Display unit must be mm or in."; return false; }
    layout.displayUnit = unit; return true;
}

bool renamePlate(Layout& layout, const juce::String& plateId, const juce::String& name, juce::String& error)
{
    for (auto& p : layout.plates) if (p.id == plateId)
    {
        if (name.trim().isEmpty()) { error = "A plate needs a name."; return false; }
        p.name = name.trim(); return true;
    }
    error = "Unknown plate " + plateId; return false;
}

bool moveItems(Layout& layout, const juce::StringArray& itemIds, const juce::String& plateId, juce::String& error)
{
    if (layout.findPlate(plateId) == nullptr) { error = "Unknown plate " + plateId; return false; }
    for (const auto& id : itemIds) if (layout.findItem(id) == nullptr) { error = "Unknown layout item " + id; return false; }
    for (const auto& id : itemIds) layout.findItem(id)->plateId = plateId;
    return true;
}

bool setQuantity(Layout& layout, const juce::String& partId, int quantity, const juce::String& plateId, juce::String& error)
{
    if (layout.findPart(partId) == nullptr) { error = "Unknown layout part " + partId; return false; }
    if (quantity < 0 || quantity > 999) { error = "Quantity must be 0 to 999."; return false; }
    if (layout.plates.empty()) addPlate(layout);
    auto target = plateId.isNotEmpty() ? plateId : layout.plates.front().id;
    if (layout.findPlate(target) == nullptr) { error = "Unknown plate " + plateId; return false; }
    int have = layout.quantity(partId);
    while (have < quantity) { layout.items.push_back({ newItemId(layout), partId, target, 0.0, 0.0, 0.0 }); ++have; }
    while (have > quantity)
    {
        for (size_t i = layout.items.size(); i-- > 0;) if (layout.items[i].partId == partId) { layout.items.erase(layout.items.begin() + (long) i); break; }
        --have;
    }
    return true;
}

bool setPose(Layout& layout, const juce::String& itemId, double x, double y, double rotZ, juce::String& error)
{
    auto* item = layout.findItem(itemId);
    if (item == nullptr) { error = "Unknown layout item " + itemId; return false; }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(rotZ)) { error = "Position and rotation must be finite numbers."; return false; }
    item->x = x; item->y = y; item->rotZ = std::fmod(rotZ, 360.0);   // z is not part of this call and stays
    return true;
}

bool setPartName(Layout& layout, const juce::String& partId, const juce::String& name, juce::String& error)
{
    auto* part = layout.findPart(partId);
    if (part == nullptr) { error = "Unknown layout part " + partId; return false; }
    if (name.length() > 120) { error = "A part name can have at most 120 characters."; return false; }
    part->name = name.trim();
    return true;
}

int restoreParts(Layout& layout, const juce::String& plateId)
{
    int restored = 0;
    for (const auto& part : layout.parts)
        if (layout.quantity(part.partId) == 0) { juce::String ignored; if (setQuantity(layout, part.partId, 1, plateId, ignored)) ++restored; }
    return restored;
}

namespace
{
double wrap(double degrees)
{
    double d = std::fmod(degrees, 360.0); if (d > 180.0) d -= 360.0; if (d <= -180.0) d += 360.0;
    return std::abs(d) < 1e-9 ? 0.0 : d;
}
}

bool setOrientation(Layout& layout, const juce::String& partId, double ox, double oy, juce::String& error)
{
    auto* part = layout.findPart(partId);
    if (part == nullptr) { error = "Unknown layout part " + partId; return false; }
    if (!std::isfinite(ox) || !std::isfinite(oy)) { error = "Orientation must be finite numbers of degrees."; return false; }
    part->orientX = wrap(ox); part->orientY = wrap(oy);
    return true;
}

bool setPose(Layout& layout, const juce::String& itemId, double x, double y, double z, double rotZ, juce::String& error)
{
    auto* item = layout.findItem(itemId);
    if (item == nullptr) { error = "Unknown layout item " + itemId; return false; }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(rotZ)) { error = "Position and rotation must be finite numbers."; return false; }
    item->x = x; item->y = y; item->z = z; item->rotZ = wrap(rotZ);
    return true;
}

bool setItemRotation(Layout& layout, const juce::StringArray& itemIds, const Rotation& rotation, bool allCopies, juce::String& error)
{
    if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z)) { error = "Rotation must be finite numbers of degrees."; return false; }
    std::set<juce::String> parts;
    for (const auto& id : itemIds)
    {
        auto* item = layout.findItem(id); if (item == nullptr) { error = "Unknown layout item " + id; return false; }
        parts.insert(item->partId);
        if (!allCopies)
        {
            const auto* lp = layout.findPart(item->partId);
            item->rotX = wrap(rotation.x - lp->orientX); item->rotY = wrap(rotation.y - lp->orientY); item->rotZ = wrap(rotation.z);
        }
    }
    if (allCopies)
        for (const auto& partId : parts)
        {
            auto* lp = layout.findPart(partId); lp->orientX = wrap(rotation.x); lp->orientY = wrap(rotation.y);
            for (auto& item : layout.items) if (item.partId == partId) { item.rotX = 0.0; item.rotY = 0.0; item.rotZ = wrap(rotation.z); }
        }
    return true;
}

bool turnItems(Layout& layout, const juce::StringArray& itemIds, char axis, double degrees, bool allCopies, juce::String& error)
{
    if (!std::isfinite(degrees)) { error = "The turn must be a finite number of degrees."; return false; }
    // The lead copy defines the turn; with allCopies the result becomes every copy's orientation.
    Rotation target; bool first = true;
    for (const auto& id : itemIds)
    {
        const auto* item = layout.findItem(id); if (item == nullptr) { error = "Unknown layout item " + id; return false; }
        const auto* lp = layout.findPart(item->partId);
        gp_Trsf turn = rotation(axis, degrees); turn.Multiply(rotationTrsf(rotationOf(*lp, *item)));   // about the fixed plate axis, after the current orientation
        const auto result = decomposeRotation(turn);
        if (allCopies) { if (first) { target = result; first = false; } continue; }
        auto* mutableItem = layout.findItem(id);
        mutableItem->rotX = wrap(result.x - lp->orientX); mutableItem->rotY = wrap(result.y - lp->orientY); mutableItem->rotZ = wrap(result.z);
    }
    if (allCopies && !first) return setItemRotation(layout, itemIds, target, true, error);
    return true;
}

bool resetOrientation(Layout& layout, const juce::StringArray& itemIds, bool allCopies, juce::String& error)
{
    return setItemRotation(layout, itemIds, Rotation {}, allCopies, error);
}

int placeOnPlate(Layout& layout, const juce::StringArray& itemIds)
{
    int moved = 0;
    for (const auto& id : itemIds) if (auto* item = layout.findItem(id)) { if (std::abs(item->z) > 1e-9) ++moved; item->z = 0.0; }
    return moved;
}

Layout createFromParts(const Geometry& geometry, const PrinterProfile& printer)
{
    Layout layout; layout.printerId = printer.id;
    addPlate(layout);
    for (const auto& [id, g] : geometry)
    {
        layout.parts.push_back({ id, 0, 0, std::nullopt });
        layout.items.push_back({ newItemId(layout), id, layout.plates.front().id, 0.0, 0.0, 0.0 });
    }
    arrange(layout, geometry, printer, false);
    return layout;
}

// ---------------- Arrangement ----------------
namespace
{
struct Placed { std::vector<Pt> poly; Rect box; };

struct Candidate { bool found = false; double x = 0, y = 0, rotZ = 0, score = 1e300; };

std::vector<double> candidateRotations(const OrientedPart& part)
{
    std::vector<double> angles { 0, 90, 180, 270 };
    // Turn the longest hull edges onto the X axis: a good fit for elongated and angled parts.
    std::vector<std::pair<double, double>> edges;
    const size_t n = part.hull.size();
    for (size_t i = 0; i < n && n >= 3; ++i)
    {
        const auto& p = part.hull[i]; const auto& q = part.hull[(i + 1) % n];
        edges.push_back({ std::hypot(q.x - p.x, q.y - p.y), -std::atan2(q.y - p.y, q.x - p.x) * 180.0 / kPi });
    }
    std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < edges.size() && i < 6; ++i)
    {
        double a = std::fmod(edges[i].second + 360.0, 360.0);
        bool duplicate = false; for (double e : angles) duplicate = duplicate || std::abs(e - a) < 1.0 || std::abs(std::abs(e - a) - 360.0) < 1.0;
        if (!duplicate) angles.push_back(a);
    }
    return angles;
}

Candidate findSpot(const OrientedPart& part, const PrinterProfile& printer, const std::vector<Placed>& placed, double spacing, double step)
{
    Candidate best;
    std::vector<std::vector<Pt>> restricted; for (const auto& r : printer.excluded) restricted.push_back(rectPolygon(r));
    for (double angle : candidateRotations(part))
    {
        const auto turnedHull = turned(part.hull, angle);
        const auto box = boundsOf(turnedHull); const auto c = centreOf(box);
        const double halfW = 0.5 * (box.x1 - box.x0), halfD = 0.5 * (box.y1 - box.y0);
        if (halfW * 2 > printer.bedWidthMm + 1e-6 || halfD * 2 > printer.bedDepthMm + 1e-6) continue;
        std::vector<Pt> local; local.reserve(turnedHull.size());
        for (const auto& p : turnedHull) local.push_back({ p.x - c.x, p.y - c.y });
        const double yMax = printer.bedDepthMm - halfD, xMax = printer.bedWidthMm - halfW;
        for (double cy = halfD; cy <= yMax + 1e-9; cy += step)
        {
            if (best.found && cy + halfD > best.score) break;   // cannot beat the best top extent
            for (double cx = halfW; cx <= xMax + 1e-9; cx += step)
            {
                std::vector<Pt> poly; poly.reserve(local.size());
                for (const auto& p : local) poly.push_back({ p.x + cx, p.y + cy });
                const Rect pb { cx - halfW, cy - halfD, cx + halfW, cy + halfD };
                bool ok = true;
                for (const auto& r : restricted) if (!separated(poly, r, 1e-6)) { ok = false; break; }
                if (ok)
                    for (const auto& other : placed)
                    {
                        if (pb.x1 + spacing <= other.box.x0 || other.box.x1 + spacing <= pb.x0 || pb.y1 + spacing <= other.box.y0 || other.box.y1 + spacing <= pb.y0) continue;
                        if (!separated(poly, other.poly, spacing)) { ok = false; break; }
                    }
                if (!ok) continue;
                const double score = cy + halfD;
                if (!best.found || score < best.score - 1e-9 || (std::abs(score - best.score) < 1e-9 && cx < best.x)) best = { true, cx, cy, angle, score };
                break;   // first free x on this row is the leftmost
            }
        }
    }
    return best;
}
}

ArrangeResult arrange(Layout& layout, const Geometry& geometry, const PrinterProfile& printer, bool keepExisting)
{
    ArrangeResult result;
    if (!printer.usable()) { result.notes.add("The printer profile has no usable build area."); return result; }
    if (layout.plates.empty()) addPlate(layout);
    std::map<juce::String, OrientedPart> cache;
    const auto orientedOf = [&](const LayoutItem& item) -> const OrientedPart*
    {
        const auto g = geometry.find(item.partId); const auto* lp = layout.findPart(item.partId);
        if (g == geometry.end() || lp == nullptr) return nullptr;
        const auto rotation = rotationOf(*lp, item);
        const auto key = keyOf(item.partId, rotation.x, rotation.y);
        auto found = cache.find(key);
        if (found == cache.end()) found = cache.emplace(key, orient(g->second, rotation.x, rotation.y)).first;
        return &found->second;
    };

    std::vector<std::vector<Placed>> placed(layout.plates.size());
    std::set<juce::String> staying;
    if (keepExisting)
    {
        const auto issues = evaluate(layout, geometry, printer);
        for (const auto& item : layout.items)
        {
            const auto flag = issues.find(item.id);
            if (flag == issues.end() || flag->second != 0) continue;
            const auto* o = orientedOf(item); const int plate = layout.plateIndex(item.plateId);
            if (o == nullptr || plate < 0) continue;
            auto poly = footprint(*o, item);
            placed[(size_t) plate].push_back({ poly, boundsOf(poly) });
            staying.insert(item.id);
        }
    }
    std::vector<LayoutItem*> todo;
    for (auto& item : layout.items) if (staying.count(item.id) == 0) todo.push_back(&item);
    std::stable_sort(todo.begin(), todo.end(), [&](const LayoutItem* a, const LayoutItem* b)
    {
        const auto* oa = orientedOf(*a); const auto* ob = orientedOf(*b);
        return (oa != nullptr ? hullArea(oa->hull) : 0.0) > (ob != nullptr ? hullArea(ob->hull) : 0.0);
    });
    const double step = juce::jmax(1.0, layout.snapMm, juce::jmax(printer.bedWidthMm, printer.bedDepthMm) / 100.0);

    for (auto* item : todo)
    {
        const auto* o = orientedOf(*item);
        const auto name = geometry.count(item->partId) != 0 ? geometry.at(item->partId).name : item->partId;
        if (o == nullptr) { ++result.unplaced; result.notes.add(name + ": its CAD part no longer exists."); continue; }
        if (o->zMax - o->zMin > printer.maxHeightMm + 1e-6)
        {
            ++result.unplaced; result.notes.add(name + " is " + juce::String(o->zMax - o->zMin, 1) + " mm tall in this orientation; the printer allows " + juce::String(printer.maxHeightMm, 0) + " mm. Choose another orientation.");
            continue;
        }
        bool done = false;
        for (size_t plate = 0; plate <= layout.plates.size() && !done; ++plate)
        {
            if (plate == layout.plates.size())
            {
                // Every plate is full: a fresh plate, only if the part can fit on an empty one at all.
                if (findSpot(*o, printer, {}, layout.spacingMm, step).found) { addPlate(layout); placed.emplace_back(); }
                else break;
            }
            const auto spot = findSpot(*o, printer, placed[plate], layout.spacingMm, step);
            if (!spot.found) continue;
            item->plateId = layout.plates[plate].id; item->x = spot.x; item->y = spot.y; item->rotZ = spot.rotZ;
            auto poly = footprint(*o, *item);
            placed[plate].push_back({ poly, boundsOf(poly) });
            ++result.placed; done = true;
        }
        if (!done) { ++result.unplaced; result.notes.add(name + " does not fit the printable area of " + printer.model + " in this orientation."); }
    }
    std::set<juce::String> used; for (const auto& i : layout.items) used.insert(i.plateId);
    result.platesUsed = (int) used.size();
    return result;
}

// ---------------- Alignment, distribution, grid, snap ----------------
namespace
{
bool selectionBoxes(const Layout& layout, const Geometry& geometry, const juce::StringArray& ids, std::vector<LayoutItem*>& items, std::vector<Rect>& boxes, juce::String& plate, juce::String& error, Layout& mutableLayout)
{
    if (ids.isEmpty()) { error = "Select at least one part."; return false; }
    for (const auto& id : ids)
    {
        auto* item = mutableLayout.findItem(id);
        if (item == nullptr) { error = "Unknown layout item " + id; return false; }
        if (plate.isEmpty()) plate = item->plateId;
        else if (item->plateId != plate) { error = "Selected parts must be on the same plate."; return false; }
        const auto g = geometry.find(item->partId); const auto* lp = layout.findPart(item->partId);
        if (g == geometry.end() || lp == nullptr) { error = "A selected part's CAD source no longer exists."; return false; }
        items.push_back(item); boxes.push_back(boundsOf(footprint(orientItem(g->second, *lp, *item), *item)));
    }
    return true;
}
}

bool alignItems(Layout& layout, const Geometry& geometry, const juce::StringArray& ids, Align mode, juce::String& error)
{
    std::vector<LayoutItem*> items; std::vector<Rect> boxes; juce::String plate;
    if (!selectionBoxes(layout, geometry, ids, items, boxes, plate, error, layout)) return false;
    if (items.size() < 2) { error = "Select two or more parts to align."; return false; }
    Rect all { 1e300, 1e300, -1e300, -1e300 };
    for (const auto& b : boxes) { all.x0 = std::min(all.x0, b.x0); all.y0 = std::min(all.y0, b.y0); all.x1 = std::max(all.x1, b.x1); all.y1 = std::max(all.y1, b.y1); }
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto& b = boxes[i];
        switch (mode)
        {
            case Align::left: items[i]->x += all.x0 - b.x0; break;
            case Align::right: items[i]->x += all.x1 - b.x1; break;
            case Align::front: items[i]->y += all.y0 - b.y0; break;
            case Align::back: items[i]->y += all.y1 - b.y1; break;
            case Align::centreX: items[i]->x += centreOf(all).x - centreOf(b).x; break;
            case Align::centreY: items[i]->y += centreOf(all).y - centreOf(b).y; break;
        }
    }
    return true;
}

bool distributeItems(Layout& layout, const Geometry& geometry, const juce::StringArray& ids, bool alongX, juce::String& error)
{
    std::vector<LayoutItem*> items; std::vector<Rect> boxes; juce::String plate;
    if (!selectionBoxes(layout, geometry, ids, items, boxes, plate, error, layout)) return false;
    if (items.size() < 3) { error = "Select three or more parts to distribute."; return false; }
    std::vector<size_t> order(items.size()); for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    const auto lo = [&](size_t i) { return alongX ? boxes[i].x0 : boxes[i].y0; };
    const auto hi = [&](size_t i) { return alongX ? boxes[i].x1 : boxes[i].y1; };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return lo(a) + hi(a) < lo(b) + hi(b); });
    double occupied = 0.0; for (size_t i : order) occupied += hi(i) - lo(i);
    const double gap = ((hi(order.back()) - lo(order.front())) - occupied) / (double) (order.size() - 1);
    double cursor = hi(order.front()) + gap;
    for (size_t k = 1; k + 1 < order.size(); ++k)
    {
        const size_t i = order[k]; const double shift = cursor - lo(i);
        (alongX ? items[i]->x : items[i]->y) += shift;
        cursor += (hi(i) - lo(i)) + gap;
    }
    return true;
}

bool gridArrange(Layout& layout, const Geometry& geometry, const juce::StringArray& idsIn, const PrinterProfile& printer, juce::String& error)
{
    auto ids = idsIn;
    if (ids.isEmpty()) { error = "Select the parts to put on a grid."; return false; }
    std::vector<LayoutItem*> items; std::vector<Rect> boxes; juce::String plate;
    if (!selectionBoxes(layout, geometry, ids, items, boxes, plate, error, layout)) return false;
    double cellW = 0, cellD = 0;
    for (const auto& b : boxes) { cellW = std::max(cellW, b.x1 - b.x0); cellD = std::max(cellD, b.y1 - b.y0); }
    const double pitchX = cellW + layout.spacingMm, pitchY = cellD + layout.spacingMm;
    const int columns = std::max(1, (int) std::floor((printer.bedWidthMm + layout.spacingMm) / pitchX));
    for (size_t i = 0; i < items.size(); ++i)
    {
        const int col = (int) i % columns, row = (int) i / columns;
        items[i]->x = cellW * 0.5 + col * pitchX; items[i]->y = cellD * 0.5 + row * pitchY;
        // keep each part centred in its cell: items are placed by footprint centre
    }
    return true;
}

bool snapItems(Layout& layout, const juce::StringArray& ids, juce::String& error)
{
    if (layout.snapMm <= 0.0) { error = "Snap distance must be greater than zero."; return false; }
    for (const auto& id : ids) if (layout.findItem(id) == nullptr) { error = "Unknown layout item " + id; return false; }
    for (const auto& id : ids) { auto* i = layout.findItem(id); i->x = std::round(i->x / layout.snapMm) * layout.snapMm; i->y = std::round(i->y / layout.snapMm) * layout.snapMm; }
    return true;
}

// ---------------- Export plan ----------------
std::vector<LayoutMaterial> layoutMaterials(const Layout& layout, const Geometry& geometry, juce::StringArray* partsWithoutMaterial)
{
    std::vector<LayoutMaterial> out;
    for (const auto& lp : layout.parts)
    {
        const auto g = geometry.find(lp.partId); if (g == geometry.end()) continue;
        const auto name = lp.name.isNotEmpty() ? lp.name : g->second.name;
        const int copies = layout.quantity(lp.partId);
        if (g->second.materialName.isEmpty()) { if (partsWithoutMaterial != nullptr) partsWithoutMaterial->add(name); continue; }
        auto found = std::find_if(out.begin(), out.end(), [&](const LayoutMaterial& m) { return m.name == g->second.materialName; });
        if (found == out.end()) { out.push_back({ g->second.materialName, {}, 0 }); found = out.end() - 1; }
        found->partNames.add(name); found->copies += copies;
    }
    return out;
}

std::map<juce::String, int> defaultFilamentNumbers(const Layout& layout, const Geometry& geometry, const std::map<juce::String, int>& typed)
{
    std::map<juce::String, int> out; std::set<int> used;
    for (const auto& [name, slot] : typed) used.insert(slot);
    int next = 1;
    for (const auto& material : layoutMaterials(layout, geometry))
    {
        if (typed.count(material.name) != 0) continue;
        while (used.count(next) != 0) ++next;
        out[material.name] = next; used.insert(next);
    }
    return out;
}

bool planLayoutExport(const CadDocument&, const Layout& layout, const Geometry& geometry, const PrinterProfile& printer, const ExportOptions& options, CadExportPlan& plan, juce::String& error)
{
    plan = {};
    if (!printer.usable()) { error = "Choose a printer profile with a build area first."; return false; }
    if (layout.items.empty()) { error = "The layout has no parts to export."; return false; }
    if (options.output == juce::File() || !options.output.getParentDirectory().isDirectory()) { error = "Choose an output folder that exists."; return false; }
    CadExportSettings settings;
    settings.format = CadExportFormat::threeMF; settings.output = options.output.hasFileExtension("3mf") ? options.output : options.output.withFileExtension(".3mf");
    settings.overwrite = options.overwrite; settings.bambuCompatibility = options.bambuCompatibility && printer.exportAdapter == "bambu-3mf";
    for (const auto& [material, slot] : options.filamentSlotByMaterial)
    {
        CadFilamentSlot f; f.slot = slot;
        if (const auto ext = options.externalByMaterial.find(material); ext != options.externalByMaterial.end()) f.external = ext->second;
        if (slot < 1 || slot > 32) { error = "Filament slot for " + material + " must be 1 to 32."; return false; }
        settings.filamentMap[material] = f;
    }
    CadExportLayout info; info.bedWidthMm = printer.bedWidthMm; info.bedDepthMm = printer.bedDepthMm; info.printerId = printer.id; info.printerName = printer.manufacturer + " " + printer.model;
    for (const auto& p : layout.plates) info.plateNames.push_back(p.name);
    settings.layout = info;
    plan.settings = settings;
    plan.scope = "Manufacturing layout: " + juce::String((int) layout.items.size()) + " parts on " + juce::String((int) layout.plates.size()) + " plates for " + info.printerName;
    plan.assemblyName = "DjehutiCAD manufacturing layout";
    std::set<juce::String> sourced;
    for (int k = 0; k < 3; ++k) { plan.min[k] = 1e300; plan.max[k] = -1e300; }
    for (const auto& item : layout.items)
    {
        const auto g = geometry.find(item.partId); const auto* lp = layout.findPart(item.partId); const int plate = layout.plateIndex(item.plateId);
        if (g == geometry.end() || lp == nullptr || plate < 0) { error = "A layout part no longer exists in the CAD model; update the layout first."; return false; }
        const auto& shownName = lp->name.isNotEmpty() ? lp->name : g->second.name;   // the manufacturing name, when one was given
        if (sourced.insert(item.partId).second) plan.sources.push_back({ item.partId, shownName, g->second.shape });
        CadExportPart part;
        part.id = item.id; part.name = shownName; part.sourceId = item.partId; part.materialName = g->second.materialName;
        part.colourArgb = lp->colourOverride.has_value() ? lp->colourOverride : g->second.cadColour;
        part.plate = plate + 1; part.placement = itemTransform(g->second, *lp, item);
        for (int k = 0; k < 3; ++k) { part.min[k] = 1e300; part.max[k] = -1e300; }
        for (const auto& p : g->second.points)
        {
            const auto q = p.Transformed(part.placement);
            const double v[3] { q.X(), q.Y(), q.Z() };
            for (int k = 0; k < 3; ++k) { part.min[k] = std::min(part.min[k], v[k]); part.max[k] = std::max(part.max[k], v[k]); plan.min[k] = std::min(plan.min[k], v[k]); plan.max[k] = std::max(plan.max[k], v[k]); }
        }
        plan.parts.push_back(std::move(part));
    }
    plan.outputs.add(plan.settings.output);
    if (!settings.overwrite && plan.settings.output.exists()) { error = plan.settings.output.getFullPathName() + " already exists."; return false; }
    return true;
}
}
