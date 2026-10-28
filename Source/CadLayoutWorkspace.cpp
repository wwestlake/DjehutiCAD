#include "CadLayoutWorkspace.h"
#include "CadExport.h"
#include "CadExportMesh.h"

#include <BRepMesh_IncrementalMesh.hxx>

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

using namespace djehuti::cad;

namespace
{
const juce::Colour kBack(0xff171b20), kPanel(0xff1d2329), kLine(0xff2f3a44), kText(0xffd7dde3), kDim(0xff8b97a3), kError(0xffff8a80), kGood(0xff8fd19e), kAccent(0xffffd34d);
constexpr juce::uint32 kDefaultPartColour = 0xff2e9ec7;   // the viewport's default body colour
constexpr juce::uint64 kLayoutDocumentInstance = 0x4c41594f55540001ull;   // "LAYOUT": not a CAD document instance
const juce::String kPartPrefix = "part:", kPlatePrefix = "plate:", kFramePrefix = "frame:", kZonePrefix = "zone:";

void addBox(CadMesh& mesh, float x0, float y0, float z0, float x1, float y1, float z1)
{
    const auto face = [&](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, std::array<float, 3> d, std::array<float, 3> n)
    {
        const auto base = (std::uint32_t) (mesh.vertices.size() / 6);
        for (const auto& p : { a, b, c, d }) { for (float v : p) mesh.vertices.push_back(v); for (float v : n) mesh.vertices.push_back(v); }
        for (auto i : { 0u, 1u, 2u, 0u, 2u, 3u }) mesh.indices.push_back(base + i);
    };
    face({ x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 });
    face({ x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y0, z0 }, { 0, 0, -1 });
    face({ x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 }, { 1, 0, 0 });
    face({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 });
    face({ x0, y1, z0 }, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { 0, 1, 0 });
    face({ x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 });
}

CadMesh boxMesh(const juce::String& id, float x0, float y0, float z0, float x1, float y1, float z1)
{
    CadMesh mesh; mesh.featureId = id; addBox(mesh, x0, y0, z0, x1, y1, z1);
    return mesh;
}

std::array<float, 16> columnMajor(const gp_Trsf& t, double dx, double dy)
{
    std::array<float, 16> m {};
    for (int r = 0; r < 3; ++r) { for (int c = 0; c < 3; ++c) m[(size_t) (c * 4 + r)] = (float) t.Value(r + 1, c + 1); }
    m[12] = (float) (t.Value(1, 4) + dx); m[13] = (float) (t.Value(2, 4) + dy); m[14] = (float) t.Value(3, 4); m[15] = 1.0f;
    return m;
}

juce::TextButton* styled(juce::TextButton& b, const juce::String& tip) { b.setTooltip(tip); return &b; }
}

//==============================================================================
// Names and counts of the plates, drawn over the 3-D scene where the plates are, with the active plate outlined.
class CadLayoutWorkspace::Overlay final : public juce::Component
{
public:
    explicit Overlay(CadLayoutWorkspace& o) : owner(o) { setInterceptsMouseClicks(false, false); }
    void paint(juce::Graphics& g) override
    {
        const auto* printer = owner.printer();
        if (printer == nullptr) return;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            const auto origin = owner.plateOrigin((int) k);
            const bool active = owner.current.plates[k].id == owner.activePlate;
            const std::array<std::array<float, 3>, 4> corners { { { (float) origin.first, (float) origin.second, 0.0f }, { (float) (origin.first + printer->bedWidthMm), (float) origin.second, 0.0f },
                                                                   { (float) (origin.first + printer->bedWidthMm), (float) (origin.second + printer->bedDepthMm), 0.0f }, { (float) origin.first, (float) (origin.second + printer->bedDepthMm), 0.0f } } };
            juce::Point<float> s[4]; bool ok = true;
            for (int i = 0; i < 4; ++i) ok = ok && owner.view.worldToScreen(corners[(size_t) i], s[i]);
            if (!ok) continue;
            if (active) { juce::Path p; p.startNewSubPath(s[0]); for (int i = 1; i < 4; ++i) p.lineTo(s[i]); p.closeSubPath(); g.setColour(kAccent.withAlpha(0.9f)); g.strokePath(p, juce::PathStrokeType(2.0f)); }
            int count = 0, bad = 0;
            for (const auto& item : owner.current.items) if (item.plateId == owner.current.plates[k].id) { ++count; const auto f = owner.issues.find(item.id); if (f != owner.issues.end() && f->second != 0) ++bad; }
            const auto text = owner.current.plates[k].name + "  (" + juce::String(count) + ")" + (bad > 0 ? "   ! " + juce::String(bad) : juce::String());
            const juce::Point<float> anchor { juce::jmin(s[0].x, s[3].x), juce::jmax(s[0].y, s[1].y) + 4.0f };
            const auto box = juce::Rectangle<float>(anchor.x, anchor.y, (float) juce::jmax(60, (int) g.getCurrentFont().getStringWidth(text) + 16), 20.0f);
            g.setColour(juce::Colour(0xd0151d24)); g.fillRoundedRectangle(box, 4.0f);
            g.setColour(bad > 0 ? kError : active ? kAccent : kText); g.setFont(13.0f); g.drawText(text, box.toNearestInt(), juce::Justification::centred);
        }
        g.setColour(juce::Colour(0xff8fa4ad)); g.setFont(12.0f);
        g.drawFittedText("Left-drag a part to move it (drop it on another plate to move it there) | drag empty space to orbit | right-drag or Shift-drag to pan | wheel zooms | Del deletes, Ctrl+D copies, R rotates 90 deg, A arranges",
                         10, 26, getWidth() - 20, 18, juce::Justification::left, 1);
    }
private:
    CadLayoutWorkspace& owner;
};

// A row of plate chips under the scene: click to select, double-click to focus, wheel to scroll many plates.
class CadLayoutWorkspace::PlateStrip final : public juce::Component
{
public:
    explicit PlateStrip(CadLayoutWorkspace& o) : owner(o) {}
    void paint(juce::Graphics& g) override
    {
        g.fillAll(kPanel);
        int x = 8 - scroll;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            const auto& plate = owner.current.plates[k];
            const bool active = plate.id == owner.activePlate;
            int count = 0, bad = 0; for (const auto& i : owner.current.items) if (i.plateId == plate.id) { ++count; const auto f = owner.issues.find(i.id); if (f != owner.issues.end() && f->second != 0) ++bad; }
            const auto text = plate.name + " - " + juce::String(count);
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(text) + 20);
            const juce::Rectangle<float> r((float) x, 4.0f, (float) w, (float) getHeight() - 8.0f);
            g.setColour(active ? juce::Colour(0xff3a4a2a) : juce::Colour(0xff252d35)); g.fillRoundedRectangle(r, 5.0f);
            g.setColour(bad > 0 ? kError : active ? kAccent : kLine); g.drawRoundedRectangle(r, 5.0f, active || bad > 0 ? 2.0f : 1.0f);
            g.setColour(kText); g.setFont(13.0f); g.drawText(text, r.toNearestInt(), juce::Justification::centred);
            x += w + 6;
        }
        total = x + scroll;
    }
    void mouseDown(const juce::MouseEvent& e) override { pick(e.position, e.getNumberOfClicks() > 1, e.mods.isPopupMenu()); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { scroll = juce::jlimit(0, juce::jmax(0, total - getWidth()), scroll - (int) (w.deltaY * 200.0f) - (int) (w.deltaX * 200.0f)); repaint(); }
    void reveal(int index)
    {
        int x = 8;
        for (int k = 0; k < (int) owner.current.plates.size(); ++k)
        {
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(owner.current.plates[(size_t) k].name + " - 00") + 20);
            if (k == index) { if (x - scroll < 0) scroll = x - 8; else if (x + w - scroll > getWidth()) scroll = x + w - getWidth() + 8; scroll = juce::jmax(0, scroll); repaint(); return; }
            x += w + 6;
        }
    }
private:
    void pick(juce::Point<float> p, bool focus, bool popup)
    {
        int x = 8 - scroll;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            int count = 0; for (const auto& i : owner.current.items) if (i.plateId == owner.current.plates[k].id) ++count;
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(owner.current.plates[k].name + " - " + juce::String(count)) + 20);
            if (p.x >= x && p.x < x + w)
            {
                owner.activePlate = owner.current.plates[k].id; owner.selected.clear();
                owner.updateControls(); owner.updateColours(); owner.updateGizmo();
                if (popup) owner.contextMenu(kPlatePrefix + owner.activePlate, localPointToGlobal(p.roundToInt()));
                else if (focus || true) owner.focusPlate((int) k);
                repaint(); return;
            }
            x += w + 6;
        }
    }
    CadLayoutWorkspace& owner;
    int scroll = 0, total = 0;
};

class CadLayoutWorkspace::PartsModel final : public juce::ListBoxModel
{
public:
    explicit PartsModel(CadLayoutWorkspace& o) : owner(o) {}
    int getNumRows() override { return (int) owner.current.parts.size(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) owner.current.parts.size()) return;
        const auto& part = owner.current.parts[(size_t) row];
        if (selected) g.fillAll(juce::Colour(0xff2b3a47));
        g.setColour(owner.effectiveColour(part.partId)); g.fillRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(0.5f)); g.drawRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f, 1.0f);
        const auto g2 = owner.geometry.find(part.partId);
        g.setColour(g2 == owner.geometry.end() ? kError : kText); g.setFont(13.0f);
        g.drawText(owner.partName(part.partId), 28, 0, w - 28 - 134, h, juce::Justification::centredLeft, true);
        g.setColour(kDim); g.setFont(12.0f);
        g.drawText(g2 != owner.geometry.end() ? g2->second.materialName : juce::String(), w - 128, 0, 76, h, juce::Justification::centredRight, true);
        g.setColour(kText); g.setFont(13.0f); g.drawText("x " + juce::String(owner.current.quantity(part.partId)), w - 52, 0, 46, h, juce::Justification::centredRight);
    }
    void selectedRowsChanged(int row) override
    {
        if (owner.updating || row < 0 || row >= (int) owner.current.parts.size()) return;
        juce::StringArray ids; for (const auto& i : owner.current.items) if (i.partId == owner.current.parts[(size_t) row].partId) ids.add(i.id);
        owner.selectItems(ids);
    }
private:
    CadLayoutWorkspace& owner;
};

