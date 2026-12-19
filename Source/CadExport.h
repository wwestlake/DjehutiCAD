#pragma once

#include <optional>

#include <JuceHeader.h>
#include "CadEngineAsset.h"
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <functional>
#include <map>
#include <vector>

namespace djehuti::cad
{
class CadDocument;

// Export of evaluated CAD solids: 3MF (lib3mf), binary STL, STEP (OCCT STEPCAFControl), OBJ + MTL, binary PLY and
// glTF 2.0 (.gltf with embedded buffer, or .glb). Export is a read operation: plan() copies the chosen B-rep geometry on
// the message thread without touching the document, and run() meshes, checks and writes those copies on any thread.
enum class CadExportFormat { threeMF, stl, step, glb, obj, ply, gltf };

// Length unit written to the file. glTF is always metres and 3MF/STEP always declare the unit they were given.
enum class CadExportUnit { millimetre, centimetre, metre, inch };

// Printing and real-time mesh tolerances. chordalMm is the largest distance between the mesh and the true surface;
// angularDeg is the largest angle between neighbouring facet normals along a curve.
struct CadMeshQuality
{
    juce::String preset = "standard";   // "standard", "fine", "low", "medium", "high", "detail", "game" or "custom"
    double chordalMm = 0.05, angularDeg = 15.0;
    // false: chordalMm is a distance in millimetres. true: it is a fraction of each edge's or face's own size (OCCT relative deflection), so the
    // same setting gives a proportionate mesh on a small and on a large part; the preset "game" uses it.
    bool relative = false;
};

// A slicer filament slot chosen by the user for one document material: the 1-based position in the slicer project's
// filament list. It lives in the export settings only, never in the material, and is never guessed. "external" records
// that the user feeds that slot from an external spool; a 3MF cannot express that, so it is reported, not written.
struct CadFilamentSlot
{
    int slot = 0;
    bool external = false;
};

// Manufacturing layout export (3MF): the build plates, laid out on the slicer's virtual plate grid, and the printer they are for.
struct CadExportLayout
{
    std::vector<juce::String> plateNames;
    double bedWidthMm = 0.0, bedDepthMm = 0.0;
    juce::String printerId, printerName;
};

struct CadExportSettings
{
    std::optional<CadExportLayout> layout;
    CadExportFormat format = CadExportFormat::threeMF;
    juce::StringArray partIds;   // feature or instance ids; empty = every visible part of the modeled assembly
    bool includeHidden = false;  // allow a named body that is hidden in CAD (Manufacturing Layout, where the user chose it)
    CadMeshQuality quality;
    juce::File output;           // STL with several parts: one file per part beside it, "<name>-<part>.stl"
    bool overwrite = false;
    CadExportUnit units = CadExportUnit::millimetre;   // ignored by glTF/GLB (always metres)
    bool yUp = false;            // Y-up instead of CAD Z-up for STL, OBJ and PLY; glTF/GLB are always Y-up; 3MF and STEP always Z-up
    // 3MF only. On: also write Metadata/model_settings.config, the per-object filament (extruder) assignment that Bambu Studio
    // and OrcaSlicer read, for the materials listed in filamentMap. Off: standard 3MF only. The standard geometry and
    // basematerials are identical either way, and the application name stays "DjehutiCAD".
    bool bambuCompatibility = true;
    std::map<juce::String, CadFilamentSlot> filamentMap;   // by document material name; unmapped materials get no slot
    // glTF/GLB only: Djehuti Engine asset id written to asset.extras.djehuti_asset_id (CadEngineAsset.h). Empty = use
    // the id the document has linked to this export's scope, if any. Ignored by the other formats.
    juce::String djehutiAssetId;
    // glTF/GLB only: one root node, named after the export scope, holds every part, so the file imports as one object whose
    // parts stay separate nodes (the Engine makes one Object Definition per root node). Off: each top-level part is a root.
    bool singleRoot = false;
};

// One exported part: a copy of a source body and the placement applied to it exactly once.
struct CadExportPart
{
    juce::String id, name, sourceId;
    juce::String materialName;    // document material assigned to the source body; empty when none
    std::optional<double> materialDensityKgPerM3;   // that material's density when specified; never defaulted
    std::optional<juce::uint32> colourArgb;   // intended appearance colour (opaque ARGB); independent of material and filament
    int plate = 0;                            // 1-based build plate in a layout export; 0 = not a layout export
    bool instance = false;
    gp_Trsf placement;
    double min[3] {}, max[3] {};   // placed bounds, mm
    // Hierarchical assembly & pivot representation (especially for glTF / game-ready export)
    bool hasPivot = false;
    gp_Trsf pivotFrame;           // world frame of pivot/joint (mm)
    juce::String parentPartId;    // empty if parent is root / world
};

struct CadExportSource
{
    juce::String id, name;
    TopoDS_Shape shape;   // independent copy (geometry included); never shared with the live document
    // Stable surface id of each face of the copy: the document's persistent face token (CadFaceOrigins), e.g.
    // "box1/surface:3". Faces without a token are named "<source id>/face:<n>" by TopExp order at export time.
    std::vector<std::pair<TopoDS_Shape, juce::String>> surfaceIds;
};

struct CadExportPlan
{
    CadExportSettings settings;
    juce::String scope, assemblyName;   // human-readable scope, and the STEP/3MF assembly name
    std::vector<CadExportSource> sources;
    std::vector<CadExportPart> parts;
    double min[3] {}, max[3] {};
    juce::Array<juce::File> outputs;   // destination per part for STL, else one file
    // glTF/GLB: the Engine asset id written into the file (empty = none, the Engine mints one on first import), the
    // document scope key it is linked under, and where it came from: "settings", "document" or empty.
    juce::String djehutiAssetId, djehutiAssetScope, djehutiAssetSource;
};

struct CadExportPartReport
{
    juce::String id, name, material;
    int solids = 0, triangles = 0, vertices = 0;
    double size[3] {}, solidVolume = 0.0, meshVolume = 0.0;
    juce::StringArray warnings;
};

// Mesh sizes at one or several quality settings, from the same authoritative geometry. Measured on copies: the document is never changed.
struct CadMeshPartReport
{
    juce::String id, name;
    int solids = 0, triangles = 0, vertices = 0;
    double exactVolume = 0.0, meshVolume = 0.0, volumeErrorPercent = 0.0;
    double boundsErrorMm = 0.0;   // largest difference between the mesh's bounding box and the exact solid's, per side
    double size[3] {};
};
struct CadMeshLevelReport
{
    CadMeshQuality quality;
    std::vector<CadMeshPartReport> parts;
    int triangles = 0, vertices = 0;
    double milliseconds = 0.0;
};
struct CadMeshReport
{
    bool ok = false;
    juce::String error;
    std::vector<CadMeshLevelReport> levels;
    juce::var toVar() const;
};

struct CadExportResult
{
    bool ok = false, cancelled = false;
    juce::String error;
    juce::StringArray files, warnings;
    std::vector<CadExportPartReport> parts;
    double size[3] {};
    juce::var toVar(const CadExportPlan& plan) const;
};

namespace exporting
{
juce::String formatName(CadExportFormat format);    // "3MF", "Binary STL", "STEP AP214"
juce::String formatKey(CadExportFormat format);     // "3mf", "stl", "step"
juce::String extension(CadExportFormat format);     // ".3mf", ".stl", ".step", ".glb", ".obj", ".ply", ".gltf"
bool parseFormat(const juce::String& text, CadExportFormat& format);
juce::String unitKey(CadExportUnit unit);           // "mm", "cm", "m", "in"
juce::String unitName(CadExportUnit unit);          // "millimetres" ...
bool parseUnit(const juce::String& text, CadExportUnit& unit);
double unitsPerMillimetre(CadExportUnit unit);
// What the file really contains once format rules are applied (glTF: metres and Y-up; 3MF/STEP: Z-up).
CadExportUnit effectiveUnits(const CadExportSettings& settings);
bool effectiveYUp(const CadExportSettings& settings);
bool qualityPreset(const juce::String& name, CadMeshQuality& quality, juce::String& error);
// "PETG - Standard = 1; TPU 95A = 2 external": material name = slot [external], separated by ';' or new lines.
bool parseFilamentMap(const juce::String& text, std::map<juce::String, CadFilamentSlot>& map, juce::String& error);
bool validateQuality(const CadMeshQuality& quality, juce::String& error);
// Quality levels from tool arguments: "levels": ["game", "detail", { quality: "custom", chordal_mm, angular_deg, relative }], or one level from
// top-level quality / chordal_mm / angular_deg / relative. At most eight levels.
bool meshLevelsFromJson(const juce::var& args, std::vector<CadMeshQuality>& levels, juce::String& error);
// Any thread, on the plan's geometry copies. Meshes every source body at each level and reports triangle counts and accuracy. Writes nothing.
CadMeshReport measureMesh(const CadExportPlan& plan, const std::vector<CadMeshQuality>& levels, const std::function<bool(double, const juce::String&)>& progress = {});
// Arguments shared by the agent tool, FRust and nodes:
// { format, path, parts: [ids] or "a,b", quality: low|standard|fine|custom, chordal_mm, angular_deg, units: mm|cm|m|in,
//   up_axis: "z"|"y", overwrite, bambu: true|false (3MF, default true),
//   filament_map: { "<material name>": slot | { slot, external } } or the text form of parseFilamentMap,
//   djehuti_asset_id: "asset:<uuid>" (glTF/GLB only) }
bool settingsFromJson(const juce::var& args, CadExportSettings& settings, juce::String& error);
// Message thread. Resolves the parts, copies their geometry and computes placed bounds and destinations.
// With no output file it only previews the parts and bounds (outputs stays empty).
bool plan(const CadDocument& document, const CadExportSettings& settings, CadExportPlan& plan, juce::String& error);
// Any thread. progress(fraction, stage) returns false to cancel. Writes through temporary files.
CadExportResult run(const CadExportPlan& plan, const std::function<bool(double, const juce::String&)>& progress = {});
}
}
