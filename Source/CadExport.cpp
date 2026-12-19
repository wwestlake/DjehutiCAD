#include "CadExport.h"
#include "CadDocument.h"
#include "CadExportMesh.h"

#include <BRepBndLib.hxx>
#include <BRepTools.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <Standard_Failure.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Poly_Triangulation.hxx>
#include <gp_Quaternion.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <StepData_StepModel.hxx>
#include <StepData_ConfParameters.hxx>
#include <StlAPI_Writer.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <XCAFApp_Application.hxx>
#include <TCollection_HAsciiString.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_MaterialTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include "lib3mf_implicit.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#if JUCE_WINDOWS
extern "C" __declspec(dllimport) int __stdcall MoveFileExW(const wchar_t*, const wchar_t*, unsigned long);
#endif

namespace djehuti::cad::exporting
{
namespace
{
bool hasSolid(const TopoDS_Shape& shape)
{
    return !shape.IsNull() && TopExp_Explorer(shape, TopAbs_SOLID).More();
}

int countSolids(const TopoDS_Shape& shape)
{
    int n = 0;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

void placedBounds(const TopoDS_Shape& shape, const gp_Trsf& placement, double min[3], double max[3])
{
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape.Moved(TopLoc_Location(placement)), box, false, false);
    if (box.IsVoid()) { for (int k = 0; k < 3; ++k) min[k] = max[k] = 0.0; return; }
    box.Get(min[0], min[1], min[2], max[0], max[1], max[2]);
}

// Sibling temporary file; finalize() replaces the destination atomically only after a complete write.
juce::File temporaryFor(const juce::File& destination)
{
    return destination.getSiblingFile(destination.getFileNameWithoutExtension() + ".partial-" + juce::Uuid().toString().substring(0, 8) + destination.getFileExtension());
}

bool finalize(const juce::File& temporary, const juce::File& destination)
{
#if JUCE_WINDOWS
    return MoveFileExW(temporary.getFullPathName().toWideCharPointer(), destination.getFullPathName().toWideCharPointer(), 0x1 /*REPLACE_EXISTING*/ | 0x8 /*WRITE_THROUGH*/) != 0;
#else
    return temporary.moveFileTo(destination);
#endif
}

// Lets OCCT algorithms (meshing, STEP transfer) stop when the export is cancelled.
class CancelIndicator final : public Message_ProgressIndicator
{
public:
    explicit CancelIndicator(std::function<bool()> cancelledIn) : cancelled(std::move(cancelledIn)) {}
    Standard_Boolean UserBreak() override { return cancelled(); }
    void Show(const Message_ProgressScope&, const Standard_Boolean) override {}
private:
    std::function<bool()> cancelled;
};

// Welded triangle mesh of one source body in its own coordinates, oriented outward.
struct MeshData
{
    std::vector<gp_Pnt> points;
    std::vector<gp_Vec> normals;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    int collapsed = 0, zeroArea = 0;
};

bool extractMesh(const TopoDS_Shape& shape, MeshData& mesh, juce::String& error)
{
    std::map<std::array<std::int64_t, 3>, std::uint32_t> welded;
    constexpr double quantum = 1.0e-6;   // mm; boundary nodes of neighbouring faces come from the same edge discretisation
    int faceNumber = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next())
    {
        ++faceNumber;
        const auto face = TopoDS::Face(ex.Current());
        TopLoc_Location location;
        const auto triangulation = BRep_Tool::Triangulation(face, location);
        if (triangulation.IsNull() || triangulation->NbTriangles() == 0) { error = "face " + juce::String(faceNumber) + " could not be meshed"; return false; }
        
        // Ensure triangulation has normals
        BRepLib_ToolTriangulatedShape::ComputeNormals(face, triangulation);

        const auto& transform = location.Transformation();
        std::vector<std::uint32_t> node(static_cast<size_t>(triangulation->NbNodes()) + 1);
        const bool reversed = face.Orientation() == TopAbs_REVERSED;

        for (int i = 1; i <= triangulation->NbNodes(); ++i)
        {
            const auto p = triangulation->Node(i).Transformed(transform);
            if (!std::isfinite(p.X()) || !std::isfinite(p.Y()) || !std::isfinite(p.Z())) { error = "the mesh has a non-finite coordinate on face " + juce::String(faceNumber); return false; }
            
            gp_Vec normalVec(0, 0, 1);
            if (triangulation->HasNormals())
            {
                gp_Dir normalDir = triangulation->Normal(i);
                if (reversed) normalDir.Reverse();
                normalVec = gp_Vec(normalDir).Transformed(transform);
                if (normalVec.Magnitude() > 1.0e-9) normalVec.Normalize();
            }

            const std::array<std::int64_t, 3> key { std::llround(p.X() / quantum), std::llround(p.Y() / quantum), std::llround(p.Z() / quantum) };
            const auto [it, added] = welded.emplace(key, static_cast<std::uint32_t>(mesh.points.size()));
            if (added)
            {
                mesh.points.push_back(p);
                mesh.normals.push_back(normalVec);
            }
            else
            {
                // Accumulate normal for shared vertices along edges to smooth shading
                mesh.normals[it->second] += normalVec;
            }
            node[static_cast<size_t>(i)] = it->second;
        }

        for (int t = 1; t <= triangulation->NbTriangles(); ++t)
        {
            int a = 0, b = 0, c = 0;
            triangulation->Triangle(t).Get(a, b, c);
            if (reversed) std::swap(b, c);
            const std::array<std::uint32_t, 3> tri { node[(size_t) a], node[(size_t) b], node[(size_t) c] };
            if (tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2]) { ++mesh.collapsed; continue; }   // two corners coincide: no area, no edges
            const gp_Vec ab(mesh.points[tri[0]], mesh.points[tri[1]]), ac(mesh.points[tri[0]], mesh.points[tri[2]]);
            if (ab.Crossed(ac).Magnitude() < 1.0e-12) ++mesh.zeroArea;
            mesh.triangles.push_back(tri);
        }
    }

    // Normalize accumulated normals
    for (auto& n : mesh.normals)
    {
        const double mag = n.Magnitude();
        if (mag > 1.0e-9) n /= mag;
        else n = gp_Vec(0, 0, 1);
    }

    return true;
}

// Closed 2-manifold with consistent orientation: every edge is used exactly twice, once in each direction.
void edgeCheck(const MeshData& mesh, int& open, int& nonManifold, int& misoriented)
{
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<int, int>> uses;   // count, direction balance
    for (const auto& t : mesh.triangles)
        for (int k = 0; k < 3; ++k)
        {
            const auto a = t[(size_t) k], b = t[(size_t) (k + 1) % 3];
            auto& use = uses[{ std::min(a, b), std::max(a, b) }];
            ++use.first; use.second += a < b ? 1 : -1;
        }
    open = nonManifold = misoriented = 0;
    for (const auto& [edge, use] : uses)
    {
        if (use.first == 1) ++open;
        else if (use.first > 2) ++nonManifold;
        else if (use.second != 0) ++misoriented;
    }
}

double signedVolume(const MeshData& mesh)
{
    double volume = 0.0;
    for (const auto& t : mesh.triangles)
        volume += gp_Vec(mesh.points[t[0]].XYZ()).Dot(gp_Vec(mesh.points[t[1]].XYZ()).Crossed(gp_Vec(mesh.points[t[2]].XYZ())));
    return volume / 6.0;
}

juce::String partFileName(const CadExportPart& part)
{
    return juce::File::createLegalFileName(part.name.trim().isNotEmpty() ? part.name.trim() : part.id).replaceCharacter(' ', '_');
}

juce::var vec3(const double v[3]) { return juce::Array<juce::var> { v[0], v[1], v[2] }; }

TCollection_ExtendedString extended(const juce::String& text) { return TCollection_ExtendedString(text.toRawUTF8(), Standard_True); }

std::mutex& stepMutex() { static std::mutex m; return m; }   // STEP translation uses process-wide OCCT state