class CadLayoutWorkspace::PlatesModel final : public juce::ListBoxModel
{
public:
    explicit PlatesModel(CadLayoutWorkspace& o) : owner(o) {}
    int getNumRows() override { return (int) owner.current.plates.size(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) owner.current.plates.size()) return;
        const auto& plate = owner.current.plates[(size_t) row];
        if (selected) g.fillAll(juce::Colour(0xff2b3a47));
        int count = 0; for (const auto& i : owner.current.items) if (i.plateId == plate.id) ++count;
        g.setColour(kText); g.setFont(13.0f); g.drawText(plate.name, 8, 0, w - 70, h, juce::Justification::centredLeft, true);
        g.setColour(kDim); g.drawText(juce::String(count) + (count == 1 ? " part" : " parts"), w - 70, 0, 62, h, juce::Justification::centredRight);
    }
    void selectedRowsChanged(int row) override
    {
        if (owner.updating || row < 0 || row >= (int) owner.current.plates.size()) return;
        owner.activePlate = owner.current.plates[(size_t) row].id; owner.selected.clear();
        owner.updateControls(); owner.updateColours(); owner.updateGizmo(); owner.focusPlate(row);
    }
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && row >= 0 && row < (int) owner.current.plates.size()) { owner.activePlate = owner.current.plates[(size_t) row].id; owner.contextMenu(kPlatePrefix + owner.activePlate, e.getScreenPosition()); }
    }
private:
    CadLayoutWorkspace& owner;
};

//==============================================================================
CadLayoutWorkspace::CadLayoutWorkspace(std::shared_ptr<CadCommandService> serviceIn) : service(std::move(serviceIn)), catalog(mfg::PrinterCatalog::defaultUserFile())
{
    buildUi();
    view.setObjectDragEnabled(true);
    if (view.guideEnabled("floor")) view.toggleGuide("floor");   // the plates are the floor here
    view.setPoseSource([this] { return pose; });
    view.onFrameRequested = [this] { wake(); };
    view.onObjectPressed = [this](const juce::String& id, const juce::ModifierKeys& mods) { return pressed(id, mods); };
    view.onObjectDragged = [this](const juce::String&, const std::array<float, 3>& delta, bool finished) { dragged(delta, finished); };
    view.onObjectContext = [this](const juce::String& id, juce::Point<int> screen) { contextMenu(id, screen); return true; };
    view.onManipulated = [this](const Viewport3D::Manipulation& m) { return manipulated(m); };
    view.onWorkspaceKey = [this](const juce::KeyPress& key) { return handleKey(key); };
    view.setTitle("Manufacturing Layout");
    syncFromDocument(true);
    startTimerHz(60);
}

CadLayoutWorkspace::~CadLayoutWorkspace() { stopTimer(); }

void CadLayoutWorkspace::visibilityChanged() { if (isShowing()) { wake(); syncFromDocument(false); } }

void CadLayoutWorkspace::wake() { idleTicks = 0; if (!fastFrames) { fastFrames = true; startTimerHz(60); } }

void CadLayoutWorkspace::timerCallback()
{
    if (!isShowing()) return;
    syncFromDocument(false);
    const bool published = view.prepareFrame(0.0f, ++frameSerial);
    const auto invalidations = (std::uint64_t) view.overlayInvalidations();
    if (invalidations != shownOverlay) { shownOverlay = invalidations; if (overlay != nullptr) overlay->repaint(); }
    if (published) wake();
    else if (fastFrames && ++idleTicks >= 60) { fastFrames = false; startTimerHz(10); }
}

void CadLayoutWorkspace::paint(juce::Graphics& g)
{
    g.fillAll(kBack);
    if (!colourSwatch.isEmpty())
    {
        const auto partId = selectedPartId();
        if (partId.isNotEmpty()) { g.setColour(effectiveColour(partId)); g.fillRoundedRectangle(colourSwatch.toFloat(), 4.0f); }
        g.setColour(juce::Colours::white.withAlpha(0.55f)); g.drawRoundedRectangle(colourSwatch.toFloat(), 4.0f, 1.0f);
    }
}

//==============================================================================
void CadLayoutWorkspace::buildUi()
{
    partsModel = std::make_unique<PartsModel>(*this); platesModel = std::make_unique<PlatesModel>(*this);
    partsList.setModel(partsModel.get()); platesList.setModel(platesModel.get());
    for (auto* l : { &partsList, &platesList }) { l->setRowHeight(24); l->setColour(juce::ListBox::backgroundColourId, juce::Colour(0xff10151a)); addAndMakeVisible(*l); }
    addAndMakeVisible(view);
    overlay = std::make_unique<Overlay>(*this); addAndMakeVisible(*overlay);
    strip = std::make_unique<PlateStrip>(*this); addAndMakeVisible(*strip);

    for (auto* l : { &partTitle, &itemTitle, &colourTitle, &plateTitle, &exportTitle, &spacingLabel, &snapLabel, &qtyLabel }) { l->setColour(juce::Label::textColourId, kDim); l->setFont(juce::Font(13.0f, juce::Font::bold)); addAndMakeVisible(*l); }
    partTitle.setText("Parts and quantities", juce::dontSendNotification); itemTitle.setText("Selected part", juce::dontSendNotification); colourTitle.setText("Colour (material is separate)", juce::dontSendNotification);
    plateTitle.setText("Plates", juce::dontSendNotification); exportTitle.setText("Bambu Studio project", juce::dontSendNotification); spacingLabel.setText("Spacing mm", juce::dontSendNotification); snapLabel.setText("Snap mm", juce::dontSendNotification); qtyLabel.setText("Quantity", juce::dontSendNotification);
    for (auto* l : { &printerNote, &status, &qtyValue }) { l->setColour(juce::Label::textColourId, kText); l->setJustificationType(juce::Justification::topLeft); addAndMakeVisible(*l); }
    printerNote.setFont(juce::Font(12.0f)); status.setFont(juce::Font(13.0f)); qtyValue.setJustificationType(juce::Justification::centred);

    for (const auto& p : catalog.all()) printerBox.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : " (custom)"), (int) (&p - catalog.all().data()) + 1);
    printerBox.setTooltip("The printer whose build plate, height and restricted areas the layout follows.");
    printerBox.onChange = [this]
    {
        const int index = printerBox.getSelectedId() - 1;
        if (updating || index < 0 || index >= (int) catalog.all().size()) return;
        const auto id = catalog.all()[(size_t) index].id;
        edit([id](Layout& l, juce::String&) { l.printerId = id; return true; });
    };
    addAndMakeVisible(printerBox);
    for (auto* c : { &orientX, &orientY }) { for (int i = 0; i < 4; ++i) c->addItem(juce::String(i * 90) + " deg", i + 1); c->onChange = [this] { if (!updating) applyOrientation(); }; addAndMakeVisible(*c); }
    orientX.setTooltip("Turn the part about X before it lies on the plate (changes which side is down)."); orientY.setTooltip("Turn the part about Y before it lies on the plate.");
    const char* names[] = { "Black", "White", "Grey", "Red", "Orange", "Yellow", "Green", "Blue", "Purple", "Pink", "Brown", "Metallic blue", "Silver", "Natural", "Signal red" };
    namedColours.addItem("Named colour...", 1000); for (int i = 0; i < (int) std::size(names); ++i) namedColours.addItem(names[i], i + 1);
    namedColours.onChange = [this] { juce::uint32 argb = 0; if (!updating && namedColours.getSelectedId() != 1000 && mfg::colourFromText(namedColours.getText(), argb)) setOverride(argb); };
    addAndMakeVisible(namedColours);
    colourHex.setTextToShowWhenEmpty("#RRGGBB", kDim); colourHex.onReturnKey = [this] { applyColourText(); }; colourHex.onFocusLost = [this] { if (!updating) applyColourText(); };
    colourHex.setTooltip("Manufacturing colour as #RRGGBB or a colour name. Leave it to use the colour of the CAD part."); addAndMakeVisible(colourHex);
    for (auto* e : { &poseX, &poseY, &poseRot }) { e->setInputRestrictions(9, "-0123456789."); e->onReturnKey = [this] { applyPose(); }; addAndMakeVisible(*e); }
    poseX.setTooltip("X position of the selected part on its plate (mm)."); poseY.setTooltip("Y position of the selected part on its plate (mm)."); poseRot.setTooltip("Turn about Z (degrees).");
    plateName.onReturnKey = [this] { const auto name = plateName.getText(); edit([this, name](Layout& l, juce::String& e) { return mfg::renamePlate(l, activePlate, name, e); }); };
    plateName.setTooltip("Rename the active plate (press Return)."); addAndMakeVisible(plateName);
    for (auto* e : { &spacing, &snap }) { e->setInputRestrictions(6, "0123456789."); addAndMakeVisible(*e); }
    const auto settingsEdited = [this]
    {
        if (updating) return;
        const double s = spacing.getText().getDoubleValue(), n = snap.getText().getDoubleValue();
        if (std::abs(s - current.spacingMm) < 1e-9 && std::abs(n - current.snapMm) < 1e-9) return;
        edit([s, n](Layout& l, juce::String& e) { if (s < 0.0 || s > 100.0 || n <= 0.0 || n > 100.0) { e = "Spacing must be 0 to 100 mm and snap more than 0 up to 100 mm."; return false; } l.spacingMm = s; l.snapMm = n; return true; });
    };
    spacing.onReturnKey = settingsEdited; spacing.onFocusLost = settingsEdited; snap.onReturnKey = settingsEdited; snap.onFocusLost = settingsEdited;
    spacing.setTooltip("Minimum gap between parts when arranging."); snap.setTooltip("Grid used by snapping and by dragging.");
    snapToggle.setToggleState(true, juce::dontSendNotification); snapToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(snapToggle);
    snapToggle.setTooltip("Snap dropped and nudged parts to the snap grid.");
    bambuToggle.setToggleState(true, juce::dontSendNotification); bambuToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(bambuToggle);
    bambuToggle.setTooltip("On: also write plates, instances and filament numbers for Bambu Studio. Off: a standard 3MF.");
    filaments.setTextToShowWhenEmpty("PETG - Standard = 1; TPU 95A = 2 external", kDim);
    filaments.setTooltip("Your explicit mapping of CAD materials to filament numbers in the slicer project; nothing is guessed from AMS slots. Add \"external\" for an external spool.");
    addAndMakeVisible(filaments);

    const auto add = [this](juce::TextButton& b, const juce::String& tip, std::function<void()> fn) { styled(b, tip); b.onClick = std::move(fn); addAndMakeVisible(b); };
    add(arrangeAllButton, "Arrange every part on the plates automatically (A).", [this] { arrangeAll(false); });
    add(arrangeFreeButton, "Place only parts that are outside the plate or overlapping; the rest stay where they are.", [this] { arrangeAll(true); });
    add(alignButton, "Align the selected parts on one plate.", [this] { alignMenu(); });
    add(distributeButton, "Give three or more selected parts equal gaps.", [this] { distributeMenu(); });
    add(gridButton, "Lay the selected parts (or the active plate) out in rows and columns.", [this] { if (const auto* p = printer()) edit([this, p](Layout& l, juce::String& e) { return mfg::gridArrange(l, geometry, selectionOrPlate(l), *p, e); }); });
    add(snapNowButton, "Snap the selected parts (or the active plate) to the snap grid.", [this] { edit([this](Layout& l, juce::String& e) { return mfg::snapItems(l, selectionOrPlate(l), e); }); });
    add(copyButton, "Add a copy of the selected parts (Ctrl+D).", [this] { duplicateSelected(); });
    add(deleteButton, "Remove the selected copies from the layout (Del).", [this] { deleteSelected(); });
    add(rotateButton, "Turn the selected parts 90 degrees about Z (R).", [this] { turnSelected(90.0); });
    add(allPlatesButton, "Frame every plate in the view.", [this] { showAllPlates(); });
    add(focusButton, "Frame the active plate.", [this] { focusPlate(current.plateIndex(activePlate)); });
    add(topButton, "Look straight down.", [this] { view.setStandardView("top"); });
    add(isoButton, "Isometric view.", [this] { view.setStandardView("isometric"); });
    add(updateButton, "Bring new CAD parts in and drop parts that no longer exist.", [this] { syncFromDocument(true); });
    add(exportButton, "Write the layout as a Bambu Studio project (3MF).", [this] { chooseExport(); });
    add(profileButton, "Save a custom printer profile based on the selected printer.", [this] { editProfile(); });
    add(addPlateButton, "Add an empty plate.", [this] { edit([this](Layout& l, juce::String&) { activePlate = mfg::addPlate(l); return true; }); });
    add(duplicatePlateButton, "Copy the active plate with its parts.", [this] { edit([this](Layout& l, juce::String& e) { const auto id = mfg::duplicatePlate(l, activePlate, e); if (id.isEmpty()) return false; activePlate = id; return true; }); });
    add(removePlateButton, "Remove the active plate; its parts move to another plate.", [this]
    {
        juce::String to; for (const auto& p : current.plates) if (p.id != activePlate) { to = p.id; break; }
        edit([this, to](Layout& l, juce::String& e) { return mfg::removePlate(l, activePlate, to, e); });
    });
    add(qtyMinus, "One copy fewer.", [this] { applyQuantity(-1); }); add(qtyPlus, "One copy more.", [this] { applyQuantity(1); });
    add(poseApplyButton, "Apply the typed position and rotation.", [this] { applyPose(); });
    add(turnLeft, "Turn -90 degrees.", [this] { turnSelected(-90.0); }); add(turnRight, "Turn +90 degrees.", [this] { turnSelected(90.0); });
    add(pickColourButton, "Open the colour picker for the selected part's manufacturing colour.", [this] { chooseColour(); });
    add(cadColourButton, "Use the colour of the CAD part again.", [this] { setOverride(std::nullopt); });
}

