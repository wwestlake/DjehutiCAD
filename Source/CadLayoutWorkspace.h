#pragma once

#include <JuceHeader.h>

#include "CadDocument.h"
#include "CadManufacturing.h"
#include "CadTooltipWindow.h"
#include "Viewport3D.h"

#include <map>
#include <memory>

// Manufacturing Layout: a primary workspace (like Craft Designer, a centre tab of the main window) in the style of a slicer's Prepare
// view. The build plates are 3-D surfaces in one scene with the actual part geometry resting on them, in their colours; the camera
// orbits, pans and zooms; parts are picked, dragged between plates, rotated with a gizmo, duplicated and deleted in the viewport.
// Toolbar, parts and plates lists, plate strip and inspector are ordinary panels of the workspace; nothing needs a modal dialog.
// The manufacturing engine (mfg::) and the document commands are unchanged: every edit is one undoable layout command.
class CadLayoutWorkspace final : public juce::Component, public juce::KeyListener, private juce::Timer
{
public:
    explicit CadLayoutWorkspace(std::shared_ptr<djehuti::cad::CadCommandService> service);
    ~CadLayoutWorkspace() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

    // Inspection and test access (message thread).
    Viewport3D& viewport() { return view; }
    const djehuti::cad::mfg::Layout& layout() const { return current; }
    const juce::StringArray& selectedItems() const { return selected; }
    const juce::String& activePlateId() const { return activePlate; }
    std::shared_ptr<const djehuti::cad::CadRenderSnapshot> sceneSnapshot() const { return scene; }
    std::shared_ptr<const djehuti::cad::CadPoseSnapshot> poseSnapshot() const { return pose; }
    juce::Colour displayedColour(const juce::String& drawId) const;
    std::array<float, 3> itemCentreWorld(const juce::String& itemId) const;   // world mm: plate position plus the item's pose, at half its height
    std::pair<double, double> plateWorldOrigin(int index) const { return plateOrigin(index); }
    juce::Component* overlayComponent();
    void selectItems(const juce::StringArray& ids);
    void focusPlate(int index);
    void showAllPlates();
    void arrangeAll(bool onlyFree);
    void duplicateSelected();
    void deleteSelected();
    void undoRedo(bool redo);
    void restoreParts();
    void applyQuantity(int delta);
    void applyQuantityText();
    void selectPartRows(const juce::SparseSet<int>& rows);
    juce::StringArray activeParts() const;   // the component types the inspector acts on: those of the selected copies, or the ones picked in the parts list
    void refresh(bool forceScene = false);   // re-read the document now
    juce::String statusText() const { return status.getText(); }
    // One printed grid line as built into the scene: plate index, direction, position in mm from the plate origin, tier (1 minor, 2 major, 3 reference, 4 axis) and height above the surface.
    struct GridStrip { size_t plate = 0; bool vertical = false; double position = 0.0; int tier = 1; float z = 0.0f; };
    const std::vector<GridStrip>& gridStrips() const { return strips; }
    // The centimetre (or inch) numbers engraved on a plate's bottom and left rims, and the text on each plate's tab, as built into the scene.
    struct RimNumber { size_t plate = 0; bool bottom = true; double position = 0.0; juce::String text; };
    const std::vector<RimNumber>& rimNumbers() const { return numbers; }
    const std::vector<juce::String>& tabTexts() const { return tabLabels; }
    juce::Component& toolbarComponent();
    juce::Component* toolbarIcon(const juce::String& key);
    juce::ComboBox& surfaceSelector() { return surfaceBox; }
    juce::ComboBox& unitSelector() { return unitBox; }
    juce::ToggleButton& gridToggleButton() { return gridToggle; }
    juce::ToggleButton& cardToggleButton() { return cardToggle; }
    juce::TextEditor& spacingField() { return spacing; }
    juce::TextEditor& poseXField() { return poseX; }
    juce::TextEditor& quantityField() { return qtyValue; }
    juce::TextEditor& nameField() { return partNameEdit; }
    juce::TextButton& quantityPlusButton() { return qtyPlus; }
    juce::TextButton& addPartsToolbarButton() { return addPartsButton; }
    juce::ListBox& partsListBox() { return partsList; }
    void updateFromCad() { syncFromDocument(true); }
    // Full 3-D placement of the selected copies (the same operations as the inspector, the toolbar and the viewport gizmo).
    void placeOnPlate() { placeSelectedOnPlate(); }
    void turnSelectedAbout(char axis, double degrees) { turnAbout(axis, degrees); }
    void resetSelectedOrientation() { resetRotation(); }
    juce::Component& inspectorComponent();
    juce::Viewport& inspectorViewport() { return inspectorView; }
    bool manipulatedForTest(const Viewport3D::Manipulation& m) { return manipulated(m); }
    juce::ToggleButton& allCopiesButton() { return allCopiesToggle; }
    juce::TextEditor& poseZField() { return poseZ; }
    juce::TextEditor& rotationXField() { return rotXField; }
    juce::TextEditor& rotationYField() { return rotYField; }
    juce::TextEditor& rotationZField() { return poseRot; }
    void applyPoseFields() { applyPose(); }
    void applyRotationFields() { applyRotation(); }
    void syncNow() { syncFromDocument(false); }   // what the timer does when the model or layout changed: nothing is stored
    // Source parts: which CAD bodies are manufactured (by id; names are only displayed). The dialog lists every solid body with what it is.
    void chooseSources();
    bool applySourceSelection(const std::vector<juce::String>& ids, juce::String& error);
    void flipSelectedParts();   // turns the selected parts over (180 degrees about X): every copy, the CAD model untouched
    const std::vector<djehuti::cad::mfg::SourceState>& sourceStates() const { return sourceStatesCache; }
    const std::vector<djehuti::cad::mfg::SourceProblem>& sourceProblems() const { return problemsCache; }
    const djehuti::cad::mfg::Geometry& partGeometry() const { return geometry; }
    juce::TextButton& updateToolbarButton() { return updateButton; }
    juce::TextButton& flipToolbarButton() { return flipButton; }
    juce::TextButton& sourcesToolbarButton() { return sourcesButton; }
    juce::var command(const juce::var& arguments);   // automation (the cad_layout tool): state, sources, update, quantity, orientation, capture
    juce::Image sourcesDialogImage();                 // the Sources dialog, rendered for documentation and checks

private:
    class Overlay;
    class PlateStrip;
    class PartsModel;
    class PlatesModel;
    class Toolbar;
    class SourcesDialog;
    class InspectorContent;
    friend class SourcesDialog;
    friend class InspectorContent;
    friend class Toolbar;
    friend class Overlay;
    friend class PlateStrip;
    friend class PartsModel;
    friend class PlatesModel;