Lib3MF_single toSingle(double v) { return static_cast<Lib3MF_single>(v); }
}

juce::String formatName(CadExportFormat format)
{
    switch (format)
    {
        case CadExportFormat::threeMF: return "3MF";
        case CadExportFormat::stl: return "Binary STL";
        case CadExportFormat::step: return "STEP AP214";
        case CadExportFormat::obj: return "Wavefront OBJ + MTL";
        case CadExportFormat::ply: return "Binary PLY";
        case CadExportFormat::gltf: return "glTF 2.0 (.gltf)";
        case CadExportFormat::glb: break;
    }
    return "glTF 2.0 Binary (GLB)";
}

juce::String formatKey(CadExportFormat format)
{
    switch (format)
    {
        case CadExportFormat::threeMF: return "3mf";
        case CadExportFormat::stl: return "stl";
        case CadExportFormat::step: return "step";
        case CadExportFormat::obj: return "obj";
        case CadExportFormat::ply: return "ply";
        case CadExportFormat::gltf: return "gltf";
        case CadExportFormat::glb: break;
    }
    return "glb";
}

juce::String extension(CadExportFormat format) { return "." + formatKey(format); }

bool parseFormat(const juce::String& text, CadExportFormat& format)
{
    const auto key = text.trim().toLowerCase().trimCharactersAtStart(".");
    if (key == "3mf") format = CadExportFormat::threeMF;
    else if (key == "stl") format = CadExportFormat::stl;
    else if (key == "step" || key == "stp") format = CadExportFormat::step;
    else if (key == "glb") format = CadExportFormat::glb;
    else if (key == "gltf") format = CadExportFormat::gltf;
    else if (key == "obj") format = CadExportFormat::obj;
    else if (key == "ply") format = CadExportFormat::ply;
    else return false;
    return true;
}

juce::String unitKey(CadExportUnit unit) { return unit == CadExportUnit::centimetre ? "cm" : unit == CadExportUnit::metre ? "m" : unit == CadExportUnit::inch ? "in" : "mm"; }
juce::String unitName(CadExportUnit unit) { return unit == CadExportUnit::centimetre ? "centimetres" : unit == CadExportUnit::metre ? "metres" : unit == CadExportUnit::inch ? "inches" : "millimetres"; }
double unitsPerMillimetre(CadExportUnit unit) { return unit == CadExportUnit::centimetre ? 0.1 : unit == CadExportUnit::metre ? 0.001 : unit == CadExportUnit::inch ? 1.0 / 25.4 : 1.0; }

bool parseUnit(const juce::String& text, CadExportUnit& unit)
{
    const auto key = text.trim().toLowerCase();
    if (key.isEmpty() || key == "mm" || key == "millimetre" || key == "millimeter" || key == "millimetres" || key == "millimeters") unit = CadExportUnit::millimetre;
    else if (key == "cm" || key == "centimetre" || key == "centimeter" || key == "centimetres" || key == "centimeters") unit = CadExportUnit::centimetre;
    else if (key == "m" || key == "metre" || key == "meter" || key == "metres" || key == "meters") unit = CadExportUnit::metre;
    else if (key == "in" || key == "inch" || key == "inches") unit = CadExportUnit::inch;
    else return false;
    return true;
}

bool isGltf(CadExportFormat format) { return format == CadExportFormat::glb || format == CadExportFormat::gltf; }

CadExportUnit effectiveUnits(const CadExportSettings& settings) { return isGltf(settings.format) ? CadExportUnit::metre : settings.units; }

bool effectiveYUp(const CadExportSettings& settings)
{
    if (isGltf(settings.format)) return true;
    if (settings.format == CadExportFormat::threeMF || settings.format == CadExportFormat::step) return false;   // both are defined as Z-up
    return settings.yUp;
}

bool qualityPreset(const juce::String& name, CadMeshQuality& quality, juce::String& error)
{
    const auto key = name.trim().toLowerCase();
    if (key.isEmpty() || key == "standard" || key == "medium") quality = { key == "medium" ? "medium" : "standard", 0.05, 15.0, false };
    else if (key == "low" || key == "coarse") quality = { "low", 0.2, 28.0, false };
    else if (key == "fine" || key == "high") quality = { key == "high" ? "high" : "fine", 0.01, 5.0, false };
    // High detail: for rendering and as the source of normal-map baking. Game resolution: a lower-polygon mesh sized to each feature.
    else if (key == "detail" || key == "high-detail" || key == "high_detail") quality = { "detail", 0.005, 3.0, false };
    else if (key == "game" || key == "game-resolution" || key == "game_resolution") quality = { "game", 0.04, 25.0, true };
    else if (key == "custom") quality.preset = "custom";
    else { error = "Unknown mesh quality \"" + name + "\"; use game, low, medium, standard, fine, high, detail or custom."; return false; }
    return true;
}

bool validateQuality(const CadMeshQuality& quality, juce::String& error)
{
    if (quality.relative)
    {
        if (!std::isfinite(quality.chordalMm) || quality.chordalMm < 0.001 || quality.chordalMm > 0.5)
        { error = "A relative surface tolerance must be between 0.001 and 0.5 (a fraction of the feature size)."; return false; }
    }
    else if (!std::isfinite(quality.chordalMm) || quality.chordalMm < 0.001 || quality.chordalMm > 1.0)
    { error = "Surface (chordal) tolerance must be between 0.001 and 1 mm."; return false; }
    if (!std::isfinite(quality.angularDeg) || quality.angularDeg < 0.5 || quality.angularDeg > 45.0)
    { error = "Angular tolerance must be between 0.5 and 45 degrees."; return false; }
    return true;
}

namespace
{
constexpr int kMaxFilamentSlot = 32;

bool addFilamentSlot(std::map<juce::String, CadFilamentSlot>& map, const juce::String& material, const juce::var& value, juce::String& error)
{
    CadFilamentSlot slot;
    if (const auto* object = value.getDynamicObject()) { slot.slot = (int) object->getProperty("slot"); slot.external = (bool) object->getProperty("external"); }
    else slot.slot = (int) value;
    if (material.isEmpty()) { error = "A filament mapping needs a material name."; return false; }
    if (slot.slot < 1 || slot.slot > kMaxFilamentSlot) { error = "Filament slot for " + material + " must be a whole number from 1 to " + juce::String(kMaxFilamentSlot) + "."; return false; }
    map[material] = slot;
    return true;
}
}

bool parseFilamentMap(const juce::String& text, std::map<juce::String, CadFilamentSlot>& map, juce::String& error)
{
    map.clear();
    juce::StringArray entries;
    entries.addTokens(text.replace("\r", "\n"), ";\n", "");
    for (auto entry : entries)
    {
        entry = entry.trim();
        if (entry.isEmpty()) continue;
        const auto equals = entry.lastIndexOfChar('=');
        if (equals <= 0) { error = "Filament mapping \"" + entry + "\" must look like: material name = slot."; return false; }
        const auto material = entry.substring(0, equals).trim();
        juce::StringArray words; words.addTokens(entry.substring(equals + 1).trim(), " ,", "");
        words.removeEmptyStrings();
        if (words.isEmpty() || !words[0].containsOnly("0123456789")) { error = "Filament slot for " + material + " must be a whole number from 1 to " + juce::String(kMaxFilamentSlot) + "."; return false; }
        bool external = false;
        for (int i = 1; i < words.size(); ++i)
        {
            if (words[i].equalsIgnoreCase("external") || words[i].equalsIgnoreCase("ext")) external = true;
            else { error = "Unknown word \"" + words[i] + "\" in the filament mapping for " + material + "; only \"external\" is allowed after the slot."; return false; }
        }
        auto* object = new juce::DynamicObject();
        object->setProperty("slot", words[0].getIntValue()); object->setProperty("external", external);
        if (!addFilamentSlot(map, material, juce::var(object), error)) return false;
    }
    return true;
}