void CadLayoutWorkspace::resized()
{
    auto area = getLocalBounds();
    auto toolbar = area.removeFromTop(36).reduced(4, 3);
    const auto place = [&](juce::TextButton& b, int w) { b.setBounds(toolbar.removeFromLeft(w)); toolbar.removeFromLeft(4); };
    place(arrangeAllButton, 92); place(arrangeFreeButton, 96); toolbar.removeFromLeft(8); place(alignButton, 62); place(distributeButton, 84); place(gridButton, 50); place(snapNowButton, 96); toolbar.removeFromLeft(8);
    place(copyButton, 56); place(deleteButton, 60); place(rotateButton, 82); toolbar.removeFromLeft(8); place(allPlatesButton, 82); place(focusButton, 90); place(topButton, 46); place(isoButton, 46);
    exportButton.setBounds(toolbar.removeFromRight(180)); toolbar.removeFromRight(4); updateButton.setBounds(toolbar.removeFromRight(130));
    status.setBounds(area.removeFromBottom(40).reduced(8, 2));
    auto left = area.removeFromLeft(262).reduced(6, 4), right = area.removeFromRight(300).reduced(6, 4);

    printerBox.setBounds(left.removeFromTop(26)); left.removeFromTop(2);
    printerNote.setBounds(left.removeFromTop(70)); profileButton.setBounds(left.removeFromTop(24).removeFromLeft(110)); left.removeFromTop(6);
    auto settings = left.removeFromTop(24); spacingLabel.setBounds(settings.removeFromLeft(74)); spacing.setBounds(settings.removeFromLeft(44)); settings.removeFromLeft(8); snapLabel.setBounds(settings.removeFromLeft(54)); snap.setBounds(settings.removeFromLeft(44)); settings.removeFromLeft(6); snapToggle.setBounds(settings);
    left.removeFromTop(6);
    partTitle.setBounds(left.removeFromTop(20));
    auto bottomLeft = left.removeFromBottom(176);
    partsList.setBounds(left);
    plateTitle.setBounds(bottomLeft.removeFromTop(20)); platesList.setBounds(bottomLeft.removeFromTop(78)); bottomLeft.removeFromTop(4);
    plateName.setBounds(bottomLeft.removeFromTop(24)); bottomLeft.removeFromTop(4);
    auto plateButtons = bottomLeft.removeFromTop(24); addPlateButton.setBounds(plateButtons.removeFromLeft(70)); plateButtons.removeFromLeft(4); duplicatePlateButton.setBounds(plateButtons.removeFromLeft(80)); plateButtons.removeFromLeft(4); removePlateButton.setBounds(plateButtons.removeFromLeft(70));

    itemTitle.setBounds(right.removeFromTop(20));
    auto q = right.removeFromTop(26); qtyLabel.setBounds(q.removeFromLeft(62)); qtyMinus.setBounds(q.removeFromLeft(28)); qtyValue.setBounds(q.removeFromLeft(44)); qtyPlus.setBounds(q.removeFromLeft(28)); right.removeFromTop(6);
    auto pose = right.removeFromTop(26); poseX.setBounds(pose.removeFromLeft(62)); pose.removeFromLeft(4); poseY.setBounds(pose.removeFromLeft(62)); pose.removeFromLeft(4); poseRot.setBounds(pose.removeFromLeft(62)); pose.removeFromLeft(6); poseApplyButton.setBounds(pose.removeFromLeft(60)); right.removeFromTop(6);
    auto turn = right.removeFromTop(26); turnLeft.setBounds(turn.removeFromLeft(60)); turn.removeFromLeft(4); turnRight.setBounds(turn.removeFromLeft(60)); right.removeFromTop(6);
    auto orient = right.removeFromTop(26); orientX.setBounds(orient.removeFromLeft(100)); orient.removeFromLeft(6); orientY.setBounds(orient.removeFromLeft(100)); right.removeFromTop(12);
    colourTitle.setBounds(right.removeFromTop(20));
    auto colour = right.removeFromTop(26); colourSwatch = colour.removeFromLeft(28); colour.removeFromLeft(6); colourHex.setBounds(colour.removeFromLeft(86)); colour.removeFromLeft(6); pickColourButton.setBounds(colour.removeFromLeft(64)); right.removeFromTop(4);
    auto named = right.removeFromTop(26); namedColours.setBounds(named.removeFromLeft(150)); named.removeFromLeft(6); cadColourButton.setBounds(named.removeFromLeft(100)); right.removeFromTop(4);
    right.removeFromTop(14);
    exportTitle.setBounds(right.removeFromTop(20)); bambuToggle.setBounds(right.removeFromTop(24)); right.removeFromTop(4); filaments.setBounds(right.removeFromTop(26));

    strip->setBounds(area.removeFromBottom(32));
    view.setBounds(area);
    overlay->setBounds(area);
}

//==============================================================================
const mfg::PrinterProfile* CadLayoutWorkspace::printer() const { return catalog.find(current.printerId); }

std::pair<double, double> CadLayoutWorkspace::plateOrigin(int index) const
{
    const auto* p = printer();
    const int count = juce::jmax(1, (int) current.plates.size()), columns = juce::jmax(1, (int) std::ceil(std::sqrt((double) count))), k = juce::jmax(0, index);
    if (p == nullptr) return { 0.0, 0.0 };
    return { (k % columns) * 1.2 * p->bedWidthMm, -(k / columns) * 1.2 * p->bedDepthMm };   // the slicer's virtual plate grid, rows toward -Y
}

juce::Colour CadLayoutWorkspace::effectiveColour(const juce::String& partId) const
{
    if (const auto preview = colourPreview.find(partId); preview != colourPreview.end()) return juce::Colour(preview->second);
    if (const auto* p = current.findPart(partId); p != nullptr && p->colourOverride.has_value()) return juce::Colour(*p->colourOverride);
    const auto g = geometry.find(partId);
    if (g != geometry.end() && g->second.cadColour.has_value()) return juce::Colour(*g->second.cadColour);
    return juce::Colour(kDefaultPartColour);
}

juce::String CadLayoutWorkspace::partName(const juce::String& partId) const { const auto g = geometry.find(partId); return g != geometry.end() ? g->second.name : partId + " (missing)"; }

const mfg::OrientedPart* CadLayoutWorkspace::orientedFor(const juce::String& partId) const
{
    const auto g = geometry.find(partId); const auto* lp = current.findPart(partId);
    if (g == geometry.end() || lp == nullptr) return nullptr;
    const auto key = partId + "|" + juce::String(lp->orientX) + "|" + juce::String(lp->orientY);
    auto found = orientCache.find(key);
    if (found == orientCache.end()) found = orientCache.emplace(key, mfg::orient(g->second, lp->orientX, lp->orientY)).first;
    return &found->second;
}

juce::Colour CadLayoutWorkspace::displayedColour(const juce::String& drawId) const { return view.baseColourOf(drawId, juce::Colour(0x00000000)); }

juce::Component* CadLayoutWorkspace::overlayComponent() { return overlay.get(); }

std::array<float, 3> CadLayoutWorkspace::itemCentreWorld(const juce::String& itemId) const
{
    const auto* item = current.findItem(itemId);
    if (item == nullptr) return {};
    const auto origin = plateOrigin(current.plateIndex(item->plateId)); const auto* oriented = orientedFor(item->partId);
    return { (float) (origin.first + item->x), (float) (origin.second + item->y), oriented != nullptr ? (float) (0.5 * (oriented->zMax - oriented->zMin)) : 0.0f };
}

void CadLayoutWorkspace::showStatus(const juce::String& text, bool error) { status.setText(text, juce::dontSendNotification); status.setColour(juce::Label::textColourId, error ? kError : kText); }