    using Layout = djehuti::cad::mfg::Layout;

    void timerCallback() override;
    void wake();
    void buildUi();
    void syncFromDocument(bool force);
    void rebuildScene();
    void rebuildPose();
    void updateColours();
    void updateGizmo();
    std::vector<double> plateScales() const;  // screen pixels per millimetre on each plate near its visible part; 0 when the plate is off screen
    // Graph-paper level of detail per plate: (level, width bucket). The grid is printed into the plate surface geometry, so it is rebuilt when the zoom crosses a threshold.
    std::vector<std::pair<int, int>> gridPlan() const;
    juce::String gridKey() const;            // identifies gridPlan() plus the display unit; changes when the camera crosses a threshold
    void regenerateScene();
    void editSurfaceDialog();
    void updateControls();
    void showStatus(const juce::String& text, bool error = false);
    const djehuti::cad::mfg::PrinterProfile* printer() const;
    djehuti::cad::CadDocument& document() { return service->document(); }
    std::pair<double, double> plateOrigin(int index) const;
    juce::Colour effectiveColour(const juce::String& partId) const;
    juce::String partName(const juce::String& partId) const;
    const djehuti::cad::mfg::OrientedPart* orientedFor(const juce::String& partId) const;
    const djehuti::cad::mfg::OrientedPart* orientedFor(const djehuti::cad::mfg::LayoutItem& item) const;   // this copy's own orientation
    // Property inspector (right panel): sections of labelled controls in a scrolling column.
    int layoutInspector(int width);
    juce::StringArray rotationTargets() const;   // the selected copies, else every copy of the parts picked in the list
    void applyRotation();
    void commitFilamentMap();
    void turnAbout(char axis, double degrees);
    void resetRotation();
    void placeSelectedOnPlate();
    void liftSelected(double deltaMm);
    juce::String sourceDescription(const juce::String& partId) const;

    bool edit(const std::function<bool(Layout&, juce::String&)>& action);
    bool pressed(const juce::String& drawId, const juce::ModifierKeys& mods);
    void dragged(const std::array<float, 3>& delta, bool finished);
    bool manipulated(const Viewport3D::Manipulation& m);
    void contextMenu(const juce::String& drawId, juce::Point<int> screen);
    bool handleKey(const juce::KeyPress& key);
    void applyPose();
    void applyPartName();
    void applyOrientation();
    void applyColourText();
    void chooseColour();
    void setOverride(std::optional<juce::uint32> colour);
    void moveSelectedTo(const juce::String& plateId);
    void alignMenu();
    void distributeMenu();
    void editProfile();
    void chooseExport();
    void runExport(const juce::File& file, const std::map<juce::String, djehuti::cad::CadFilamentSlot>& map);
    // The filament numbers an export uses: what the user typed, plus (for materials they left out) the next free number in the order the materials first appear in the layout.
    std::map<juce::String, djehuti::cad::CadFilamentSlot> effectiveFilamentMap(const std::map<juce::String, djehuti::cad::CadFilamentSlot>& typed) const;
    void turnSelected(double degrees);
    void nudgeSelected(double dx, double dy);
    juce::StringArray selectionOrPlate(const Layout& l) const;
    juce::String selectedPartId() const;

