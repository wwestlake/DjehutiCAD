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

struct LayoutPlate { juce::String id, name; };
// One physical part in the layout. Quantity is the number of items that refer to it.
struct LayoutPart
{
    juce::String partId;
    int orientX = 0, orientY = 0;                // degrees, multiples of 90: how the part lies before it is turned about Z
    std::optional<juce::uint32> colourOverride;  // manufacturing colour; empty inherits the CAD appearance colour
};
struct LayoutItem { juce::String id, partId, plateId; double x = 0.0, y = 0.0, rotZ = 0.0; };   // x, y: centre of the footprint on the plate

struct Layout
{
    juce::String printerId;
    double spacingMm = 5.0, snapMm = 1.0;
    std::vector<LayoutPlate> plates;
    std::vector<LayoutPart> parts;
    std::vector<LayoutItem> items;
    int nextNumber = 1;
    bool empty() const { return plates.empty() && parts.empty() && items.empty() && printerId.isEmpty(); }
    const LayoutPart* findPart(const juce::String& partId) const;
    LayoutPart* findPart(const juce::String& partId);
    const LayoutItem* findItem(const juce::String& id) const;
    LayoutItem* findItem(const juce::String& id);
    const LayoutPlate* findPlate(const juce::String& id) const;
    int quantity(const juce::String& partId) const;
    int plateIndex(const juce::String& plateId) const;   // 0-based, -1 when unknown
};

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
    std::optional<juce::uint32> cadColour;
    TopoDS_Shape shape;
    std::vector<gp_Pnt> points;
};
using Geometry = std::map<juce::String, PartGeometry>;
bool extractParts(const CadDocument& document, Geometry& geometry, juce::String& error);

// A part turned by its orientation (before the free turn about Z): convex hull of its footprint and its Z extent.
struct OrientedPart { std::vector<Pt> hull; double zMin = 0.0, zMax = 0.0; };
OrientedPart orient(const PartGeometry& part, int orientX, int orientY);
// Placement of one item: orientation, turn about Z, and translation so the footprint centre sits at (x, y) and the part rests on the plate.
gp_Trsf itemTransform(const PartGeometry& part, const LayoutPart& layoutPart, const LayoutItem& item);
gp_Trsf itemTransform(const OrientedPart& oriented, const LayoutPart& layoutPart, const LayoutItem& item);   // with a cached orientation
// The item's footprint on its plate: the hull turned by rotZ and placed at (x, y).
std::vector<Pt> footprint(const OrientedPart& part, const LayoutItem& item);
Rect boundsOf(const std::vector<Pt>& polygon);
double hullArea(const std::vector<Pt>& polygon);

enum Issue { outsideBed = 1, tooTall = 2, collides = 4, inRestrictedArea = 8, sourceMissing = 16 };
// Per item: bitmask of Issue. The footprint is the convex hull of the part's projection, not its bounding box.
std::map<juce::String, int> evaluate(const Layout& layout, const Geometry& geometry, const PrinterProfile& printer);
juce::String describeIssues(int issues);

// ---- Layout operations (pure edits of a Layout value) ----
Layout createFromParts(const Geometry& geometry, const PrinterProfile& printer);   // one plate, quantity 1 each, arranged
juce::String addPlate(Layout& layout, const juce::String& name = {});
bool removePlate(Layout& layout, const juce::String& plateId, const juce::String& moveItemsTo, juce::String& error);
juce::String duplicatePlate(Layout& layout, const juce::String& plateId, juce::String& error);   // copies items; quantities rise
bool renamePlate(Layout& layout, const juce::String& plateId, const juce::String& name, juce::String& error);
bool moveItems(Layout& layout, const juce::StringArray& itemIds, const juce::String& plateId, juce::String& error);
bool setQuantity(Layout& layout, const juce::String& partId, int quantity, const juce::String& plateId, juce::String& error);
bool setPose(Layout& layout, const juce::String& itemId, double x, double y, double rotZ, juce::String& error);
bool setOrientation(Layout& layout, const juce::String& partId, int orientX, int orientY, juce::String& error);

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