juce::String CadLayoutWorkspace::selectedPartId() const
{
    if (!selected.isEmpty()) if (const auto* item = current.findItem(selected[0])) return item->partId;
    return {};
}

//==============================================================================
// Document -> workspace. The document is authoritative; this re-reads it whenever the layout, the CAD model or the colours changed.
void CadLayoutWorkspace::syncFromDocument(bool force)
{
    auto& doc = document();
    const bool geometryChanged = force || doc.revision() != shownDocumentRevision || doc.documentInstance() != shownDocumentInstance;
    const bool layoutChanged = force || doc.manufacturingRevision() != shownLayoutRevision;
    if (!geometryChanged && !layoutChanged) return;
    juce::String error;
    if (geometryChanged)
    {
        shownDocumentRevision = doc.revision(); shownDocumentInstance = doc.documentInstance();
        if (!mfg::extractParts(doc, geometry, error)) { geometry.clear(); showStatus(doc.features().empty() ? juce::String("No parts yet: model solid parts in the CAD workspace, then come back to lay them out.") : error, !doc.features().empty()); }
        orientCache.clear(); partMeshes.clear(); scenePartSignature.clear();
    }
    shownLayoutRevision = doc.manufacturingRevision();
    current = doc.manufacturingData().layout;
    if (catalog.find(current.printerId) == nullptr) current.printerId = catalog.find("bambu-p2s") != nullptr ? "bambu-p2s" : catalog.all().front().id;
    if (current.plates.empty() && !geometry.empty())
    {
        // First use: the physical parts of the assembly become the layout; the CAD model is untouched.
        current = mfg::createFromParts(geometry, *printer());
        juce::String saveError;
        if (doc.setManufacturingLayout(current, saveError)) shownLayoutRevision = doc.manufacturingRevision();
    }
    else if (geometryChanged && !geometry.empty() && !current.plates.empty())
    {
        // New CAD parts join the first plate; parts that no longer exist leave. Existing placements stay.
        bool changed = false;
        Layout next = current;
        std::set<juce::String> gone; for (const auto& part : next.parts) if (geometry.count(part.partId) == 0) gone.insert(part.partId);
        if (!gone.empty() && force)
        {
            next.items.erase(std::remove_if(next.items.begin(), next.items.end(), [&](const mfg::LayoutItem& i) { return gone.count(i.partId) != 0; }), next.items.end());
            next.parts.erase(std::remove_if(next.parts.begin(), next.parts.end(), [&](const mfg::LayoutPart& p) { return gone.count(p.partId) != 0; }), next.parts.end());
            changed = true;
        }
        if (force)
            for (const auto& [id, g] : geometry) if (next.findPart(id) == nullptr) { next.parts.push_back({ id, 0, 0, std::nullopt }); juce::String ignored; mfg::setQuantity(next, id, 1, next.plates.front().id, ignored); changed = true; }
        if (changed)
        {
            mfg::arrange(next, geometry, *catalog.find(next.printerId), true);
            juce::String saveError;
            if (doc.setManufacturingLayout(next, saveError)) { current = next; shownLayoutRevision = doc.manufacturingRevision(); }
        }
    }
    if (current.findPlate(activePlate) == nullptr) activePlate = current.plates.empty() ? juce::String() : current.plates.front().id;
    juce::StringArray kept; for (const auto& id : selected) if (current.findItem(id) != nullptr) kept.add(id);
    selected = kept;
    refresh(geometryChanged);
}

void CadLayoutWorkspace::refresh(bool forceScene)
{
    if (const auto* p = printer()) issues = mfg::evaluate(current, geometry, *p); else issues.clear();
    juce::String plateSig = current.printerId; for (const auto& p : current.plates) plateSig += "|" + p.id;
    if (const auto* p = printer()) plateSig += "|" + juce::String(p->bedWidthMm) + "x" + juce::String(p->bedDepthMm) + "x" + juce::String(p->excluded.size());
    juce::String partSig; for (const auto& p : current.parts) partSig += "|" + p.partId;
    const bool wasEmpty = scene == nullptr;
    if (forceScene || wasEmpty || plateSig != scenePlateSignature || partSig != scenePartSignature) { scenePlateSignature = plateSig; scenePartSignature = partSig; rebuildScene(); if (wasEmpty || forceScene) view.requestFit(0); }
    rebuildPose(); updateColours(); updateControls(); updateGizmo(); wake();
}

void CadLayoutWorkspace::rebuildScene()
{
    auto snapshot = std::make_shared<CadRenderSnapshot>();
    snapshot->revision = ++sceneRevision; snapshot->documentInstance = kLayoutDocumentInstance;
    for (const auto& part : current.parts)
    {
        const auto g = geometry.find(part.partId);
        if (g == geometry.end()) continue;
        auto cached = partMeshes.find(part.partId);
        if (cached == partMeshes.end())
        {
            BRepMesh_IncrementalMesh mesher(g->second.shape, 0.1, Standard_False, 0.35, Standard_False);
            exporting::ShadedMesh shaded; juce::String error; CadMesh mesh; mesh.featureId = kPartPrefix + part.partId;
            if (exporting::extractShadedMesh(g->second.shape, shaded, error))
            {
                for (size_t i = 0; i < shaded.points.size(); ++i)
                {
                    mesh.vertices.insert(mesh.vertices.end(), { (float) shaded.points[i].X(), (float) shaded.points[i].Y(), (float) shaded.points[i].Z(), (float) shaded.normals[i].X(), (float) shaded.normals[i].Y(), (float) shaded.normals[i].Z() });
                }
                for (const auto& t : shaded.triangles) mesh.indices.insert(mesh.indices.end(), { t[0], t[1], t[2] });
            }
            cached = partMeshes.emplace(part.partId, std::move(mesh)).first;
        }
        snapshot->meshes.push_back(cached->second);
    }
    if (const auto* p = printer())
        for (size_t k = 0; k < current.plates.size(); ++k)
        {
            const auto o = plateOrigin((int) k); const float x0 = (float) o.first, y0 = (float) o.second, x1 = x0 + (float) p->bedWidthMm, y1 = y0 + (float) p->bedDepthMm;
            const auto& id = current.plates[k].id;
            snapshot->meshes.push_back(boxMesh(kFramePrefix + id, x0 - 5.0f, y0 - 5.0f, -9.0f, x1 + 5.0f, y1 + 5.0f, -3.0f));
            snapshot->meshes.push_back(boxMesh(kPlatePrefix + id, x0, y0, -3.0f, x1, y1, 0.0f));
            for (size_t z = 0; z < p->excluded.size(); ++z)
            {
                const auto& r = p->excluded[z];
                snapshot->meshes.push_back(boxMesh(kZonePrefix + id + ":" + juce::String((int) z), x0 + (float) r.x0, y0 + (float) r.y0, 0.0f, x0 + (float) r.x1, y0 + (float) r.y1, 0.3f));
            }
        }
    scene = snapshot;
    view.setSnapshot(scene);
}

void CadLayoutWorkspace::rebuildPose()
{
    if (scene == nullptr) return;
    auto next = std::make_shared<CadPoseSnapshot>();
    next->serial = ++poseSerial; next->documentInstance = kLayoutDocumentInstance; next->documentRevision = scene->revision;
    for (const auto& part : current.parts) next->instancedFeatures.insert(kPartPrefix + part.partId);
    for (const auto& item : current.items)
    {
        const auto g = geometry.find(item.partId); const auto* lp = current.findPart(item.partId); const int plate = current.plateIndex(item.plateId);
        const auto* oriented = orientedFor(item.partId);
        if (g == geometry.end() || lp == nullptr || plate < 0 || oriented == nullptr) continue;
        const auto origin = plateOrigin(plate);
        double dx = origin.first, dy = origin.second;
        if (dragDelta.has_value() && selected.contains(item.id)) { dx += (*dragDelta)[0]; dy += (*dragDelta)[1]; }
        CadPoseInstance instance; instance.instanceId = item.id; instance.featureId = kPartPrefix + item.partId; instance.matrix = columnMajor(mfg::itemTransform(*oriented, *lp, item), dx, dy);
        next->instances.push_back(std::move(instance));
    }
    pose = next;
    wake();
}