    std::shared_ptr<djehuti::cad::CadCommandService> service;
    Viewport3D view { 0 };
    djehuti::cad::mfg::PrinterCatalog catalog;
    djehuti::cad::mfg::Geometry geometry;
    Layout current;
    std::map<juce::String, int> issues;
    mutable std::map<juce::String, djehuti::cad::mfg::OrientedPart> orientCache;
    std::map<juce::String, djehuti::cad::CadMesh> partMeshes;
    juce::String activePlate, scenePlateSignature, scenePartSignature;
    juce::StringArray selected, pickedParts;
    std::vector<djehuti::cad::CadOverlayLine> volumeLines;
    std::vector<GridStrip> strips;
    std::vector<RimNumber> numbers;
    std::vector<juce::String> tabLabels;
    juce::String lastGridKey;
    juce::Component::SafePointer<juce::Component> keyHost;
    std::shared_ptr<const djehuti::cad::CadRenderSnapshot> scene;
    std::shared_ptr<const djehuti::cad::CadPoseSnapshot> pose;
    std::uint64_t sceneRevision = 0, poseSerial = 0, shownLayoutRevision = ~0ull, shownDocumentRevision = ~0ull, shownDocumentInstance = ~0ull, frameSerial = 0, shownOverlay = 0;
    std::optional<std::array<double, 2>> dragDelta;
    std::map<juce::String, juce::uint32> colourPreview;   // live colour while the picker is open (partId -> ARGB)
    bool updating = false, fastFrames = true;
    int idleTicks = 0;

    // UI
    std::unique_ptr<Overlay> overlay;
    std::unique_ptr<PlateStrip> strip;
    std::unique_ptr<Toolbar> toolbar;
    // Hover tips for everything in this workspace (the toolbar, the inspector, the panels): the tip windows of the other workspaces only answer for their own
    // components, so without this one no control here ever showed a tooltip.
    CadTooltipWindow tooltipWindow { *this };
    juce::var tooltipReport(const juce::String& key, const juce::String& imagePath);
    std::vector<djehuti::cad::mfg::SourceState> sourceStatesCache;     // each layout part checked against the model at the last sync
    std::vector<djehuti::cad::mfg::SourceProblem> problemsCache;       // sources that could not be loaded
    juce::String extractedKey;                                          // which bodies the current geometry was extracted for
    std::unique_ptr<PartsModel> partsModel;
    std::unique_ptr<PlatesModel> platesModel;
    juce::ListBox partsList, platesList;
    juce::ComboBox printerBox, orientX, orientY, namedColours, surfaceBox, unitBox;
    juce::TextEditor poseZ, rotXField, rotYField, poseX, poseY, poseRot, plateName, colourHex, filaments, spacing, snap, qtyValue, partNameEdit;
    juce::ToggleButton gridToggle { "Plate grid" }, cardToggle { "Plate tab" }, snapToggle { "Snap" }, bambuToggle { "Bambu Studio project metadata" };
    juce::Label printerNote, partTitle, itemTitle, colourTitle, plateTitle, exportTitle, status, spacingLabel, snapLabel, qtyLabel, nameLabel, surfaceLabel;
    juce::TextButton arrangeAllButton { "Arrange all" }, arrangeFreeButton { "Arrange free" }, alignButton { "Align" }, distributeButton { "Distribute" }, gridButton { "Grid" }, snapNowButton { "Snap to grid" },
        copyButton { "Copy" }, deleteButton { "Delete" }, rotateButton { "Rotate 90" }, allPlatesButton { "All plates" }, focusButton { "Focus plate" }, topButton { "Top" }, isoButton { "Iso" },
        updateButton { "Update from Model" }, sourcesButton { "Sources..." }, flipButton { "Flip over" }, addPartsButton { "Add parts" }, undoButton { "Undo" }, redoButton { "Redo" }, exportButton { "Export Bambu project..." }, profileButton { "Printer..." }, addPlateButton { "+ Plate" }, duplicatePlateButton { "Duplicate" }, removePlateButton { "Remove" },
        customSurfaceButton { "Custom..." }, allSurfacesButton { "All plates" }, qtyMinus { "-" }, qtyPlus { "+" }, poseApplyButton { "Apply" }, turnLeft { "-90" }, turnRight { "+90" }, pickColourButton { "Pick..." }, cadColourButton { "CAD colour" };
    juce::Rectangle<int> colourSwatch;
    std::unique_ptr<InspectorContent> inspector; juce::Viewport inspectorView;
    juce::Label secPart, secPosition, secOrientation, lblName, lblSource, lblQty, qtyUnit, lblX, lblY, lblZ, unitX, unitY, unitZ, lblRotX, lblRotY, lblRotZ, degX, degY, degZ, lblColour, lblNamed, lblFilaments,
                sourceNote, coordNote, rotationNote, exportNote;
    juce::TextButton applyPositionButton { "Apply position" }, placePanelButton { "Place on plate" }, revertPoseButton { "Revert" }, applyRotationButton { "Apply rotation" }, resetRotationButton { "Reset orientation" },
                     flipPanelButton { "Flip over" }, xMinus { "-90" }, xPlus { "+90" }, yMinus { "-90" }, yPlus { "+90" }, placeButton { "Place on plate" }, resetOrientButton { "Reset orientation" };
    juce::ToggleButton allCopiesToggle { "Turn every copy of the part" };
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CadLayoutWorkspace)
};