bool settingsFromJson(const juce::var& args, CadExportSettings& settings, juce::String& error)
{
    settings = {};
    if (!parseFormat(args.getProperty("format", "").toString(), settings.format)) { error = "format must be 3mf, stl, step, obj, ply, gltf or glb."; return false; }
    const auto path = args.getProperty("path", "").toString().trim();
    if (path.isEmpty() || !juce::File::isAbsolutePath(path)) { error = "path must be an absolute file path."; return false; }
    settings.output = juce::File(path);
    const auto parts = args.getProperty("parts", juce::var());
    if (const auto* list = parts.getArray()) for (const auto& p : *list) settings.partIds.addIfNotAlreadyThere(p.toString().trim());
    else settings.partIds.addTokens(parts.toString(), ",", "\"");
    settings.partIds.trim(); settings.partIds.removeEmptyStrings();
    if (!qualityPreset(args.getProperty("quality", "standard").toString(), settings.quality, error)) return false;
    if (settings.quality.preset == "custom")
    {
        settings.quality.chordalMm = args.getProperty("chordal_mm", juce::var()).isVoid() ? std::nan("") : (double) args.getProperty("chordal_mm", 0.0);
        settings.quality.angularDeg = args.getProperty("angular_deg", juce::var()).isVoid() ? std::nan("") : (double) args.getProperty("angular_deg", 0.0);
        settings.quality.relative = (bool) args.getProperty("relative", false);
    }
    settings.overwrite = (bool) args.getProperty("overwrite", false);
    if (!parseUnit(args.getProperty("units", "mm").toString(), settings.units)) { error = "units must be mm, cm, m or in."; return false; }
    const auto axis = args.getProperty("up_axis", "z").toString().trim().toLowerCase();
    if (axis != "z" && axis != "y" && !axis.isEmpty()) { error = "up_axis must be z or y."; return false; }
    settings.yUp = axis == "y";
    settings.bambuCompatibility = (bool) args.getProperty("bambu", true);
    settings.singleRoot = (bool) args.getProperty("single_root", false);
    const auto filaments = args.getProperty("filament_map", juce::var());
    if (const auto* object = filaments.getDynamicObject())
    {
        for (const auto& property : object->getProperties())
            if (!addFilamentSlot(settings.filamentMap, property.name.toString(), property.value, error)) return false;
    }
    else if (filaments.isString() && !parseFilamentMap(filaments.toString(), settings.filamentMap, error)) return false;
    const auto assetId = args.getProperty("djehuti_asset_id", "").toString().trim();
    if (assetId.isNotEmpty())
    {
        if (!isGltf(settings.format)) { error = "djehuti_asset_id applies only to gltf and glb exports."; return false; }
        settings.djehutiAssetId = engineasset::parseIdOrBridgeResult(assetId, error);
        if (settings.djehutiAssetId.isEmpty()) return false;
    }
    return true;
}

bool plan(const CadDocument& document, const CadExportSettings& settings, CadExportPlan& out, juce::String& error)
{
    out = {};
    out.settings = settings;
    if (settings.format != CadExportFormat::step && !validateQuality(settings.quality, error)) return false;
    if (settings.output != juce::File() && !settings.output.getParentDirectory().isDirectory()) { error = "The folder " + settings.output.getParentDirectory().getFullPathName() + " does not exist."; return false; }

    const auto& mechanics = document.mechanicsData();
    std::set<juce::String> instanced;
    for (const auto& instance : mechanics.instances) if (document.find(instance.featureId) != nullptr) instanced.insert(instance.featureId);
    const auto materialFor = [&](const juce::String& featureId) -> const CadMaterial*
    {
        const auto& materials = document.materialsData();
        const auto* assignment = materials.assignmentFor(featureId);
        return assignment != nullptr ? materials.find(assignment->materialId) : nullptr;
    };
    const auto materialNameFor = [&](const juce::String& featureId) -> juce::String
    {
        const auto* material = materialFor(featureId);
        return material != nullptr ? material->name : juce::String();
    };
    const auto colourFor = [&](const juce::String& featureId) -> std::optional<juce::uint32>
    {
        const auto& colours = document.manufacturingData().appearance;
        const auto found = colours.find(featureId);
        return found != colours.end() ? std::optional<juce::uint32>(found->second) : std::nullopt;
    };
    const auto addSource = [&](const CadFeature& feature)
    {
        for (const auto& s : out.sources) if (s.id == feature.id) return;
        BRepBuilderAPI_Copy copy(feature.shape, Standard_True, Standard_False);   // geometry too; no display mesh
        CadExportSource source { feature.id, feature.name, copy.Shape(), {} };
        for (const auto& [face, tokens] : feature.faceOrigins)
            if (face.ShapeType() == TopAbs_FACE && !tokens.isEmpty())
                try { if (const auto copied = copy.ModifiedShape(face); !copied.IsNull()) source.surfaceIds.push_back({ copied, tokens[0] }); }
                catch (const Standard_Failure&) {}   // a token for a face that is no longer in the body: it simply names nothing
        out.sources.push_back(std::move(source));
    };
    const auto addInstance = [&](const CadMechanicalInstance& instance) -> bool
    {
        const auto* feature = document.find(instance.featureId);
        if (feature == nullptr || !hasSolid(feature->shape)) { error = "Instance " + instance.name + " has no solid body to export."; return false; }
        addSource(*feature);
        CadExportPart part;
        part.id = instance.id; part.name = instance.name; part.sourceId = feature->id; part.instance = true;
        part.placement = document.instanceShapeTransform(feature->id, instance.placement.toTrsf());   // reference configuration
        part.materialName = materialNameFor(feature->id); part.colourArgb = colourFor(feature->id);
        if (const auto* material = materialFor(feature->id)) part.materialDensityKgPerM3 = material->densityKgPerM3;
        out.parts.push_back(part);
        return true;
    };
    const auto addFeature = [&](const CadFeature& feature)
    {
        addSource(feature);
        CadExportPart part;
        part.id = feature.id; part.name = feature.name; part.sourceId = feature.id;   // shape already carries its placement
        part.materialName = materialNameFor(feature.id); part.colourArgb = colourFor(feature.id);
        if (const auto* material = materialFor(feature.id)) part.materialDensityKgPerM3 = material->densityKgPerM3;
        out.parts.push_back(part);
    };

    if (settings.partIds.isEmpty())
    {
        // The visible modeled assembly: visible solid bodies, with each instanced body replaced by its instances.
        for (const auto& feature : document.features())
        {
            if (!feature.visible || feature.type == "sketch" || !hasSolid(feature.shape)) continue;
            if (instanced.count(feature.id) == 0) { addFeature(feature); continue; }
            for (const auto& instance : mechanics.instances)
                if (instance.featureId == feature.id && !addInstance(instance)) return false;
        }
        if (out.parts.empty()) { error = "The model has no visible solid bodies to export."; return false; }
        out.scope = "Visible model: " + juce::String((int) out.parts.size()) + (out.parts.size() == 1 ? " part" : " parts");
    }
    else
    {
        juce::StringArray seen;
        for (const auto& id : settings.partIds)
        {
            if (seen.contains(id)) continue;
            seen.add(id);
            if (const auto* instance = mechanics.findInstance(id)) { if (!addInstance(*instance)) return false; continue; }
            const auto* feature = document.find(id);
            if (feature == nullptr) { error = "There is no body or instance with id " + id + "."; return false; }
            if (feature->type == "sketch") { error = feature->name + " is a sketch; only solid bodies can be exported."; return false; }
            if (!feature->visible && !settings.includeHidden) { error = feature->name + " is hidden (for example a Boolean operand consumed by another body). Export the resulting body instead, or show it first."; return false; }
            if (!hasSolid(feature->shape)) { error = feature->name + " has no solid geometry to export."; return false; }
            addFeature(*feature);
        }
        out.scope = out.parts.size() == 1 ? "Selected part: " + out.parts.front().name : juce::String((int) out.parts.size()) + " selected parts";
    }

    // Resolve joint hierarchy and pivot frames for assembly instances
    for (auto& part : out.parts)
    {
        if (!part.instance) continue;
        for (const auto& joint : mechanics.joints)
        {
            if (joint.childInstance == part.id)
            {
                part.hasPivot = true;
                part.parentPartId = joint.parentInstance; // may be empty if joint connects to world
                // jointWorld = world(child) * jointToChild^-1
                gp_Trsf childWorld;
                if (document.referenceWorld(part.id, childWorld, error))
                {
                    part.pivotFrame = childWorld.Multiplied(joint.jointToChild.toTrsf().Inverted());
                }
                break;
            }
        }
    }

    for (auto& part : out.parts)
        for (const auto& source : out.sources)
            if (source.id == part.sourceId) placedBounds(source.shape, part.placement, part.min, part.max);
    for (int k = 0; k < 3; ++k)
    {
        out.min[k] = out.parts.front().min[k]; out.max[k] = out.parts.front().max[k];
        for (const auto& part : out.parts) { out.min[k] = std::min(out.min[k], part.min[k]); out.max[k] = std::max(out.max[k], part.max[k]); }
    }
    out.assemblyName = document.file() != juce::File() ? document.file().getFileNameWithoutExtension() : juce::String("DjehutiCAD model");

    // Djehuti Engine identity (Bridge protocol section 5): an explicit id wins, else the document's link for this scope.
    if (isGltf(settings.format))
    {
        juce::StringArray chosen;
        if (!settings.partIds.isEmpty()) for (const auto& part : out.parts) chosen.add(part.id);
        out.djehutiAssetScope = engineasset::scopeKey(chosen);
        if (settings.djehutiAssetId.isNotEmpty())
        {
            if (!engineasset::isValidId(settings.djehutiAssetId)) { error = "\"" + settings.djehutiAssetId + "\" is not a Djehuti Engine asset id (asset:<uuid>)."; return false; }
            out.djehutiAssetId = settings.djehutiAssetId; out.djehutiAssetSource = "settings";
        }
        else if (const auto linked = document.engineAssetLinksData().find(out.djehutiAssetScope); linked.isNotEmpty())
        {
            out.djehutiAssetId = linked; out.djehutiAssetSource = "document";
        }
    }

    if (settings.output == juce::File()) return true;   // preview: parts and bounds only
    auto base = settings.output;
    if (!base.hasFileExtension(extension(settings.format).substring(1)) && !(settings.format == CadExportFormat::step && base.hasFileExtension("stp")))
        base = base.withFileExtension(extension(settings.format));
    if (settings.format == CadExportFormat::obj) { out.outputs.add(base); out.outputs.add(base.withFileExtension(".mtl")); }
    else
    if (settings.format == CadExportFormat::stl && out.parts.size() > 1)
    {
        juce::StringArray names;
        for (const auto& part : out.parts)
        {
            auto name = partFileName(part);
            if (names.contains(name, true)) name += "_" + part.id;
            names.add(name);
            out.outputs.add(base.getSiblingFile(base.getFileNameWithoutExtension() + "-" + name + ".stl"));
        }
    }
    else out.outputs.add(base);
    if (!settings.overwrite)
        for (const auto& file : out.outputs)
            if (file.exists()) { error = file.getFullPathName() + " already exists. Choose another name or allow overwriting."; return false; }
    return true;
}

}