void CadLayoutWorkspace::updateColours()
{
    std::vector<std::pair<juce::String, juce::Colour>> bases, highlights;
    for (const auto& item : current.items) bases.push_back({ item.id, effectiveColour(item.partId) });
    for (const auto& plate : current.plates)
    {
        const bool active = plate.id == activePlate;
        bases.push_back({ kPlatePrefix + plate.id, juce::Colour(active ? 0xff6f757c : 0xff565c63) });
        bases.push_back({ kFramePrefix + plate.id, juce::Colour(active ? 0xff9a8a3c : 0xff2b3036) });
        if (const auto* p = printer()) for (size_t z = 0; z < p->excluded.size(); ++z) bases.push_back({ kZonePrefix + plate.id + ":" + juce::String((int) z), juce::Colour(0xff8a3a34) });
    }
    for (const auto& item : current.items)
    {
        const bool isSelected = selected.contains(item.id); const auto f = issues.find(item.id); const bool bad = f != issues.end() && f->second != 0;
        if (!isSelected && !bad) continue;
        auto colour = effectiveColour(item.partId);
        if (bad) colour = colour.interpolatedWith(juce::Colour(0xffe53935), 0.55f);
        if (isSelected) colour = colour.interpolatedWith(juce::Colour(0xffffe27a), bad ? 0.25f : 0.5f).brighter(0.15f);
        highlights.push_back({ item.id, colour });
    }
    view.setBaseColours(std::move(bases)); view.setHighlights(std::move(highlights));
    // The wire box of the active plate's build volume.
    std::vector<CadOverlayLine> lines;
    if (const auto* p = printer(); p != nullptr && current.plateIndex(activePlate) >= 0)
    {
        const auto o = plateOrigin(current.plateIndex(activePlate)); const float x0 = (float) o.first, y0 = (float) o.second, x1 = x0 + (float) p->bedWidthMm, y1 = y0 + (float) p->bedDepthMm, z = (float) p->maxHeightMm;
        const std::array<std::array<float, 3>, 8> c { { { x0, y0, 0 }, { x1, y0, 0 }, { x1, y1, 0 }, { x0, y1, 0 }, { x0, y0, z }, { x1, y0, z }, { x1, y1, z }, { x0, y1, z } } };
        const int e[12][2] { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
        for (const auto& edge : e) lines.push_back({ c[(size_t) edge[0]], c[(size_t) edge[1]], 0x90c9d3dc });
    }
    view.setInspectionLines(std::move(lines));
    overlay->repaint(); strip->repaint();
}

void CadLayoutWorkspace::updateGizmo()
{
    Viewport3D::Manipulator m;
    if (!selected.isEmpty())
        if (const auto* item = current.findItem(selected[0]))
        {
            const int plate = current.plateIndex(item->plateId); const auto* oriented = orientedFor(item->partId);
            if (plate >= 0 && oriented != nullptr)
            {
                const auto origin = plateOrigin(plate);
                m.active = true; m.planar = true; m.drawId = item->id; m.label = partName(item->partId);
                m.pivot = { (float) (origin.first + item->x), (float) (origin.second + item->y), (float) (0.5 * (oriented->zMax - oriented->zMin)) };
            }
        }
    view.setManipulator(m);
}

void CadLayoutWorkspace::updateControls()
{
    updating = true;
    int index = 0; for (const auto& p : catalog.all()) { if (p.id == current.printerId) printerBox.setSelectedId(index + 1, juce::dontSendNotification); ++index; }
    if (const auto* p = printer())
    {
        juce::String zones; for (const auto& r : p->excluded) zones += (zones.isEmpty() ? "" : ", ") + juce::String(r.x1 - r.x0, 0) + " x " + juce::String(r.y1 - r.y0, 0) + " mm";
        printerNote.setText(juce::String(p->bedWidthMm, 0) + " x " + juce::String(p->bedDepthMm, 0) + " mm plate, " + juce::String(p->maxHeightMm, 0) + " mm tall, " + juce::String(p->extruders) + (p->extruders == 1 ? " nozzle" : " nozzles")
                            + (zones.isEmpty() ? "" : "; restricted: " + zones) + ". " + p->sourceName, juce::dontSendNotification);
    }
    spacing.setText(juce::String(current.spacingMm), juce::dontSendNotification); snap.setText(juce::String(current.snapMm), juce::dontSendNotification);
    const auto* plate = current.findPlate(activePlate);
    plateName.setText(plate != nullptr ? plate->name : juce::String(), juce::dontSendNotification);
    const auto partId = selectedPartId(); const auto* lp = current.findPart(partId);
    itemTitle.setText(lp != nullptr ? "Selected: " + partName(partId) + (selected.size() > 1 ? "  (" + juce::String(selected.size()) + " copies)" : juce::String()) : "Selected part (click a part in the scene)", juce::dontSendNotification);
    qtyValue.setText(lp != nullptr ? juce::String(current.quantity(partId)) : juce::String(), juce::dontSendNotification);
    const auto* item = selected.size() == 1 ? current.findItem(selected[0]) : nullptr;
    poseX.setText(item != nullptr ? juce::String(item->x, 2) : juce::String(), juce::dontSendNotification); poseY.setText(item != nullptr ? juce::String(item->y, 2) : juce::String(), juce::dontSendNotification); poseRot.setText(item != nullptr ? juce::String(item->rotZ, 1) : juce::String(), juce::dontSendNotification);
    orientX.setSelectedId(lp != nullptr ? lp->orientX / 90 + 1 : 1, juce::dontSendNotification); orientY.setSelectedId(lp != nullptr ? lp->orientY / 90 + 1 : 1, juce::dontSendNotification);
    colourHex.setText(lp != nullptr ? mfg::colourToHex(effectiveColour(partId).getARGB()) : juce::String(), juce::dontSendNotification);
    namedColours.setSelectedId(1000, juce::dontSendNotification);
    const bool has = lp != nullptr;
    for (juce::Component* c : { (juce::Component*) &qtyMinus, (juce::Component*) &qtyPlus, (juce::Component*) &orientX, (juce::Component*) &orientY, (juce::Component*) &colourHex, (juce::Component*) &namedColours, (juce::Component*) &pickColourButton, (juce::Component*) &cadColourButton, (juce::Component*) &copyButton, (juce::Component*) &deleteButton, (juce::Component*) &rotateButton, (juce::Component*) &turnLeft, (juce::Component*) &turnRight })
        c->setEnabled(has);
    for (juce::Component* c : { (juce::Component*) &poseX, (juce::Component*) &poseY, (juce::Component*) &poseRot, (juce::Component*) &poseApplyButton }) c->setEnabled(item != nullptr);
    partsList.updateContent(); platesList.updateContent(); partsList.repaint(); platesList.repaint();
    partsList.selectRow(lp != nullptr ? [&] { for (size_t i = 0; i < current.parts.size(); ++i) if (current.parts[i].partId == partId) return (int) i; return -1; }() : -1, true, false);
    platesList.selectRow(current.plateIndex(activePlate), true, false);
    int bad = 0; juce::StringArray lines;
    for (const auto& [id, flags] : issues) if (flags != 0) { ++bad; if (lines.size() < 2) { const auto* it = current.findItem(id); lines.add((it != nullptr ? partName(it->partId) : id) + ": " + mfg::describeIssues(flags)); } }
    const auto summary = juce::String((int) current.items.size()) + " parts on " + juce::String((int) current.plates.size()) + (current.plates.size() == 1 ? " plate. " : " plates. ");
    if (current.parts.empty()) showStatus("No parts to lay out yet. Model solid parts in the CAD workspace, then press Update from CAD.");
    else if (bad == 0) showStatus(summary + "Every part is inside its plate, within the height limit and clear of the others.");
    else showStatus(summary + juce::String(bad) + " need attention (red): " + lines.joinIntoString("; ") + (bad > lines.size() ? "; ..." : ""), true);
    updating = false;
    repaint();
}

//==============================================================================
// Every change is one undoable layout command; the workspace then follows the document.
void CadLayoutWorkspace::edit(const std::function<bool(Layout&, juce::String&)>& action)
{
    auto copy = current; juce::String error;
    if (!action(copy, error)) { showStatus(error, true); return; }
    if (!document().setManufacturingLayout(copy, error)) { showStatus(error, true); return; }
    current = std::move(copy); shownLayoutRevision = document().manufacturingRevision();
    if (current.findPlate(activePlate) == nullptr && !current.plates.empty()) activePlate = current.plates.front().id;
    juce::StringArray kept; for (const auto& id : selected) if (current.findItem(id) != nullptr) kept.add(id);
    selected = kept;
    refresh(false);
}

void CadLayoutWorkspace::selectItems(const juce::StringArray& ids)
{
    selected.clear(); for (const auto& id : ids) if (current.findItem(id) != nullptr) selected.add(id);
    if (!selected.isEmpty()) if (const auto* item = current.findItem(selected[0])) activePlate = item->plateId;
    updateColours(); updateControls(); updateGizmo();
}

bool CadLayoutWorkspace::pressed(const juce::String& drawId, const juce::ModifierKeys& mods)
{
    dragDelta.reset();
    if (drawId.isEmpty()) { if (!mods.isCtrlDown()) { selected.clear(); updateColours(); updateControls(); updateGizmo(); } return false; }
    for (const auto& prefix : { kPlatePrefix, kFramePrefix, kZonePrefix })
        if (drawId.startsWith(prefix))
        {
            auto id = drawId.substring(prefix.length()); if (prefix == kZonePrefix) id = id.upToLastOccurrenceOf(":", false, false);
            if (current.findPlate(id) != nullptr) activePlate = id;
            if (!mods.isCtrlDown()) selected.clear();
            updateColours(); updateControls(); updateGizmo();
            return false;
        }
    const auto* item = current.findItem(drawId);
    if (item == nullptr) return false;
    if (mods.isCtrlDown()) { if (selected.contains(drawId)) selected.removeString(drawId); else selected.add(drawId); }
    else if (!selected.contains(drawId)) selected = juce::StringArray(drawId);
    activePlate = item->plateId;
    updateColours(); updateControls(); updateGizmo();
    return selected.contains(drawId);
}

void CadLayoutWorkspace::dragged(const std::array<float, 3>& delta, bool finished)
{
    if (!finished)
    {
        dragDelta = std::array<double, 2> { delta[0], delta[1] };
        view.setManipulator({});   // no gizmo while a part is being dragged
        rebuildPose();
        return;
    }
    const auto moved = dragDelta.value_or(std::array<double, 2> { delta[0], delta[1] });
    dragDelta.reset();
    const auto total = std::array<double, 2> { delta[0], delta[1] };
    juce::ignoreUnused(moved);
    if (std::hypot(total[0], total[1]) < 1.0) { rebuildPose(); updateGizmo(); return; }
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected; const double dx = total[0], dy = total[1];
    edit([&](Layout& l, juce::String&)
    {
        for (const auto& id : ids)
        {
            auto* item = l.findItem(id); if (item == nullptr) continue;
            const auto from = plateOrigin(l.plateIndex(item->plateId));
            const double wx = from.first + item->x + dx, wy = from.second + item->y + dy;
            // The plate under the dropped centre; off every plate, the nearest one (the part is then flagged as outside).
            int best = 0; double bestDistance = 1e300;
            for (size_t k = 0; k < l.plates.size(); ++k)
            {
                const auto o = plateOrigin((int) k);
                const double cx = juce::jlimit(o.first, o.first + p->bedWidthMm, wx), cy = juce::jlimit(o.second, o.second + p->bedDepthMm, wy);
                const double d = std::hypot(wx - cx, wy - cy);
                if (d < bestDistance) { bestDistance = d; best = (int) k; }
            }
            const auto to = plateOrigin(best);
            item->plateId = l.plates[(size_t) best].id; item->x = wx - to.first; item->y = wy - to.second;
            if (snapToggle.getToggleState() && l.snapMm > 0.0) { item->x = std::round(item->x / l.snapMm) * l.snapMm; item->y = std::round(item->y / l.snapMm) * l.snapMm; }
        }
        return true;
    });
    if (!selected.isEmpty()) if (const auto* first = current.findItem(selected[0])) { activePlate = first->plateId; updateColours(); updateControls(); }
}

bool CadLayoutWorkspace::manipulated(const Viewport3D::Manipulation& m)
{
    if (selected.isEmpty()) return false;
    const auto ids = selected;
    if (m.rotate && m.axis == 2)
    {
        const double degrees = juce::radiansToDegrees(m.amount);
        edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) i->rotZ = std::fmod(i->rotZ + degrees + 360.0, 360.0); return true; });
        return true;
    }
    if (!m.rotate && (m.axis == 0 || m.axis == 1))
    {
        const double amount = m.amount;
        edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) { (m.axis == 0 ? i->x : i->y) += amount; if (snapToggle.getToggleState() && l.snapMm > 0.0) (m.axis == 0 ? i->x : i->y) = std::round((m.axis == 0 ? i->x : i->y) / l.snapMm) * l.snapMm; } return true; });
        return true;
    }
    return false;
}

