#pragma once

#include <JuceHeader.h>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <map>
#include <optional>
#include <vector>

namespace djehuti::cad
{
class CadDocument;
struct CadExportPlan;
struct CadExportSettings;

// Manufacturing layout: how the physical parts of a finished CAD model are arranged on build plates for production.
//
// The layout is a separate, authored document record. It refers to the physical solids of the model (the visible bodies and
// instances the exporter would write, never feature history) by id, and never changes them. Printer specifications and
// printer-specific export adapters are separate from the layout: the layout only names a profile id and reads its bed
// geometry. Appearance colour belongs to the CAD model (a default per part); the layout may override it per part.
namespace mfg
{
struct Pt { double x = 0.0, y = 0.0; };
struct Rect { double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0; };

// A printer: bed geometry and capabilities, with where the numbers came from. Bed coordinates are millimetres with the
// origin at the front-left corner of the printable area.
struct PrinterProfile
{
    juce::String id, manufacturer, model;
    juce::String technology = "FDM";          // supported manufacturing technology
    double bedWidthMm = 0.0, bedDepthMm = 0.0, maxHeightMm = 0.0;
    std::vector<Rect> excluded;               // restricted areas inside the bed rectangle
    int extruders = 1;
    juce::String materialHandling;            // e.g. "Direct-drive extruder; AMS multi-spool feeder supported"
    juce::String exportAdapter;               // "bambu-3mf" selects the Bambu Studio project adapter; empty = standard 3MF only
    juce::String exportNotes;                 // printer-specific project-export requirements and limits
    juce::String sourceName, sourceUrl, sourceVersion;
    bool builtIn = false;
    bool usable() const { return bedWidthMm > 0.0 && bedDepthMm > 0.0 && maxHeightMm > 0.0; }
};

std::vector<PrinterProfile> builtInPrinters();
juce::var printerToJson(const PrinterProfile& printer);
bool printerFromJson(const juce::var& json, PrinterProfile& printer, juce::String& error);
bool validatePrinter(const PrinterProfile& printer, juce::String& error);

// Built-in profiles plus user profiles stored as JSON (custom profiles may not reuse a built-in id).
class PrinterCatalog
{
public:
    explicit PrinterCatalog(juce::File userFile = {});
    const std::vector<PrinterProfile>& all() const { return profiles; }
    const PrinterProfile* find(const juce::String& id) const;
    bool save(const PrinterProfile& custom, juce::String& error);      // creates or replaces a custom profile
    bool remove(const juce::String& id, juce::String& error);          // custom profiles only
    static juce::File defaultUserFile();
private:
    void load();
    juce::File file;
    std::vector<PrinterProfile> profiles;
};

// The physical printing surface on a plate (textured PEI, an engineering plate, a user's own sheet). It is separate from the printer:
// the printer profile owns the machine dimensions, build volume and restrictions; a surface only describes what is printed on.
// Optional numbers are 0 when the maker did not publish them; nothing is invented for built-in entries.
struct BuildSurface
{
    juce::String id, name, manufacturer, material, compatibleMaterials, sourceName;
    double tempMinC = 0.0, tempMaxC = 0.0;               // recommended bed temperature range; 0 = not specified
    double usableWidthMm = 0.0, usableDepthMm = 0.0;     // printable area on this surface; 0 = the printer's whole bed
    bool builtIn = false;
};
std::vector<BuildSurface> builtInSurfaces(const PrinterProfile& printer);   // the surfaces the printer's maker offers (Bambu Studio's bed types for Bambu printers)

struct LayoutPlate { juce::String id, name, surfaceId; };   // surfaceId: a built-in or custom BuildSurface id; empty = not specified
// One physical part in the layout. Quantity is the number of items that refer to it.
struct LayoutPart
{
    juce::String partId;
    double orientX = 0.0, orientY = 0.0;         // degrees: the part's own orientation, shared by its copies (about X first, then Y, before the turn about Z)
    std::optional<juce::uint32> colourOverride;  // manufacturing colour; empty inherits the CAD appearance colour
    juce::String name;                           // manufacturing name; empty shows the CAD part's name. Never renames the CAD feature
};
// One copy of a part on a plate. Full 3-D placement, in plate coordinates (origin at the plate's front-left corner, X right, Y back, Z up):
//   x, y   centre of the footprint (the part's projection on the plate), mm
//   z      height of the part's lowest point above the plate surface, mm; 0 = resting on the plate, above 0 = raised for a supported print
//   rotZ   turn about Z, degrees
//   rotX, rotY   this copy's own turn about X and Y, degrees, added to the part's orientX and orientY
// Orientation is the rotation Rz(rotZ) . Ry(orientY + rotY) . Rx(orientX + rotX), about the fixed plate axes through the part's origin; the part is
// then moved so that its footprint centre is at (x, y) and its lowest point is z above the plate. Nothing here ever touches the CAD model.
struct LayoutItem { juce::String id, partId, plateId; double x = 0.0, y = 0.0, rotZ = 0.0, rotX = 0.0, rotY = 0.0, z = 0.0; };
struct Rotation { double x = 0.0, y = 0.0, z = 0.0; };   // degrees about X, Y and Z, in the order X, Y, Z about fixed axes

struct Layout
{
    juce::String printerId;
    double spacingMm = 5.0, snapMm = 1.0;
    std::vector<LayoutPlate> plates;
    std::vector<LayoutPart> parts;
    std::vector<LayoutItem> items;
    int nextNumber = 1;
    // false: the layout takes the finished CAD bodies and Update from Model adds new ones. true: the user chose the source parts, and only they are used.
    bool sourcesChosen = false;
    std::vector<BuildSurface> customSurfaces;   // user-defined surfaces, saved with the project
    juce::String displayUnit = "mm";            // "mm" or "in" (the keys the export units use); positions are always stored in millimetres
    bool showGrid = true, showCards = true;     // viewport aids; never part of the exported geometry
    juce::String filamentMap;                   // the user's "material = filament number" text for the export, kept with the layout (see exporting::parseFilamentMap)
    bool empty() const { return plates.empty() && parts.empty() && items.empty() && printerId.isEmpty(); }
    const BuildSurface* findCustomSurface(const juce::String& id) const;
    const LayoutPart* findPart(const juce::String& partId) const;
    LayoutPart* findPart(const juce::String& partId);
    const LayoutItem* findItem(const juce::String& id) const;
    LayoutItem* findItem(const juce::String& id);
    const LayoutPlate* findPlate(const juce::String& id) const;
    int quantity(const juce::String& partId) const;
    int plateIndex(const juce::String& plateId) const;   // 0-based, -1 when unknown
};

// The surface a plate uses (custom surfaces first, then the printer's own); null when none is chosen or the id is unknown.
const BuildSurface* surfaceOf(const Layout& layout, const juce::String& plateId, const PrinterProfile& printer, std::vector<BuildSurface>& storage);
// Usable area on a plate: the surface's own size when it gives one, never larger than the printer's bed.
std::pair<double, double> usableArea(const BuildSurface* surface, const PrinterProfile& printer);

// ---- Display units. Millimetres are authoritative; inches only change what is shown and typed. ----
bool isInches(const Layout& layout);
double toDisplay(double mm, const Layout& layout);
double fromDisplay(double value, const Layout& layout);
juce::String unitSuffix(const Layout& layout);                         // "mm" or "in"
juce::String formatLength(double mm, const Layout& layout);            // "256 mm", "10.079 in"
juce::String formatNumber(double mm, const Layout& layout);            // the number only, for editable fields
struct GridSteps { double minorMm, majorMm, referenceMm; };
GridSteps gridSteps(const Layout& layout);                             // mm: 1/10/50; inches: 0.1/1/5 in

// Document record: default appearance colour per CAD part (ARGB) and the manufacturing layout.
struct ManufacturingData
{
    static constexpr int kSchemaVersion = 1;
    std::map<juce::String, juce::uint32> appearance;
    Layout layout;
    bool empty() const { return appearance.empty() && layout.empty(); }
};
juce::var toJson(const ManufacturingData& data);
bool fromJson(const juce::var& json, ManufacturingData& data, juce::String& error);
juce::String colourToHex(juce::uint32 argb);                         // "#RRGGBB" (alpha dropped; colours are opaque)
bool colourFromText(const juce::String& text, juce::uint32& argb);   // "#RRGGBB", "RRGGBB", "#RGB" or a CSS/JUCE colour name

// ---- Geometry (message thread; reads the document, never changes it) ----

// A physical part in assembly coordinates: its solid with the placement applied, plus a coarse point cloud for footprints.
struct PartGeometry
{
    juce::String partId, name, materialName;
    juce::String materialFrom;   // the CAD body the material was taken from when the part itself has none (the body it was made from); empty when assigned directly
    std::optional<juce::uint32> cadColour;
    TopoDS_Shape shape;
    std::vector<gp_Pnt> points;
};
using Geometry = std::map<juce::String, PartGeometry>;
bool extractParts(const CadDocument& document, Geometry& geometry, juce::String& error);

// The materials the layout's parts are made of, in the order they first appear in the layout, with the parts that use each and how many copies there are.
// Parts without any material are returned separately (they cannot be given a filament number).
struct LayoutMaterial { juce::String name; juce::StringArray partNames; int copies = 0; };
std::vector<LayoutMaterial> layoutMaterials(const Layout& layout, const Geometry& geometry, juce::StringArray* partsWithoutMaterial = nullptr);
// Filament numbers for the materials the user has not numbered: the lowest free number, in the order the materials first appear (a material is never guessed
// to be a particular filament; the numbers are the positions in the slicer's filament list and are shown to the user).
std::map<juce::String, int> defaultFilamentNumbers(const Layout& layout, const Geometry& geometry, const std::map<juce::String, int>& typed);

// ---- Source parts: which CAD bodies are manufactured ----
// Every solid body (or assembly instance) of the model that could be a part, told apart as the user sees them:
//   "finished"      visible and not an input of any other feature
//   "intermediate"  an input of another feature (the operand of a Boolean, the target of a hole, fillet, text ...)
//   "hidden"        hidden in the CAD workspace and not an input of anything
// Identity is the feature (or instance) id, never the display name, so renaming never breaks a layout.
struct SourceInfo { juce::String id, name, kind, note; bool instance = false; };
std::vector<SourceInfo> listSources(const CadDocument& document);
std::vector<juce::String> defaultSources(const CadDocument& document);   // the finished bodies

struct SourceState
{
    juce::String id;          // as stored in the layout
    juce::String resolvedId;  // the body it stands for now (differs from id when the CAD body was replaced)
    juce::String name;        // current CAD name
    juce::String state;       // "ok", "replaced", "ambiguous", "missing" or "notSolid"
    juce::String message;     // a plain-language account, empty when ok
};
// Checks each id against the model. A source that is hidden because another feature consumed it (a Boolean, a cut that removed the bottom, a
// fillet) follows its single successor, so editing a body does not orphan its layout entries; with several successors it is reported.
std::vector<SourceState> resolveSources(const CadDocument& document, const std::vector<juce::String>& ids);
struct SourceProblem { juce::String id, message; };
// Geometry of exactly these bodies (a hidden one is allowed when it was chosen). A body that cannot be used is reported, the rest still load.
bool extractSources(const CadDocument& document, const std::vector<juce::String>& ids, Geometry& geometry, std::vector<SourceProblem>& problems);
// The layout's entries for oldId (part, copies) now belong to newId; quantity, orientation, name, colour and every pose are kept.
bool relinkSource(Layout& layout, const juce::String& oldId, const juce::String& newId);
// Replaces the chosen source parts: new ones join the first plate (one copy, arranged), removed ones leave with their copies. Marks the choice as explicit.
struct SourceChange { int added = 0, removed = 0; };
SourceChange applySources(Layout& layout, const std::vector<juce::String>& ids, const Geometry& geometry, const PrinterProfile& printer);

// A part turned by its orientation (before the free turn about Z): convex hull of its footprint and its Z extent.
struct OrientedPart { std::vector<Pt> hull; double zMin = 0.0, zMax = 0.0; };
OrientedPart orient(const PartGeometry& part, double orientX, double orientY);
// The orientation of one copy: the part's orientation plus the copy's own turns, and its free turn about Z.
Rotation rotationOf(const LayoutPart& part, const LayoutItem& item);
OrientedPart orientItem(const PartGeometry& part, const LayoutPart& layoutPart, const LayoutItem& item);
// Rz(z) . Ry(y) . Rx(x) about the origin, and the angles of a rotation back in that form (y in -90..90, the others in -180..180).
gp_Trsf rotationTrsf(const Rotation& rotation);
Rotation decomposeRotation(const gp_Trsf& rotation);
// Placement of one item: orientation, turn about Z, and translation so the footprint centre sits at (x, y) and the part rests on the plate.
gp_Trsf itemTransform(const PartGeometry& part, const LayoutPart& layoutPart, const LayoutItem& item);
gp_Trsf itemTransform(const OrientedPart& oriented, const LayoutPart& layoutPart, const LayoutItem& item);   // with a cached orientation
// The item's footprint on its plate: the hull turned by rotZ and placed at (x, y).
std::vector<Pt> footprint(const OrientedPart& part, const LayoutItem& item);
Rect boundsOf(const std::vector<Pt>& polygon);
double hullArea(const std::vector<Pt>& polygon);

enum Issue { outsideBed = 1, tooTall = 2, collides = 4, inRestrictedArea = 8, sourceMissing = 16, belowPlate = 32 };
// Per item: bitmask of Issue. The footprint is the convex hull of the part's projection, not its bounding box.
std::map<juce::String, int> evaluate(const Layout& layout, const Geometry& geometry, const PrinterProfile& printer);
juce::String describeIssues(int issues);

// ---- Layout operations (pure edits of a Layout value) ----
Layout createFromParts(const Geometry& geometry, const PrinterProfile& printer);   // one plate, quantity 1 each, arranged
juce::String addPlate(Layout& layout, const juce::String& name = {});
bool removePlate(Layout& layout, const juce::String& plateId, const juce::String& moveItemsTo, juce::String& error);
juce::String duplicatePlate(Layout& layout, const juce::String& plateId, juce::String& error);   // copies items; quantities rise
bool setPlateSurface(Layout& layout, const juce::String& plateId, const juce::String& surfaceId, const PrinterProfile& printer, juce::String& error);   // empty = not specified
bool saveCustomSurface(Layout& layout, const BuildSurface& surface, juce::String& error);   // creates or replaces a custom surface
bool setDisplayUnit(Layout& layout, const juce::String& unit, juce::String& error);          // "mm" or "in"
bool renamePlate(Layout& layout, const juce::String& plateId, const juce::String& name, juce::String& error);
bool moveItems(Layout& layout, const juce::StringArray& itemIds, const juce::String& plateId, juce::String& error);
bool setQuantity(Layout& layout, const juce::String& partId, int quantity, const juce::String& plateId, juce::String& error);
bool setPose(Layout& layout, const juce::String& itemId, double x, double y, double rotZ, juce::String& error);
bool setPartName(Layout& layout, const juce::String& partId, const juce::String& name, juce::String& error);   // empty restores the CAD name
int restoreParts(Layout& layout, const juce::String& plateId);   // one copy of every part that has none; returns how many parts came back
bool setOrientation(Layout& layout, const juce::String& partId, double orientX, double orientY, juce::String& error);   // the part's shared orientation, any angle
bool setPose(Layout& layout, const juce::String& itemId, double x, double y, double z, double rotZ, juce::String& error);   // plate coordinates, see LayoutItem
// Sets the full orientation of the copies (X, Y, Z in the documented order). allCopies: every copy of their parts takes it as the part's orientation, so
// replicas need no manual turning; otherwise only these copies are turned (their own offsets). Positions are kept.
bool setItemRotation(Layout& layout, const juce::StringArray& itemIds, const Rotation& rotation, bool allCopies, juce::String& error);
// Turns the copies about a fixed plate axis ('x', 'y' or 'z') by degrees, composed with their current orientation (compound rotations).
bool turnItems(Layout& layout, const juce::StringArray& itemIds, char axis, double degrees, bool allCopies, juce::String& error);
bool resetOrientation(Layout& layout, const juce::StringArray& itemIds, bool allCopies, juce::String& error);
// Place on Plate: the copies' lowest points touch the plate surface (z = 0); orientation and x, y are kept. Returns how many moved.
int placeOnPlate(Layout& layout, const juce::StringArray& itemIds);

struct ArrangeResult { int placed = 0, unplaced = 0, platesUsed = 0; juce::StringArray notes; };
// Automatic arrangement on the printer's printable region: bottom-left placement of convex-hull footprints with rotation
// search and the layout's spacing, adding plates when a plate is full. Parts taller than the printer, or larger than the bed,
// are left in place and reported. No 3-D stacking. keepExisting leaves already valid items where they are.
ArrangeResult arrange(Layout& layout, const Geometry& geometry, const PrinterProfile& printer, bool keepExisting);

enum class Align { left, right, front, back, centreX, centreY };
bool alignItems(Layout& layout, const Geometry& geometry, const juce::StringArray& itemIds, Align mode, juce::String& error);
bool distributeItems(Layout& layout, const Geometry& geometry, const juce::StringArray& itemIds, bool alongX, juce::String& error);
bool gridArrange(Layout& layout, const Geometry& geometry, const juce::StringArray& itemIds, const PrinterProfile& printer, juce::String& error);
bool snapItems(Layout& layout, const juce::StringArray& itemIds, juce::String& error);

// ---- Export ----
struct ExportOptions
{
    juce::File output;
    bool overwrite = true;
    bool bambuCompatibility = true;                       // adapter-specific project metadata, when the printer profile has one
    std::map<juce::String, int> filamentSlotByMaterial;   // explicit user mapping: material name -> filament number
    std::map<juce::String, bool> externalByMaterial;
};
// Builds an export plan from the layout (the CAD model is not touched). The plan runs through exporting::run().
bool planLayoutExport(const CadDocument& document, const Layout& layout, const Geometry& geometry, const PrinterProfile& printer,
                      const ExportOptions& options, CadExportPlan& plan, juce::String& error);
}
}