juce::var djehuti::cad::CadExportResult::toVar(const CadExportPlan& plan) const
{
    using namespace exporting;
    auto root = std::make_unique<juce::DynamicObject>();
    root->setProperty("ok", ok);
    if (cancelled) root->setProperty("cancelled", true);
    if (error.isNotEmpty()) root->setProperty("error", error);
    root->setProperty("format", formatKey(plan.settings.format));
    root->setProperty("scope", plan.scope);
    root->setProperty("units", unitKey(effectiveUnits(plan.settings)));
    if (plan.settings.format != CadExportFormat::step) root->setProperty("up_axis", effectiveYUp(plan.settings) ? "y" : "z");
    if (isGltf(plan.settings.format))
    {
        // null djehuti_asset_id: none written, the Engine will mint one on first import; record it with cad_engine_asset.
        root->setProperty("djehuti_asset_scope", plan.djehutiAssetScope);
        root->setProperty("djehuti_asset_id", plan.djehutiAssetId.isEmpty() ? juce::var() : juce::var(plan.djehutiAssetId));
        if (plan.djehutiAssetSource.isNotEmpty()) root->setProperty("djehuti_asset_source", plan.djehutiAssetSource);
    }
    root->setProperty("placement", "reference configuration (authored placements; no simulation or IK pose)");
    if (plan.settings.format != CadExportFormat::step)
    {
        auto q = std::make_unique<juce::DynamicObject>();
        q->setProperty("preset", plan.settings.quality.preset); q->setProperty("chordal_mm", plan.settings.quality.chordalMm); q->setProperty("angular_deg", plan.settings.quality.angularDeg);
        q->setProperty("relative", plan.settings.quality.relative);
        root->setProperty("quality", juce::var(q.release()));
    }
    juce::Array<juce::var> fileList; for (const auto& f : files) fileList.add(f);
    root->setProperty("files", fileList);
    root->setProperty("size_mm", vec3(size));   // always millimetres, whatever unit the file uses
    juce::Array<juce::var> partList;
    for (const auto& p : parts)
    {
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty("id", p.id); o->setProperty("name", p.name); o->setProperty("solids", p.solids);
        if (p.material.isNotEmpty()) o->setProperty("material", p.material);
        o->setProperty("size_mm", vec3(p.size)); o->setProperty("volume_mm3", p.solidVolume);
        if (p.triangles > 0) { o->setProperty("triangles", p.triangles); o->setProperty("mesh_volume_mm3", p.meshVolume); }
        if (!p.warnings.isEmpty()) { juce::Array<juce::var> w; for (const auto& s : p.warnings) w.add(s); o->setProperty("warnings", w); }
        partList.add(juce::var(o.release()));
    }
    root->setProperty("parts", partList);
    if (!warnings.isEmpty()) { juce::Array<juce::var> w; for (const auto& s : warnings) w.add(s); root->setProperty("warnings", w); }
    return juce::var(root.release());
}

juce::var djehuti::cad::CadMeshReport::toVar() const
{
    auto root = std::make_unique<juce::DynamicObject>();
    root->setProperty("ok", ok);
    if (error.isNotEmpty()) root->setProperty("error", error);
    juce::Array<juce::var> list;
    for (size_t i = 0; i < levels.size(); ++i)
    {
        const auto& level = levels[i];
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty("preset", level.quality.preset); o->setProperty("chordal_mm", level.quality.chordalMm); o->setProperty("angular_deg", level.quality.angularDeg); o->setProperty("relative", level.quality.relative);
        o->setProperty("triangles", level.triangles); o->setProperty("vertices", level.vertices); o->setProperty("milliseconds", level.milliseconds);
        if (i > 0 && levels.front().triangles > 0) o->setProperty("triangles_vs_first_percent", 100.0 * level.triangles / levels.front().triangles);
        juce::Array<juce::var> parts;
        for (const auto& p : level.parts)
        {
            auto po = std::make_unique<juce::DynamicObject>();
            po->setProperty("id", p.id); po->setProperty("name", p.name); po->setProperty("solids", p.solids);
            po->setProperty("triangles", p.triangles); po->setProperty("vertices", p.vertices);
            po->setProperty("volume_mm3", p.exactVolume); po->setProperty("mesh_volume_mm3", p.meshVolume); po->setProperty("volume_error_percent", p.volumeErrorPercent);
            po->setProperty("bounds_error_mm", p.boundsErrorMm);
            juce::Array<juce::var> size; for (double s : p.size) size.add(s); po->setProperty("size_mm", size);
            parts.add(juce::var(po.release()));
        }
        o->setProperty("parts", parts);
        list.add(juce::var(o.release()));
    }
    root->setProperty("levels", list);
    return juce::var(root.release());
}