void CadLayoutWorkspace::contextMenu(const juce::String& drawId, juce::Point<int> screen)
{
    juce::PopupMenu menu;
    const bool isItem = current.findItem(drawId) != nullptr;
    if (isItem && !selected.contains(drawId)) { selected = juce::StringArray(drawId); updateColours(); updateControls(); updateGizmo(); }
    juce::PopupMenu moveMenu;
    for (size_t k = 0; k < current.plates.size(); ++k) moveMenu.addItem(100 + (int) k, current.plates[k].name, current.plates[k].id != activePlate || !isItem);
    if (isItem)
    {
        menu.addItem(1, "Duplicate\tCtrl+D"); menu.addItem(2, "Delete\tDel"); menu.addItem(3, "Rotate 90 degrees\tR"); menu.addSubMenu("Move to plate", moveMenu);
        menu.addSeparator(); menu.addItem(4, "Colour..."); menu.addItem(5, "Use the CAD colour"); menu.addItem(6, "Select all copies of this part");
        menu.addSeparator();
    }
    menu.addItem(10, "Add plate"); menu.addItem(11, "Focus this plate"); menu.addItem(12, "Duplicate plate"); menu.addItem(13, "Rename plate"); menu.addItem(14, "Remove plate", current.plates.size() > 1);
    menu.addSeparator(); menu.addItem(20, "Arrange all\tA"); menu.addItem(21, "Arrange free parts"); menu.addItem(22, "Show all plates");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(juce::Rectangle<int>(screen.x, screen.y, 1, 1)), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result == 0) return;
        auto& w = *safe;
        if (result >= 100) { w.moveSelectedTo(w.current.plates[(size_t) (result - 100)].id); return; }
        switch (result)
        {
            case 1: w.duplicateSelected(); break;
            case 2: w.deleteSelected(); break;
            case 3: w.turnSelected(90.0); break;
            case 4: w.chooseColour(); break;
            case 5: w.setOverride(std::nullopt); break;
            case 6: { juce::StringArray ids; const auto part = w.selectedPartId(); for (const auto& i : w.current.items) if (i.partId == part) ids.add(i.id); w.selectItems(ids); break; }
            case 10: w.edit([&w](Layout& l, juce::String&) { w.activePlate = mfg::addPlate(l); return true; }); break;
            case 11: w.focusPlate(w.current.plateIndex(w.activePlate)); break;
            case 12: w.duplicatePlateButton.onClick(); break;
            case 13: w.plateName.grabKeyboardFocus(); w.plateName.selectAll(); break;
            case 14: w.removePlateButton.onClick(); break;
            case 20: w.arrangeAll(false); break;
            case 21: w.arrangeAll(true); break;
            case 22: w.showAllPlates(); break;
            default: break;
        }
    });
}

bool CadLayoutWorkspace::handleKey(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers(); const auto code = key.getKeyCode();
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
    if (mods.isCtrlDown() && (code == 'D' || code == 'd')) { duplicateSelected(); return true; }
    if (mods.isCtrlDown() && (code == 'A' || code == 'a')) { juce::StringArray ids; for (const auto& i : current.items) if (i.plateId == activePlate) ids.add(i.id); selectItems(ids); return true; }
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) return false;
    if (code == 'R' || code == 'r') { turnSelected(mods.isShiftDown() ? -90.0 : 90.0); return true; }
    if (code == 'A' || code == 'a') { arrangeAll(false); return true; }
    if (code == 'F' || code == 'f') { focusPlate(current.plateIndex(activePlate)); return true; }
    if (code == juce::KeyPress::escapeKey) { selected.clear(); updateColours(); updateControls(); updateGizmo(); return true; }
    const double step = (mods.isShiftDown() ? 10.0 : 1.0) * juce::jmax(0.5, current.snapMm);
    if (code == juce::KeyPress::leftKey) { nudgeSelected(-step, 0); return true; }
    if (code == juce::KeyPress::rightKey) { nudgeSelected(step, 0); return true; }
    if (code == juce::KeyPress::upKey) { nudgeSelected(0, step); return true; }
    if (code == juce::KeyPress::downKey) { nudgeSelected(0, -step); return true; }
    return false;
}

//==============================================================================
void CadLayoutWorkspace::focusPlate(int index)
{
    const auto* p = printer(); if (p == nullptr || index < 0 || index >= (int) current.plates.size()) return;
    activePlate = current.plates[(size_t) index].id;
    const auto o = plateOrigin(index);
    view.frameBox({ (float) o.first, (float) o.second, 0.0f }, { (float) (o.first + p->bedWidthMm), (float) (o.second + p->bedDepthMm), (float) (0.3 * juce::jmax(p->bedWidthMm, p->bedDepthMm)) });
    updateColours(); updateControls(); strip->reveal(index);
}

void CadLayoutWorkspace::showAllPlates() { view.fitAll(); }

void CadLayoutWorkspace::arrangeAll(bool onlyFree)
{
    const auto* p = printer(); if (p == nullptr) return;
    mfg::ArrangeResult result;
    edit([&](Layout& l, juce::String&) { result = mfg::arrange(l, geometry, *p, onlyFree); return true; });
    if (!result.notes.isEmpty()) showStatus(result.notes.joinIntoString("  "), true);
}

void CadLayoutWorkspace::duplicateSelected()
{
    if (selected.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&)
    {
        juce::StringArray created;
        for (const auto& id : ids)
            if (const auto* item = l.findItem(id))
            {
                auto copy = *item; copy.id = "copy-" + juce::String(l.nextNumber++); copy.x += 12.0; copy.y += 12.0; l.items.push_back(copy); created.add(copy.id);
            }
        mfg::arrange(l, geometry, *p, true);   // copies that landed on something find free room
        selected = created;
        return true;
    });
}

void CadLayoutWorkspace::deleteSelected()
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&)
    {
        l.items.erase(std::remove_if(l.items.begin(), l.items.end(), [&](const mfg::LayoutItem& i) { return ids.contains(i.id); }), l.items.end());
        return true;
    });
    selected.clear(); updateColours(); updateControls(); updateGizmo();
}

void CadLayoutWorkspace::moveSelectedTo(const juce::String& plateId)
{
    if (selected.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String& e)
    {
        if (!mfg::moveItems(l, ids, plateId, e)) return false;
        mfg::arrange(l, geometry, *p, true);   // keep what fits; the moved copies find room on the new plate
        return true;
    });
    activePlate = plateId; updateColours(); updateControls();
}

void CadLayoutWorkspace::turnSelected(double degrees)
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) i->rotZ = std::fmod(i->rotZ + degrees + 360.0, 360.0); return true; });
}

void CadLayoutWorkspace::nudgeSelected(double dx, double dy)
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) { i->x += dx; i->y += dy; } return true; });
}

juce::StringArray CadLayoutWorkspace::selectionOrPlate(const Layout& l) const
{
    if (!selected.isEmpty()) return selected;
    juce::StringArray ids; for (const auto& i : l.items) if (i.plateId == activePlate) ids.add(i.id);
    return ids;
}

void CadLayoutWorkspace::applyPose()
{
    if (selected.size() != 1) return;
    const auto id = selected[0]; const double x = poseX.getText().getDoubleValue(), y = poseY.getText().getDoubleValue(), r = poseRot.getText().getDoubleValue();
    edit([&](Layout& l, juce::String& e) { return mfg::setPose(l, id, x, y, r, e); });
}

void CadLayoutWorkspace::applyQuantity(int delta)
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const int n = juce::jlimit(0, 999, current.quantity(partId) + delta);
    const auto plate = activePlate;
    edit([&](Layout& l, juce::String& e) { if (!mfg::setQuantity(l, partId, n, plate, e)) return false; mfg::arrange(l, geometry, *p, true); return true; });
}

void CadLayoutWorkspace::applyOrientation()
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const int ox = (orientX.getSelectedId() - 1) * 90, oy = (orientY.getSelectedId() - 1) * 90;
    orientCache.clear();
    edit([&](Layout& l, juce::String& e) { return mfg::setOrientation(l, partId, ox, oy, e); });
}

void CadLayoutWorkspace::applyColourText()
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const auto text = colourHex.getText().trim();
    if (text.isEmpty()) { setOverride(std::nullopt); return; }
    juce::uint32 argb = 0;
    if (!mfg::colourFromText(text, argb)) { showStatus("Not a colour: use #RRGGBB, #RGB or a colour name.", true); return; }
    if (juce::Colour(argb) == effectiveColour(partId)) return;
    setOverride(argb);
}

void CadLayoutWorkspace::setOverride(std::optional<juce::uint32> colour)
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    colourPreview.erase(partId);
    edit([&](Layout& l, juce::String&) { if (auto* p = l.findPart(partId)) p->colourOverride = colour; return true; });
}

namespace
{
// A live colour picker in a call-out: the scene follows while the colour is dragged and one command is stored when the call-out closes.
class ColourPopup final : public juce::ColourSelector, private juce::ChangeListener
{
public:
    ColourPopup(juce::Colour start, std::function<void(juce::Colour)> live, std::function<void(juce::Colour)> done)
        : juce::ColourSelector(juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace | juce::ColourSelector::editableColour, 4, 4), onLive(std::move(live)), onDone(std::move(done)), last(start)
    {
        setCurrentColour(start, juce::dontSendNotification); addChangeListener(this); setSize(300, 330);
    }
    ~ColourPopup() override { removeChangeListener(this); if (onDone) onDone(last); }
private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { last = getCurrentColour(); if (onLive) onLive(last); }
    std::function<void(juce::Colour)> onLive, onDone;
    juce::Colour last;
};
}

void CadLayoutWorkspace::chooseColour()
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const auto start = effectiveColour(partId);
    auto popup = std::make_unique<ColourPopup>(start,
        [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), partId](juce::Colour c) { if (safe == nullptr) return; safe->colourPreview[partId] = c.getARGB() | 0xff000000u; safe->updateColours(); safe->updateControls(); },
        [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), partId, start](juce::Colour c)
        {
            if (safe == nullptr) return;
            safe->colourPreview.erase(partId);
            if (c != start) safe->setOverride(c.getARGB() | 0xff000000u); else { safe->updateColours(); safe->updateControls(); }
        });
    juce::CallOutBox::launchAsynchronously(std::move(popup), pickColourButton.getScreenBounds(), nullptr);
}

void CadLayoutWorkspace::alignMenu()
{
    juce::PopupMenu menu;
    const char* names[] = { "Left edges", "Right edges", "Front edges", "Back edges", "Centre horizontally", "Centre vertically" };
    for (int i = 0; i < 6; ++i) menu.addItem(i + 1, names[i]);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&alignButton), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result <= 0) return;
        const mfg::Align modes[] = { mfg::Align::left, mfg::Align::right, mfg::Align::front, mfg::Align::back, mfg::Align::centreX, mfg::Align::centreY };
        safe->edit([safe, mode = modes[result - 1]](Layout& l, juce::String& e) { return mfg::alignItems(l, safe->geometry, safe->selected, mode, e); });
    });
}

void CadLayoutWorkspace::distributeMenu()
{
    juce::PopupMenu menu; menu.addItem(1, "Equal gaps left to right"); menu.addItem(2, "Equal gaps front to back");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&distributeButton), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result <= 0) return;
        safe->edit([safe, alongX = result == 1](Layout& l, juce::String& e) { return mfg::distributeItems(l, safe->geometry, safe->selected, alongX, e); });
    });
}

void CadLayoutWorkspace::editProfile()
{
    const auto* currentPrinter = printer(); if (currentPrinter == nullptr) return;
    auto* window = new juce::AlertWindow("Printer profile", "Save a custom profile (a built-in profile is saved as a copy under a new id).", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("id", currentPrinter->builtIn ? currentPrinter->id + "-custom" : currentPrinter->id, "Id");
    window->addTextEditor("manufacturer", currentPrinter->manufacturer, "Manufacturer"); window->addTextEditor("model", currentPrinter->model + (currentPrinter->builtIn ? " (custom)" : ""), "Model");
    window->addTextEditor("w", juce::String(currentPrinter->bedWidthMm), "Bed width mm"); window->addTextEditor("d", juce::String(currentPrinter->bedDepthMm), "Bed depth mm"); window->addTextEditor("h", juce::String(currentPrinter->maxHeightMm), "Max height mm");
    window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey)); window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const auto base = *currentPrinter;
    window->enterModalState(true, juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), window, base](int result)
    {
        if (safe == nullptr || result != 1) return;
        auto profile = base; profile.builtIn = false;
        profile.id = window->getTextEditorContents("id").trim(); profile.manufacturer = window->getTextEditorContents("manufacturer").trim(); profile.model = window->getTextEditorContents("model").trim();
        profile.bedWidthMm = window->getTextEditorContents("w").getDoubleValue(); profile.bedDepthMm = window->getTextEditorContents("d").getDoubleValue(); profile.maxHeightMm = window->getTextEditorContents("h").getDoubleValue();
        if (base.builtIn) { profile.sourceName = "User-defined (based on " + base.manufacturer + " " + base.model + ")"; }
        juce::String error;
        if (!safe->catalog.save(profile, error)) { safe->showStatus(error, true); return; }
        safe->printerBox.clear(juce::dontSendNotification);
        for (const auto& p : safe->catalog.all()) safe->printerBox.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : " (custom)"), (int) (&p - safe->catalog.all().data()) + 1);
        safe->edit([id = profile.id](Layout& l, juce::String&) { l.printerId = id; return true; });
    }), true);
}

void CadLayoutWorkspace::chooseExport()
{
    const auto* p = printer(); if (p == nullptr) return;
    std::map<juce::String, CadFilamentSlot> map; juce::String error;
    if (!exporting::parseFilamentMap(filaments.getText(), map, error)) { showStatus(error, true); return; }
    const auto folder = document().file().existsAsFile() ? document().file().getParentDirectory() : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser>("Export manufacturing project", folder.getChildFile(document().file().existsAsFile() ? document().file().getFileNameWithoutExtension() + "-layout.3mf" : juce::String("layout.3mf")), "*.3mf");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting, [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), map](const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->runExport(c.getResult(), map);
    });
}

void CadLayoutWorkspace::runExport(const juce::File& file, const std::map<juce::String, CadFilamentSlot>& map)
{
    const auto* p = printer(); if (p == nullptr) return;
    mfg::ExportOptions options; options.output = file; options.overwrite = true; options.bambuCompatibility = bambuToggle.getToggleState();
    for (const auto& [name, slot] : map) { options.filamentSlotByMaterial[name] = slot.slot; options.externalByMaterial[name] = slot.external; }
    auto plan = std::make_shared<CadExportPlan>(); juce::String error;
    if (!mfg::planLayoutExport(document(), current, geometry, *p, options, *plan, error)) { showStatus(error, true); return; }
    showStatus("Exporting...", false); exportButton.setEnabled(false);
    std::thread([safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), plan]
    {
        const auto result = exporting::run(*plan);
        juce::MessageManager::callAsync([safe, result]
        {
            if (safe == nullptr) return;
            safe->exportButton.setEnabled(true);
            if (!result.ok) { safe->showStatus(result.error, true); return; }
            safe->showStatus("Saved " + result.files.joinIntoString(", ") + (result.warnings.isEmpty() ? juce::String() : "\n" + result.warnings.joinIntoString("  ")), false);
        });
    }).detach();
}