namespace djehuti::cad::exporting
{
CadExportResult run(const CadExportPlan& plan, const std::function<bool(double, const juce::String&)>& progress)
{
    CadExportResult result;
    bool cancelled = false;
    double fraction = 0.0;
    juce::String stage;
    const auto report = [&](double f, const juce::String& s) { fraction = f; stage = s; if (progress && !progress(f, s)) cancelled = true; return !cancelled; };
    Handle(CancelIndicator) indicator = new CancelIndicator([&] { if (!cancelled && progress && !progress(fraction, stage)) cancelled = true; return cancelled; });
    juce::Array<juce::File> temporaries;
    const auto fail = [&](const juce::String& message)
    {
        for (const auto& t : temporaries) t.deleteFile();
        result.ok = false; result.cancelled = cancelled;
        result.error = cancelled ? juce::String("Export cancelled; no file was written and existing files were left unchanged.") : message + " No file was written.";
        return result;
    };
    if (plan.outputs.isEmpty() || plan.parts.empty()) { result.error = "Choose an output file."; return result; }
    const bool meshing = plan.settings.format != CadExportFormat::step;
    const auto format = plan.settings.format;
    const bool shaded = format == CadExportFormat::obj || format == CadExportFormat::ply || format == CadExportFormat::glb || format == CadExportFormat::gltf;
    const OutputFrame frame { unitsPerMillimetre(effectiveUnits(plan.settings)), effectiveYUp(plan.settings) };
    MeshSet shadedMeshes;
    const auto total = (double) plan.sources.size() + 1.0;

    // 1. Solid checks and, for printing formats, the manufacturing mesh of every source body.
    std::map<juce::String, MeshData> meshes;
    std::map<juce::String, std::pair<int, double>> solidInfo;
    for (size_t i = 0; i < plan.sources.size(); ++i)
    {
        const auto& source = plan.sources[i];
        if (!report((double) i / total, (meshing ? "Meshing " : "Checking ") + source.name)) return fail({});
        const auto solids = countSolids(source.shape);
        if (solids == 0) return fail(source.name + " contains no closed solid.");
        if (!BRepCheck_Analyzer(source.shape).IsValid()) return fail(source.name + " fails the OCCT solid validity check (BRepCheck); repair the model before exporting.");
        GProp_GProps props; BRepGProp::VolumeProperties(source.shape, props);
        if (!(props.Mass() > 0.0)) return fail(source.name + " has no positive solid volume.");
        solidInfo[source.id] = { solids, props.Mass() };
        if (!meshing) continue;

        IMeshTools_Parameters parameters;
        parameters.Deflection = plan.settings.quality.chordalMm;
        parameters.Angle = juce::degreesToRadians(plan.settings.quality.angularDeg);
        parameters.Relative = plan.settings.quality.relative ? Standard_True : Standard_False;
        parameters.InParallel = Standard_False;
        BRepMesh_IncrementalMesh mesher(source.shape, parameters, indicator->Start());
        if (cancelled) return fail({});
        if (!mesher.IsDone()) return fail(source.name + ": OCCT could not mesh the solid.");
        MeshData mesh; juce::String meshError;
        if (!extractMesh(source.shape, mesh, meshError)) return fail(source.name + ": " + meshError + ".");
        int open = 0, nonManifold = 0, misoriented = 0;
        edgeCheck(mesh, open, nonManifold, misoriented);
        if (open + nonManifold + misoriented > 0)
            return fail(source.name + ": the printing mesh is not a closed, consistently oriented surface (" + juce::String(open) + " open edges, "
                        + juce::String(nonManifold) + " non-manifold edges, " + juce::String(misoriented) + " inconsistently oriented edges).");
        if (!(signedVolume(mesh) > 0.0)) return fail(source.name + ": the printing mesh is inside out (negative volume).");
        meshes[source.id] = std::move(mesh);
        if (shaded)
        {
            ShadedMesh shadedMesh; juce::String shadedError;
            if (!extractShadedMesh(source.shape, shadedMesh, shadedError, source.id, &source.surfaceIds)) return fail(source.name + ": " + shadedError + ".");
            shadedMeshes[source.id] = std::move(shadedMesh);
        }
    }

    // 2. Per-part report from the placed geometry.
    for (const auto& part : plan.parts)
    {
        CadExportPartReport r;
        r.id = part.id; r.name = part.name; r.material = part.materialName;
        r.solids = solidInfo[part.sourceId].first; r.solidVolume = solidInfo[part.sourceId].second;
        for (int k = 0; k < 3; ++k) r.size[k] = part.max[k] - part.min[k];
        if (meshing)
        {
            const auto& mesh = meshes[part.sourceId];
            r.triangles = (int) mesh.triangles.size(); r.vertices = (int) mesh.points.size(); r.meshVolume = signedVolume(mesh);
            const auto deviation = std::abs(r.meshVolume - r.solidVolume) / r.solidVolume;
            if (deviation > 0.02) r.warnings.add("Mesh volume differs from the solid by " + juce::String(deviation * 100.0, 1) + " %; consider Fine quality.");
            if (mesh.collapsed > 0) r.warnings.add(juce::String(mesh.collapsed) + " collapsed triangles (two corners at the same point) were omitted; the surface is unchanged.");
            if (mesh.zeroArea > 0) r.warnings.add(juce::String(mesh.zeroArea) + " near-zero-area triangles are present.");
        }
        for (const auto& w : r.warnings) result.warnings.add(part.name + ": " + w);
        result.parts.push_back(r);
    }
    for (int k = 0; k < 3; ++k) result.size[k] = plan.max[k] - plan.min[k];
    if (!report((total - 1.0) / total, "Writing " + formatName(plan.settings.format))) return fail({});

    // 3. Write to temporary files, then replace the destinations.
    const auto sourceShape = [&](const juce::String& id) { for (const auto& s : plan.sources) if (s.id == id) return s.shape; return TopoDS_Shape(); };
    for (const auto& file : plan.outputs) temporaries.add(temporaryFor(file));
    try
    {
        if (plan.settings.format == CadExportFormat::stl)
        {
            for (size_t i = 0; i < plan.parts.size(); ++i)
            {
                const auto& part = plan.parts[i];
                if (!report((total - 1.0 + (double) i / (double) plan.parts.size()) / total, "Writing " + part.name)) return fail({});
                if (frame.scale == 1.0 && !frame.yUp)
                {
                    StlAPI_Writer writer;
                    writer.ASCIIMode() = Standard_False;
                    const auto placed = sourceShape(part.sourceId).Moved(TopLoc_Location(part.placement));   // placement applied once
                    if (!writer.Write(placed, temporaries[(int) i].getFullPathName().toRawUTF8()) || temporaries[(int) i].getSize() < 84)
                        return fail("Writing the STL file for " + part.name + " failed.");
                }
                else
                {
                    // Units or orientation differ from the authored mm / Z-up: write the checked mesh through the same frame as the other mesh formats.
                    const auto& mesh = meshes[part.sourceId];
                    juce::MemoryOutputStream stl;
                    char header[80] {}; std::snprintf(header, sizeof header, "DjehutiCAD binary STL, units %s, up axis %s", unitName(effectiveUnits(plan.settings)).toRawUTF8(), frame.yUp ? "+Y" : "+Z");
                    stl.write(header, 80); stl.writeInt((int) mesh.triangles.size());
                    for (const auto& t : mesh.triangles)
                    {
                        gp_Pnt q[3]; for (int k = 0; k < 3; ++k) q[k] = frame.point(mesh.points[t[(size_t) k]].Transformed(part.placement));
                        gp_Vec n = gp_Vec(q[0], q[1]).Crossed(gp_Vec(q[0], q[2]));
                        if (n.Magnitude() > 1.0e-300) n.Normalize(); else n = gp_Vec(0, 0, 0);
                        stl.writeFloat((float) n.X()); stl.writeFloat((float) n.Y()); stl.writeFloat((float) n.Z());
                        for (int k = 0; k < 3; ++k) { stl.writeFloat((float) q[k].X()); stl.writeFloat((float) q[k].Y()); stl.writeFloat((float) q[k].Z()); }
                        stl.writeShort(0);
                    }
                    if (!temporaries[(int) i].replaceWithData(stl.getData(), stl.getDataSize())) return fail("Writing the STL file for " + part.name + " failed.");
                }
            }
        }
        else if (plan.settings.format == CadExportFormat::threeMF)
        {
            auto wrapper = Lib3MF::CWrapper::loadLibrary();
            auto model = wrapper->CreateModel();
            const auto unit = effectiveUnits(plan.settings);
            model->SetUnit(unit == CadExportUnit::centimetre ? Lib3MF::eModelUnit::CentiMeter : unit == CadExportUnit::metre ? Lib3MF::eModelUnit::Meter : unit == CadExportUnit::inch ? Lib3MF::eModelUnit::Inch : Lib3MF::eModelUnit::MilliMeter);
            const double unitScale = unitsPerMillimetre(unit);
            auto metadata = model->GetMetaDataGroup();
            metadata->AddMetaData("", "Title", plan.assemblyName.toStdString(), "string", false);
            metadata->AddMetaData("", "Application", "DjehutiCAD", "string", false);
            // Material identity: one core-spec basematerials group, one entry per distinct document material name, referenced by each
            // object's pid/pindex. The colour is required by the specification; it is the neutral placeholder grey used for OBJ/glTF, never a filament colour.
            Lib3MF::PBaseMaterialGroup materialGroup;
            std::map<juce::String, Lib3MF_uint32> materialIndex;
            // Bambu Studio / OrcaSlicer read each object's filament from Metadata/model_settings.config, keyed by the object's resource id.
            struct SlicerObject { Lib3MF_uint32 id; juce::String name; int slot; };   // slot 0: no filament number
            struct SlicerInstance { Lib3MF_uint32 objectId; int instance; int plate; };
            std::vector<SlicerObject> slicerObjects;
            std::vector<SlicerInstance> slicerInstances;
            std::map<Lib3MF_uint32, int> instanceCount;
            std::set<juce::String> unmappedMaterials, unmaterialled;
            // Manufacturing layout: every copy of a part is its own mesh object, with its own name and filament number, and each plate sits on the slicer's
            // virtual plate grid (columns = ceil(sqrt(plates)), spacing 1.2 x the bed size, rows toward -Y), as in Bambu Studio's own projects.
            // Copies are deliberately not instances of one shared object: Bambu Studio splits instances into independent objects when it opens the file and
            // keeps an object's settings (its filament) on the first of them only, so every other copy would lose its material.
            const bool layoutMode = plan.settings.layout.has_value();
            const auto plateOffset = [&](int plate) -> std::pair<double, double>
            {
                const auto& l = *plan.settings.layout;
                const int count = std::max<int>(1, (int) l.plateNames.size()), columns = std::max(1, (int) std::ceil(std::sqrt((double) count))), k = std::max(0, plate - 1);
                return { (k % columns) * 1.2 * l.bedWidthMm, -(k / columns) * 1.2 * l.bedDepthMm };
            };
            bool anyColour = false, anyMapped = false;
            for (const auto& part : plan.parts)
            {
                Lib3MF::PMeshObject object;
                {
                    // Vertices in the source body's coordinates; the build item transform carries the placement once.
                    const auto& mesh = meshes[part.sourceId];
                    std::vector<Lib3MF::sPosition> vertices(mesh.points.size());
                    for (size_t v = 0; v < mesh.points.size(); ++v) vertices[v] = { { toSingle(mesh.points[v].X() * unitScale), toSingle(mesh.points[v].Y() * unitScale), toSingle(mesh.points[v].Z() * unitScale) } };
                    std::vector<Lib3MF::sTriangle> triangles(mesh.triangles.size());
                    for (size_t t = 0; t < mesh.triangles.size(); ++t) triangles[t] = { { mesh.triangles[t][0], mesh.triangles[t][1], mesh.triangles[t][2] } };
                    object = model->AddMeshObject();
                    object->SetName(part.name.toStdString());
                    object->SetPartNumber((layoutMode ? part.sourceId : part.id).toStdString());
                    object->SetGeometry(vertices, triangles);
                    if (!object->IsManifoldAndOriented()) return fail(part.name + ": lib3mf reports the mesh is not manifold and oriented.");
                    // One basematerials entry per (material name, colour). The name is the CAD material identity; displaycolor is the intended
                    // appearance, or the neutral placeholder grey (required by the specification) when no colour was chosen.
                    const auto mapped = plan.settings.filamentMap.find(part.materialName);
                    const int slot = part.materialName.isNotEmpty() && mapped != plan.settings.filamentMap.end() ? mapped->second.slot : 0;
                    if (part.materialName.isNotEmpty() || part.colourArgb.has_value())
                    {
                        const auto colour = part.colourArgb.value_or(0xffcccccc);
                        const auto entryName = part.materialName.isNotEmpty() ? part.materialName : juce::String("(no material)");
                        const auto key = entryName + "|" + juce::String::toHexString((int) (colour & 0xffffff));
                        if (!materialGroup) materialGroup = model->AddBaseMaterialGroup();
                        auto found = materialIndex.find(key);
                        if (found == materialIndex.end()) found = materialIndex.emplace(key, materialGroup->AddMaterial(entryName.toStdString(), wrapper->RGBAToColor((Lib3MF_uint8) ((colour >> 16) & 0xff), (Lib3MF_uint8) ((colour >> 8) & 0xff), (Lib3MF_uint8) (colour & 0xff), 255))).first;
                        object->SetObjectLevelProperty(materialGroup->GetResourceID(), found->second);
                        anyColour = anyColour || part.colourArgb.has_value();
                        if (part.materialName.isNotEmpty() && slot == 0) unmappedMaterials.insert(part.materialName);
                    }
                    if (slot > 0) anyMapped = true;
                    if (part.materialName.isEmpty()) unmaterialled.insert(part.name);
                    if (slot > 0 || layoutMode) slicerObjects.push_back({ object->GetResourceID(), part.name, slot });
                }
                Lib3MF::sTransform transform {};
                for (int axis = 0; axis < 3; ++axis)
                    for (int c = 0; c < 3; ++c) transform.m_Fields[axis][c] = toSingle(part.placement.Value(c + 1, axis + 1));
                for (int c = 0; c < 3; ++c) transform.m_Fields[3][c] = toSingle(part.placement.Value(c + 1, 4) * unitScale);
                if (layoutMode) { const auto offset = plateOffset(part.plate); transform.m_Fields[3][0] += toSingle(offset.first * unitScale); transform.m_Fields[3][1] += toSingle(offset.second * unitScale); }
                auto item = model->AddBuildItem(object.get(), transform);
                item->SetPartNumber(part.id.toStdString());
                if (layoutMode) slicerInstances.push_back({ object->GetResourceID(), instanceCount[object->GetResourceID()]++, part.plate });
            }
            if (layoutMode)
                metadata->AddMetaData("", "Description", ("Manufacturing layout for " + plan.settings.layout->printerName + ": " + juce::String((int) plan.settings.layout->plateNames.size()) + " plate(s)").toStdString(), "string", false);
            if (materialGroup)
                result.warnings.add("3MF records each part's DjehutiCAD material by name, and its intended colour as the displaycolor of that entry (neutral grey when none was chosen), in standard basematerials. Slicers are not required to map it to a filament or a colour: check the filament of every object after import.");
            if (plan.settings.bambuCompatibility && anyColour)
                result.warnings.add("Bambu Studio does not read basematerials colours: in the slicer an object's colour is the colour of the filament assigned to it, so choose filaments of the intended colours.");
            if (plan.settings.bambuCompatibility)
            {
                if (!anyMapped)
                    result.warnings.add("Bambu Studio compatibility is on but no document material has a filament slot, so no filament numbers were written and every object keeps the slicer's default filament. Give each material a slot (for example PETG - Standard = 1) to assign filaments.");
                if (slicerObjects.empty()) {}
                else
                {
                    // Object names, 1-based filament numbers and (layout) plates with their instances; printer, AMS and filament presets stay the slicer's.
                    juce::XmlElement config("config");
                    for (const auto& item : slicerObjects)
                    {
                        auto* object = config.createNewChildElement("object");
                        object->setAttribute("id", (int) item.id);
                        const auto addMetadata = [object](const char* key, const juce::String& value)
                        {
                            auto* entry = object->createNewChildElement("metadata");
                            entry->setAttribute("key", key); entry->setAttribute("value", value);
                        };
                        addMetadata("name", item.name);
                        if (item.slot > 0) addMetadata("extruder", juce::String(item.slot));
                    }
                    if (layoutMode)
                        for (size_t k = 0; k < plan.settings.layout->plateNames.size(); ++k)
                        {
                            auto* plate = config.createNewChildElement("plate");
                            const auto addPlate = [plate](const char* key, const juce::String& value) { auto* entry = plate->createNewChildElement("metadata"); entry->setAttribute("key", key); entry->setAttribute("value", value); };
                            addPlate("plater_id", juce::String((int) k + 1)); addPlate("plater_name", plan.settings.layout->plateNames[k]); addPlate("locked", "false");
                            for (const auto& instance : slicerInstances)
                            {
                                if (instance.plate != (int) k + 1) continue;
                                auto* model_instance = plate->createNewChildElement("model_instance");
                                const auto addInstance = [model_instance](const char* key, const juce::String& value) { auto* entry = model_instance->createNewChildElement("metadata"); entry->setAttribute("key", key); entry->setAttribute("value", value); };
                                addInstance("object_id", juce::String((int) instance.objectId)); addInstance("instance_id", juce::String(instance.instance));
                            }
                        }
                    const auto xml = config.toString();   // includes the XML declaration
                    const auto utf8 = xml.toRawUTF8();
                    std::vector<Lib3MF_uint8> bytes(utf8, utf8 + std::strlen(utf8));
                    model->AddCustomContentType("config", "application/xml");
                    model->AddAttachment("/Metadata/model_settings.config", "http://schemas.djehuticad.dev/package/2025/slicer-model-settings")->ReadFromBuffer(bytes);
                    std::set<int> slotsUsed; for (const auto& item : slicerObjects) slotsUsed.insert(item.slot);
                    for (const auto& pair : plan.settings.filamentMap)
                        if (pair.second.external && slotsUsed.count(pair.second.slot) > 0)
                            result.warnings.add("Filament slot " + juce::String(pair.second.slot) + " (" + pair.first + ") is marked as an external spool. A 3MF cannot say that: choose the external spool for that filament in Bambu Studio.");
                    result.warnings.add("Bambu Studio metadata names a filament number per object (the position in your project's filament list); it does not carry filament presets, colours or AMS slots. If the project has fewer filaments than the highest slot, add filaments in Bambu Studio.");
                }
                for (const auto& name : unmappedMaterials)
                    if (!slicerObjects.empty()) result.warnings.add("Material " + name + " has no filament slot; its objects keep the slicer's default filament.");
                for (const auto& name : unmaterialled)
                    result.warnings.add(name + " has no material in the CAD model (and none to inherit from the body it was made from), so no filament number was written for it: assign it a material, or choose its filament in Bambu Studio.");
            }
            model->QueryWriter("3mf")->WriteToFile(temporaries[0].getFullPathName().toStdString());
        }
        else if (format == CadExportFormat::obj)
        {
            if (!report((total - 1.0) / total, "Writing OBJ")) return fail({});
            juce::String writeError;
            if (!writeObj(plan, shadedMeshes, frame, temporaries[0], temporaries[1], plan.outputs[1].getFileName(), writeError)) return fail(writeError);
            bool hierarchy = false;
            for (const auto& part : plan.parts) hierarchy = hierarchy || part.parentPartId.isNotEmpty();
            if (hierarchy) result.warnings.add("OBJ has no assembly hierarchy or transforms: parts are separate objects with their placements applied to the vertices.");
        }
        else if (format == CadExportFormat::ply)
        {
            if (!report((total - 1.0) / total, "Writing PLY")) return fail({});
            juce::String writeError;
            if (!writePly(plan, shadedMeshes, frame, temporaries[0], writeError)) return fail(writeError);
            if (plan.parts.size() > 1) result.warnings.add("PLY has no objects, names or hierarchy: " + juce::String((int) plan.parts.size()) + " parts were merged into one mesh (part ranges are listed in header comments).");
        }
        else if (format == CadExportFormat::glb || format == CadExportFormat::gltf)
        {
            juce::String writeError;
            const auto written = writeGltf(plan, shadedMeshes, format == CadExportFormat::glb, temporaries[0], writeError,
                                           [&](size_t i) { return report((total - 1.0 + (double) i / (double) plan.parts.size()) / total, "Encoding " + plan.parts[i].name); });
            if (!written) return fail(writeError);
        }
        else
        {
            std::lock_guard<std::mutex> lock(stepMutex());
            // Export-only XCAF document: one product per source body, one named component per part.
            Handle(TDocStd_Document) xdoc;
            const auto app = XCAFApp_Application::GetApplication();
            app->NewDocument("MDTV-XCAF", xdoc);
            const auto shapes = XCAFDoc_DocumentTool::ShapeTool(xdoc->Main());
            std::map<juce::String, TDF_Label> products;
            for (const auto& source : plan.sources) { const auto label = shapes->AddShape(source.shape, Standard_False); TDataStd_Name::Set(label, extended(source.name)); products[source.id] = label; }
            // Document materials travel as STEP material properties (name, plus density only when the material specifies one).
            // The material belongs to the source body, which all of its instances share.
            const auto materials = XCAFDoc_DocumentTool::MaterialTool(xdoc->Main());
            bool stepMaterials = false;
            std::set<juce::String> materialised;
            for (const auto& part : plan.parts)
            {
                if (part.materialName.isEmpty() || !part.materialDensityKgPerM3) continue;
                const auto product = products[part.sourceId];
                if (!materialised.insert(part.sourceId).second) continue;
                materials->SetMaterial(product, new TCollection_HAsciiString(part.materialName.toRawUTF8()), new TCollection_HAsciiString("DjehutiCAD document material"),
                                       *part.materialDensityKgPerM3, new TCollection_HAsciiString("density"), new TCollection_HAsciiString("KG/CUBIC METRE"));
                stepMaterials = true;
            }
            if (!stepMaterials)
                for (const auto& part : plan.parts)
                    if (part.materialName.isNotEmpty() && !part.materialDensityKgPerM3) { result.warnings.add("STEP stores a material together with its density; " + part.materialName + " has no density, so its material is not written to the STEP file."); break; }
            if (plan.parts.size() > 1 || plan.parts.front().instance)
            {
                const auto root = shapes->NewShape();
                TDataStd_Name::Set(root, extended(plan.assemblyName));
                for (const auto& part : plan.parts)
                {
                    const auto component = shapes->AddComponent(root, products[part.sourceId], TopLoc_Location(part.placement));
                    TDataStd_Name::Set(component, extended(part.name));
                }
                shapes->UpdateAssemblies();
            }
            STEPCAFControl_Writer writer;
            writer.SetNameMode(Standard_True);
            StepData_ConfParameters parameters;
            parameters.InitFromStatic();
            // Declared unit (parameters) and the factor that scales the written coordinates (model) are set separately in OCCT;
            // the model keeps the millimetre factor unless it is told, which would write mm numbers under an inch declaration.
            const auto stepUnit = effectiveUnits(plan.settings);
            parameters.WriteUnit = stepUnit == CadExportUnit::centimetre ? UnitsMethods_LengthUnit_Centimeter : stepUnit == CadExportUnit::metre ? UnitsMethods_LengthUnit_Meter : stepUnit == CadExportUnit::inch ? UnitsMethods_LengthUnit_Inch : UnitsMethods_LengthUnit_Millimeter;
            writer.ChangeWriter().Model()->SetWriteLengthUnit(1.0 / unitsPerMillimetre(stepUnit));
            parameters.WriteSchema = StepData_ConfParameters::WriteMode_StepSchema_AP214IS;

            parameters.WriteName = true;
            const bool transferred = writer.Transfer(xdoc, parameters, STEPControl_AsIs, nullptr, indicator->Start());
            const bool written = transferred && !cancelled && writer.Write(temporaries[0].getFullPathName().toRawUTF8()) == IFSelect_RetDone;
            app->Close(xdoc);
            if (cancelled) return fail({});
            if (!written) return fail("The STEP writer could not translate or write the model.");
        }
    }
    catch (const Lib3MF::ELib3MFException& e) { return fail(juce::String("lib3mf: ") + e.what() + "."); }
    catch (const Standard_Failure& e) { return fail(juce::String("OCCT: ") + e.GetMessageString() + "."); }
    catch (const std::exception& e) { return fail(juce::String(e.what()) + "."); }

    if (!report(0.99, "Saving")) return fail({});
    for (int i = 0; i < plan.outputs.size(); ++i)
    {
        if (!finalize(temporaries[i], plan.outputs[i]))
        {
            for (int j = i; j < temporaries.size(); ++j) temporaries[j].deleteFile();
            result.error = "Could not replace " + plan.outputs[i].getFullPathName() + " (is it open in another program?)."
                           + (i > 0 ? juce::String(" ") + juce::String(i) + " earlier file(s) were already saved." : juce::String(" No file was written."));
            return result;
        }
        result.files.add(plan.outputs[i].getFullPathName());
    }
    result.ok = true;
    report(1.0, "Done");
    return result;
}

bool meshLevelsFromJson(const juce::var& args, std::vector<CadMeshQuality>& levels, juce::String& error)
{
    levels.clear();
    const auto parse = [&](const juce::var& spec) -> bool
    {
        CadMeshQuality quality;
        if (spec.isString()) { if (!qualityPreset(spec.toString(), quality, error)) return false; }
        else if (spec.isObject())
        {
            if (!qualityPreset(spec.getProperty("quality", "standard").toString(), quality, error)) return false;
            if (quality.preset == "custom")
            {
                quality.chordalMm = spec.getProperty("chordal_mm", juce::var()).isVoid() ? std::nan("") : (double) spec.getProperty("chordal_mm", 0.0);
                quality.angularDeg = spec.getProperty("angular_deg", juce::var()).isVoid() ? std::nan("") : (double) spec.getProperty("angular_deg", 0.0);
                quality.relative = (bool) spec.getProperty("relative", false);
            }
        }
        else { error = "Each mesh level is a preset name or an object."; return false; }
        if (!validateQuality(quality, error)) return false;
        levels.push_back(quality); return true;
    };
    if (const auto* list = args.getProperty("levels", juce::var()).getArray())
    {
        if (list->isEmpty() || list->size() > 8) { error = "Give one to eight mesh levels."; return false; }
        for (const auto& spec : *list) if (!parse(spec)) return false;
        return true;
    }
    return parse(args);
}

CadMeshReport measureMesh(const CadExportPlan& plan, const std::vector<CadMeshQuality>& levels, const std::function<bool(double, const juce::String&)>& progress)
{
    CadMeshReport report;
    if (plan.sources.empty()) { report.error = "There is nothing to mesh."; return report; }
    const double total = (double) (levels.size() * plan.sources.size());
    double done = 0.0;
    for (const auto& quality : levels)
    {
        CadMeshLevelReport level; level.quality = quality;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        for (const auto& source : plan.sources)
        {
            if (progress && !progress(done++ / total, "Meshing " + source.name)) { report.error = "Cancelled."; return report; }
            CadMeshPartReport part; part.id = source.id; part.name = source.name;
            try
            {
                for (TopExp_Explorer ex(source.shape, TopAbs_SOLID); ex.More(); ex.Next()) ++part.solids;
                if (part.solids == 0) { report.error = source.name + " contains no closed solid."; return report; }
                BRepTools::Clean(source.shape);   // a copy: drop any earlier triangulation so every level meshes from the exact geometry
                IMeshTools_Parameters parameters;
                parameters.Deflection = quality.chordalMm; parameters.Angle = juce::degreesToRadians(quality.angularDeg);
                parameters.Relative = quality.relative ? Standard_True : Standard_False; parameters.InParallel = Standard_False;
                BRepMesh_IncrementalMesh mesher(source.shape, parameters);
                if (!mesher.IsDone()) { report.error = source.name + ": OCCT could not mesh the solid."; return report; }
                MeshData mesh; juce::String meshError;
                if (!extractMesh(source.shape, mesh, meshError)) { report.error = source.name + ": " + meshError + "."; return report; }
                part.triangles = (int) mesh.triangles.size(); part.vertices = (int) mesh.points.size();
                GProp_GProps props; BRepGProp::VolumeProperties(source.shape, props); part.exactVolume = props.Mass();
                part.meshVolume = signedVolume(mesh);
                part.volumeErrorPercent = part.exactVolume > 0.0 ? 100.0 * std::abs(part.meshVolume - part.exactVolume) / part.exactVolume : 0.0;
                double lo[3] { 1e300, 1e300, 1e300 }, hi[3] { -1e300, -1e300, -1e300 };
                for (const auto& point : mesh.points) { const double c[3] { point.X(), point.Y(), point.Z() }; for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], c[k]); hi[k] = std::max(hi[k], c[k]); } }
                Bnd_Box exact; BRepBndLib::AddOptimal(source.shape, exact, false, false);
                double e0[3], e1[3]; exact.Get(e0[0], e0[1], e0[2], e1[0], e1[1], e1[2]);
                for (int k = 0; k < 3; ++k) { part.size[k] = e1[k] - e0[k]; part.boundsErrorMm = std::max({ part.boundsErrorMm, std::abs(lo[k] - e0[k]), std::abs(hi[k] - e1[k]) }); }
            }
            catch (const Standard_Failure& failure) { report.error = source.name + ": " + juce::String(failure.GetMessageString()); return report; }
            level.triangles += part.triangles; level.vertices += part.vertices;
            level.parts.push_back(std::move(part));
        }
        level.milliseconds = juce::Time::getMillisecondCounterHiRes() - started;
        report.levels.push_back(std::move(level));
    }
    report.ok = true;
    return report;
}
}