//==============================================================================
// Real-window acceptance check: the towel-holder layout in the 3-D workspace, GPU captures, and the interaction paths
// (synthetic pointer events to the viewport; native pointer input is not claimed).
namespace
{
class LayoutWorkspaceCheck final : private juce::Timer
{
public:
    explicit LayoutWorkspaceCheck(std::function<void(bool, juce::var)> done) : completion(std::move(done))
    {
        folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/layout-workspace-check"); folder.createDirectory();
        service = std::make_shared<CadCommandService>();
        juce::String e, a, b;
        const bool built = service->createBox(80, 30, 25, a, e) && service->createBox(30, 60, 25, b, e) && service->booleanOp("union", a, b, housingId, e) && service->rename(housingId, "Towel holder housing", e)
                           && service->createBox(50, 30, 12, insertId, e) && service->setPlacement(insertId, 120, 0, 0, 0, 0, 0, e) && service->rename(insertId, "Flexible insert", e);
        check(built, "towel-holder assembly built: " + e);
        const auto catalogFile = folder.getChildFile("catalog.json"); catalogFile.deleteFile(); service->setCatalogFile(catalogFile);
        const auto args = [](std::initializer_list<std::pair<const char*, juce::var>> items) { auto* o = new juce::DynamicObject(); for (const auto& i : items) o->setProperty(i.first, i.second); return juce::var(o); };
        const auto listing = service->catalogCommand(args({ { "action", "list" } }));
        juce::var petg, tpu;
        if (const auto* list = listing["catalog"]["materials"].getArray()) for (const auto& m : *list) { if (m["name"].toString() == "PETG - Standard") petg = m; if (m["name"].toString() == "TPU 95A") tpu = m; }
        check((bool) service->catalogCommand(args({ { "action", "useMaterial" }, { "material", petg["id"] }, { "feature", housingId } }))["ok"] && (bool) service->catalogCommand(args({ { "action", "useMaterial" }, { "material", tpu["id"] }, { "feature", insertId } }))["ok"], "PETG on the housing and TPU 95A on the insert");
        check(service->document().setAppearanceColour(housingId, metallicBlue, e) && service->document().setAppearanceColour(insertId, black, e), "metallic blue and black appearance colours");
        // 14 housings and 8 inserts, arranged, saved in the document before the workspace opens.
        mfg::Geometry geometry; check(mfg::extractParts(service->document(), geometry, e), "parts extracted: " + e);
        const auto printer = *mfg::PrinterCatalog().find("bambu-p2s");
        auto layout = mfg::createFromParts(geometry, printer); juce::String le;
        mfg::setQuantity(layout, housingId, 14, layout.plates.front().id, le); mfg::setQuantity(layout, insertId, 8, layout.plates.front().id, le); mfg::arrange(layout, geometry, printer, false);
        check(service->document().setManufacturingLayout(layout, e), "layout with several plates stored");
        workspace = std::make_unique<CadLayoutWorkspace>(service);
        window = std::make_unique<juce::DocumentWindow>("Manufacturing Layout check", juce::Colours::darkgrey, 0);
        window->setUsingNativeTitleBar(true); window->setContentNonOwned(workspace.get(), false); window->setBounds(40, 40, 1480, 920); window->setVisible(true);
        steps = {
            [this] { return waitForGl(); },
            [this] { return dataChecks(); },
            [this] { return capture("all-plates"); },
            [this] { return analyseAll(); },
            [this] { workspace->focusPlate(1); return true; },
            [this] { return capture("plate-2"); },
            [this] { return analyseFocus(); },
            [this] { workspace->showAllPlates(); return true; },
            [this] { return interactionTwo(); },
            [this] { return interactionThree(); },
            [this] { return capture("after-edits"); },
            [this] { finish(); return true; },
        };
        startTimerHz(20);
    }

private:
    static juce::MouseEvent event(juce::Component& c, juce::Point<float> p, int mods, juce::Point<float> down) { return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(mods), 1, 0, 0, 0, 0, &c, &c, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, true); }
    void check(bool ok, const juce::String& name) { auto* v = new juce::DynamicObject(); v->setProperty("name", name); v->setProperty("ok", ok); checks.add(v); if (!ok) ++failures; }
    juce::Image load(const juce::String& name) { return juce::ImageFileFormat::loadFrom(folder.getChildFile(name + ".gpu.png")); }
    bool capture(const juce::String& name)
    {
        if (!capturing)
        {
            folder.getChildFile(name + ".gpu.png").deleteFile();
            auto args = juce::JSON::parse(R"({"operation":"capture"})"); args.getDynamicObject()->setProperty("path", folder.getChildFile(name + ".gpu.png").getFullPathName());
            juce::String e; if (!workspace->viewport().controlCamera(args, e)) { error = e; return false; }
            capturing = true; return false;
        }
        const auto image = load(name);
        if (!image.isValid()) return false;
        capturing = false;
        // The scene as the GPU drew it, with the workspace panels and overlay painted around and over it.
        auto combined = workspace->createComponentSnapshot(workspace->getLocalBounds()); juce::Graphics g(combined);
        const auto view = workspace->getLocalArea(&workspace->viewport(), workspace->viewport().getLocalBounds());
        g.drawImage(image, view.toFloat()); g.drawImageAt(workspace->viewport().createComponentSnapshot(workspace->viewport().getLocalBounds()), view.getX(), view.getY());
        if (auto* overlay = workspace->overlayComponent()) g.drawImageAt(overlay->createComponentSnapshot(overlay->getLocalBounds()), overlay->getX(), overlay->getY());
        if (auto out = folder.getChildFile(name + ".png").createOutputStream()) { out->setPosition(0); out->truncate(); juce::PNGImageFormat().writeImageToStream(combined, *out); }
        lastImage = image;
        return true;
    }
    bool waitForGl() { return workspace->viewport().diagnostics().contains("OpenGL ") && workspace->poseSnapshot() != nullptr; }
    bool dataChecks()
    {
        const auto scene = workspace->sceneSnapshot(); const auto pose = workspace->poseSnapshot(); const auto& layout = workspace->layout();
        int plateMeshes = 0, frames = 0, parts = 0;
        if (scene != nullptr) for (const auto& m : scene->meshes) { if (m.featureId.startsWith("plate:")) ++plateMeshes; if (m.featureId.startsWith("frame:")) ++frames; if (m.featureId.startsWith("part:")) ++parts; }
        check(scene != nullptr && layout.plates.size() >= 2 && plateMeshes == (int) layout.plates.size() && frames == plateMeshes && parts == 2, "the 3-D scene has a build plate surface and frame for every plate and the two part meshes (" + juce::String(plateMeshes) + " plates, " + juce::String((int) layout.plates.size()) + " in the layout)");
        check(pose != nullptr && pose->instances.size() == layout.items.size() && layout.items.size() == 22 && pose->instancedFeatures.size() == 2, "every one of the 22 copies is placed in the scene as an instance of its part");
        bool colours = true; for (const auto& item : layout.items) colours = colours && workspace->displayedColour(item.id) == juce::Colour(item.partId == housingId ? metallicBlue : black);
        check(colours, "the housing copies are metallic blue and the insert copies black in the scene");
        // Every copy rests on its plate: transform the part's own points by the instance matrix and compare with the plate's rectangle.
        mfg::Geometry geometry; juce::String ge; mfg::extractParts(service->document(), geometry, ge);
        bool onPlates = pose != nullptr && !geometry.empty(); int checked = 0; double worstOut = 0.0; const auto printer = *mfg::PrinterCatalog().find(layout.printerId);   // a copy: the catalog is a temporary
        if (pose != nullptr) for (const auto& i : pose->instances)
        {
            const auto* item = layout.findItem(i.instanceId); const auto g = geometry.find(item != nullptr ? item->partId : juce::String());
            if (item == nullptr || g == geometry.end()) { onPlates = false; continue; }
            const auto origin = workspace->plateWorldOrigin(layout.plateIndex(item->plateId));
            double lo[3] { 1e9, 1e9, 1e9 }, hi[3] { -1e9, -1e9, -1e9 };
            for (const auto& p : g->second.points)
            {
                const double v[3] { i.matrix[0] * p.X() + i.matrix[4] * p.Y() + i.matrix[8] * p.Z() + i.matrix[12], i.matrix[1] * p.X() + i.matrix[5] * p.Y() + i.matrix[9] * p.Z() + i.matrix[13], i.matrix[2] * p.X() + i.matrix[6] * p.Y() + i.matrix[10] * p.Z() + i.matrix[14] };
                for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], v[k]); hi[k] = std::max(hi[k], v[k]); }
            }
            const double out = std::max({ origin.first - lo[0], hi[0] - (origin.first + printer.bedWidthMm), origin.second - lo[1], hi[1] - (origin.second + printer.bedDepthMm), std::abs(lo[2]), 0.0 });
            worstOut = std::max(worstOut, out); onPlates = onPlates && out < 0.01 && hi[2] <= printer.maxHeightMm; ++checked;
        }
        check(onPlates && checked == 22, "all 22 copies rest on their plates (lowest point at 0, footprint inside the plate); worst deviation " + juce::String(worstOut, 4) + " mm");
        check(!workspace->viewport().guideEnabled("floor"), "the plates replace the default floor grid");
        return true;
    }
    bool analyseAll()
    {
        int blue = 0, nearBlack = 0, plate = 0; const auto image = lastImage;
        for (int y = 0; y < image.getHeight(); y += 2) for (int x = 0; x < image.getWidth(); x += 2)
        {
            const auto c = image.getPixelAt(x, y);
            if (c.getBlue() > 90 && c.getBlue() > 1.35f * c.getRed() && c.getBlue() > 1.15f * c.getGreen()) ++blue;
            else if (c.getRed() < 14 && c.getGreen() < 14 && c.getBlue() < 14) ++nearBlack;
            else if (std::abs(c.getRed() - c.getGreen()) < 14 && std::abs(c.getGreen() - c.getBlue()) < 18 && c.getRed() > 36 && c.getRed() < 120) ++plate;
        }
        check(blue > 400, "the GPU image shows metallic blue housings (" + juce::String(blue) + " sampled pixels)");
        check(nearBlack > 100, "the GPU image shows black inserts (" + juce::String(nearBlack) + " sampled pixels)");
        check(plate > 4000, "the GPU image shows grey build plate surfaces (" + juce::String(plate) + " sampled pixels)");
        return true;
    }
    bool analyseFocus()
    {
        const auto camera = workspace->viewport().cameraState(); const auto origin = workspace->plateWorldOrigin(1); const auto p = *mfg::PrinterCatalog().find(workspace->layout().printerId);
        const double tx = camera["targetX"], ty = camera["targetY"];
        check(tx >= origin.first && tx <= origin.first + p.bedWidthMm && ty >= origin.second && ty <= origin.second + p.bedDepthMm && workspace->activePlateId() == workspace->layout().plates[1].id,
              "focusing plate 2 centres the camera on that plate (target " + juce::String(tx, 1) + ", " + juce::String(ty, 1) + "; plate x " + juce::String(origin.first, 1) + ".." + juce::String(origin.first + p.bedWidthMm, 1) + "; active " + workspace->activePlateId() + ")");
        return true;
    }
    // Pointer events to the real viewport: pick, select and drag a housing, then check the committed layout.
    bool interactionTwo()
    {
        auto& view = workspace->viewport(); const auto& layout = workspace->layout();
        juce::String target; for (const auto& i : layout.items) if (i.partId == housingId) { target = i.id; break; }
        const auto world = workspace->itemCentreWorld(target); juce::Point<float> screen;
        const bool visible = view.worldToScreen(world, screen);
        const auto picked = visible ? view.pickBody(screen) : juce::String();
        check(visible && picked == target, "a click on a part in the 3-D view picks that exact copy (picked '" + picked + "', expected '" + target + "')");
        const auto before = *layout.findItem(target);
        const auto serialBefore = service->document().manufacturingRevision();
        view.mouseDown(event(view, screen, juce::ModifierKeys::leftButtonModifier, screen));
        check(workspace->selectedItems().contains(target) && workspace->selectedItems().size() == 1, "pressing on the part selects it");
        view.mouseDrag(event(view, screen + juce::Point<float>(30.0f, 0.0f), juce::ModifierKeys::leftButtonModifier, screen));
        view.mouseUp(event(view, screen + juce::Point<float>(30.0f, 0.0f), 0, screen));
        const auto after = workspace->layout().findItem(target);
        check(after != nullptr && service->document().manufacturingRevision() > serialBefore && (std::abs(after->x - before.x) > 1.0 || std::abs(after->y - before.y) > 1.0) && after->plateId == before.plateId, "dragging the part moves it on its plate as one document command");
        moved = target;
        return true;
    }
    bool interactionThree()
    {
        auto& view = workspace->viewport(); const auto layout = workspace->layout();
        const auto* item = layout.findItem(moved);
        if (item == nullptr) { check(false, "the dragged part still exists"); return true; }
        const auto targetPlateId = item->plateId == layout.plates.front().id ? layout.plates.back().id : layout.plates.front().id;
        const auto a = workspace->plateWorldOrigin(layout.plateIndex(item->plateId)), b = workspace->plateWorldOrigin(layout.plateIndex(targetPlateId));
        const std::array<float, 3> delta { (float) (b.first - a.first), (float) (b.second - a.second), 0.0f };   // the same spot, one plate over
        view.onObjectPressed(moved, juce::ModifierKeys());
        view.onObjectDragged(moved, delta, true);
        const auto* dropped = workspace->layout().findItem(moved);
        check(dropped != nullptr && dropped->plateId == targetPlateId, "dropping a part over another plate moves it to that plate");
        const auto rotBefore = workspace->layout().findItem(moved)->rotZ;
        Viewport3D::Manipulation turn; turn.rotate = true; turn.axis = 2; turn.amount = juce::MathConstants<double>::halfPi;
        check(view.onManipulated(turn) && std::abs(std::fmod(workspace->layout().findItem(moved)->rotZ - rotBefore + 360.0, 360.0) - 90.0) < 1e-6, "the rotate gizmo turns the part 90 degrees about Z");
        const int count = (int) workspace->layout().items.size();
        workspace->duplicateSelected(); check((int) workspace->layout().items.size() == count + 1, "duplicating adds one instance");
        workspace->deleteSelected(); check((int) workspace->layout().items.size() == count, "deleting removes the instance");
        juce::String e; const bool undone = service->undo(e) && service->undo(e);
        check(undone, "layout edits undo through the document: " + e);
        workspace->refresh(true);
        workspace->selectItems(juce::StringArray(moved)); view.onObjectPressed(moved, juce::ModifierKeys()); view.onObjectDragged(moved, { 5000.0f, 0.0f, 0.0f }, true);
        check(workspace->statusText().contains("need attention"), "a part dropped outside a plate is flagged: " + workspace->statusText());
        service->undo(e); workspace->refresh(true);
        return true;
    }
    void timerCallback() override
    {
        if (++ticks > 600) { check(false, "workspace check finished within its time limit (step " + juce::String(step) + ", " + error + ")"); finish(); return; }
        workspace->viewport().prepareFrame(0.0f, (std::uint64_t) ticks + 1000000);
        if (step < (int) steps.size() && steps[(size_t) step]()) ++step;
    }
    void finish()
    {
        stopTimer(); window->clearContentComponent(); window->setVisible(false);
        auto* result = new juce::DynamicObject(); result->setProperty("ok", failures == 0); result->setProperty("passed", checks.size() - failures); result->setProperty("failed", failures); result->setProperty("checks", checks); result->setProperty("nativePointer", false); result->setProperty("renderFolder", folder.getFullPathName());
        juce::var report(result); auto done = std::move(completion); const bool ok = failures == 0;
        juce::MessageManager::callAsync([this, done = std::move(done), report, ok] { workspace.reset(); window.reset(); delete this; done(ok, report); });
    }

    static constexpr juce::uint32 metallicBlue = 0xff2d5aa6u, black = 0xff000000u;
    std::function<void(bool, juce::var)> completion;
    juce::File folder;
    std::shared_ptr<CadCommandService> service;
    std::unique_ptr<CadLayoutWorkspace> workspace;
    std::unique_ptr<juce::DocumentWindow> window;
    juce::String housingId, insertId, moved, error;
    juce::Array<juce::var> checks; int failures = 0, ticks = 0, step = 0; bool capturing = false;
    juce::Image lastImage;
    std::vector<std::function<bool()>> steps;
};
}

void startLayoutWorkspaceCheck(std::function<void(bool, juce::var)> done) { new LayoutWorkspaceCheck(std::move(done)); }