// cad_mesh: triangle counts and accuracy of the model's parts at one or several mesh quality levels. Reads the document, writes nothing.
juce::var djehuti::cad::CadCommandService::meshCommand(const juce::var& args)
{
    using namespace exporting;
    const auto fail = [](const juce::String& e) { auto* o = new juce::DynamicObject(); o->setProperty("ok", false); o->setProperty("error", e); return juce::var(o); };
    juce::String error; std::vector<CadMeshQuality> levels;
    if (!meshLevelsFromJson(args, levels, error)) return fail(error);
    CadExportSettings settings; settings.format = CadExportFormat::stl;
    const auto parts = args.getProperty("parts", juce::var());
    if (const auto* list = parts.getArray()) for (const auto& p : *list) settings.partIds.addIfNotAlreadyThere(p.toString().trim());
    else settings.partIds.addTokens(parts.toString(), ",", "\"");
    settings.partIds.trim(); settings.partIds.removeEmptyStrings();
    CadExportPlan plan;
    if (!planExport(settings, plan, error)) return fail(error);
    const auto report = measureMesh(plan, levels);
    auto result = report.toVar();
    result.getDynamicObject()->setProperty("scope", plan.scope);
    result.getDynamicObject()->setProperty("note", "Meshes are derived from the exact solids on copies; the document and its parametric features are unchanged.");
    return result;
}
