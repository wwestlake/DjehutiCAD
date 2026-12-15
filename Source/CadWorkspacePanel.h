#pragma once

#include <JuceHeader.h>
#include "CadDocument.h"
#include "Viewport3D.h"
#include "CadMotionRuntime.h"
#include "MotionLink.h"
#include "CadSelection.h"
#include "CadInterference.h"
#include "WorkspaceMenu.h"
#include "CadSaveProtection.h"
#include "CadTooltipWindow.h"

// Mechanical CAD workspace: model tree on the left, the model view or active sketch in the centre, and a
// contextual task panel on the right. All modeling goes through the shared CadCommandService.
class SketchToolPalette;
class CadFloatingToolbar;
class CadSketchSymmetryControls;
namespace djehuti::cad::ui { struct SnapPreferences;struct ReferenceInput; }
bool runSketchUsabilityCheck(juce::var& report);
namespace djehuti::cad { bool runCadLatheCheck(juce::var&); bool runCadLoftCheck(juce::var&); }

class CadWorkspacePanel final : public juce::Component,
                                private juce::KeyListener,
                                private juce::Timer,
                                private juce::AsyncUpdater
{
public:
    explicit CadWorkspacePanel(std::shared_ptr<djehuti::cad::CadCommandService> service);
    ~CadWorkspacePanel() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    // Undo/redo keys also arrive through the top-level window, for when keyboard focus is not inside this panel.
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;
    void parentHierarchyChanged() override;
    void newDocument(bool discardConfirmed=false);
    void openDocument();
    void saveDocument();
    void saveDocumentAs();
    void confirmClose(djehuti::cad::saveprotection::Completion);
    // Shared Export... dialog; the selected body or instance is checked initially, otherwise the whole visible model.
    void showExportDialog();
    void showMaterialsManager();
    juce::String layoutState() const;
    void restoreLayoutState(const juce::String& state);
    void setMotion(std::shared_ptr<djehuti::cad::CadMotionRuntime> runtime, djehuti::motion::MotionLink* link);
    void setSelection(std::shared_ptr<djehuti::cad::CadSelection> shared);
    std::function<void()> onOpenViews;
    WorkspaceMenu workspaceMenu;
    juce::String viewState() const;
    void restoreViewState(const juce::String& json);
    void viewContextCommand(const juce::String&, const djehuti::cad::CadPick&);
    bool executeUiCommand(const juce::String& command);
    bool uiToolActive(const juce::String& command) const;
    bool uiCommandEnabled(const juce::String& command) const;
    // Shared by HTTP, BYOK and the FRust/node workspace command. Message thread only.
    juce::var automation(const juce::var& arguments);
    juce::var automationState();
    // Shared interference inspection (UI command and cad_check_interference). referencePose inspects the saved
    // placements instead of the pose shown and is not displayed. Returns the structured report.
    juce::var checkInterference(bool referencePose);
    void clearInterference();
    void setInspectionLines(std::vector<djehuti::cad::CadOverlayLine> lines) { modelView.setInspectionLines(std::move(lines)); }
    // Appearance colours of the document as the 3D view draws them (before any selection highlight).
    void refreshAppearance() { updateHighlights(); }
    juce::Colour appearanceShown(const juce::String& drawId, juce::Colour fallback) const { return modelView.baseColourOf(drawId, fallback); }

private:
    friend bool runCadSaveProtectionCheck(juce::var&);
    djehuti::cad::saveprotection::Prompt unsavedPrompt;
    bool closePending=false;
    void finishSaveAs(const juce::File&,std::uint64_t,djehuti::cad::saveprotection::Completion);
    void saveWithCompletion(bool saveAs,djehuti::cad::saveprotection::Completion);
    bool automationInProgress = false;
    void postUiAction(std::function<void()> action) { if (automationInProgress) action(); else juce::MessageManager::callAsync(std::move(action)); }
    enum class Task { none, body, sketch, createSketch, sketchEdit, sketchEntity, newBox, newCylinder, extrude, revolve, lathe, cut, fillet, chamfer, hole, replication, modeling, gearPair, cursor, reference, referenceTransform, boolean, instance, joint, newInstance, newJoint, link, coupling, newCoupling, ik, subshape, interference };
    friend bool runWorkspaceNavigationCheck(juce::var&);
    friend class CadMainToolbarCheck;
    friend bool runSketchToolboxCheck(juce::var&);
    friend bool runSketchReferenceCheck(juce::var&);
    friend bool runPlacementWorkflowCheck(juce::var&);
    friend bool runConstructionReferenceCheck(juce::var&);
    friend bool runAdvancedSketchCheck(juce::var&);
    friend bool runSketchUsabilityCheck(juce::var&);
    friend bool djehuti::cad::runCadLatheCheck(juce::var&);
    friend bool djehuti::cad::runCadLoftCheck(juce::var&);
    friend bool runSketchLineRepairCheck(juce::var&);
    friend bool runCadWorkflowUiCheck(juce::var&);
    class SketchEntityItem;
    class FeatureItem;
    class GroupItem;
    class SketchCanvas;
    class TaskForm;

    void timerCallback() override;
    void wakeFrames();
    void handleAsyncUpdate() override;
    void refreshFromDocument(bool force = false);
    void refreshTree();
    void syncTreeSelection();
    void featureClicked(const juce::String& id);
    void bodyPicked(const juce::String& id);
    void selectFeature(const juce::String& id);
    void selectSketchEntity(const juce::String& id, bool second);
    void startTask(Task next, const juce::String& kind = {});
    void requestRebuild(bool keepValues);
    void rebuildTaskPanel(bool keepValues);
    void assignRole(const juce::String& id);
    void validateTask();
    void acceptTask();
    void cancelTask();
    void enterSketch(const juce::String& sketchId);
    void finishSketch();
    void setSketchTool(const juce::String& tool);
    void chooseConstraint();
    void addConstraint();
    // Order 3 constraint workflow: relations are created from the picked geometry, listed with their state, inspected, re-valued and deleted.
    void addGeometricConstraint(const juce::String& type);
    void addGeometricConstraintSection();
    // Order 4: dimensions (the Dimension tool in the panel) and the document-level parameter editor.
    void addDimensionSection();
    void addParameterSection();
    void addFeatureExpressionSection(const juce::String& featureId);
    void applyFeatureExpressionFields(const juce::String& featureId);
    std::map<juce::String, juce::String> featureExpressionInitial;   // the text each parameter field started with, so Apply only touches edited fields
    bool dimensionTokens(juce::String& type, juce::String& first, juce::String& second, juce::String& problem) const;
    void placeDimension(bool reference);
    void toggleSelectedDimensionMode();
    bool isReferenceDimension(const juce::String& id) const;
    void setDimensionLabelFromCanvas(const juce::String& id, double u, double v);
    void selectParameter(const juce::String& name);
    void parameterAction(const juce::String& action);
    void applyDisplaySettings();
    bool constraintTokens(const juce::String& type, juce::String& first, juce::String& second, juce::String& third, double& value, juce::String& problem) const;
    double measuredRelationAngle() const;
    void selectSketchConstraint(const juce::String& id);
    bool deleteSelectedConstraint();
    void addSketchVertexToSelection(const juce::String& pointRef);
    void sketchGeometryAdded(const juce::String& what, const juce::String& entityOrGroup);
    void sketchEntityClicked(const juce::String& sketch, const juce::String& entity, bool second);
    void showSketchEntityMenu(const juce::String& sketch, const juce::String& entity, juce::Point<int> screenPosition);
    juce::PopupMenu::Options sketchEntityMenuOptions(juce::Point<int> screenPosition);
    void syncLineProperties(bool polar);
    bool lineAnglesInRadians = false;
    bool lineClickAndDrag = false;
    int polygonSides = 6;          // Polygon tool
    double slotWidth = 10.0;       // Slot tool, mm
    void updateFloatingTools();
    void symmetryOperation(const juce::var&);
    bool pickingSymmetryCentre=false;
    std::unique_ptr<CadSketchSymmetryControls> symmetryControls;
    void showReferenceControls();
    bool configureReferences(const juce::var&,juce::String& error);
    juce::var referenceState();
    std::vector<djehuti::cad::ui::ReferenceInput> referenceInputs();
    void referencePreferencesChanged();
    bool faceSnapAvailable() const;
    bool refineFaceSnap(djehuti::cad::CadPick&) const;
    std::unique_ptr<CadFloatingToolbar> modifyPalette,snapPalette,modelSelectionPalette;
    std::unique_ptr<djehuti::cad::ui::SnapPreferences> snapPreferences;
    bool showReferenceSketches=true,showReferenceSolids=true,snapReferences=true,referenceSelection=false;
    float referenceOpacity=.4f;
    juce::String selectedReference,referenceFileKey;
    juce::var referenceVisibility,referenceDocuments;
    std::uint64_t referenceSerial=0,referenceDocument=0,referencePoseSerial=0;
    bool deleteSelectedSketchEntities();
    bool handleSketchKey(const juce::KeyPress&);
    // Interactive sketch edits committed by the canvas (one document command each): vertex/handle drag,
    // vertex insertion. selectSketchVertex selects an endpoint ("<entity>:p1|p2") for precise editing.
    void selectSketchVertex(const juce::String& pointRef);
    std::vector<int> eligibleEdges(const juce::String&,int* skipped=nullptr) const;
    void chooseAll(bool clear=false);
    bool handleModelKey(const juce::KeyPress&);
    void showSketches(bool);
    bool sketchShown(const juce::String&) const;
    // Sketch-reference visibility (per active sketch, stored in its document record; independent of 3D visibility).
    bool sketchReferenceApplicable(const juce::String& id) const;
    bool sketchReferenceShown(const juce::String& id) const;
    void toggleSketchReference(const juce::String& id);
    // Move/Rotate tool: the viewport manipulator on the selected body or assembly instance (placement only).
    bool transformTool = false, transformLocal = false;
    juce::String manipulatorKey;
    void updateManipulator(bool force);
    bool applyManipulation(const Viewport3D::Manipulation& m);
    bool manipulable(const juce::String& id, juce::String& reason) const;
    // Working cursor and construction references (CadWorkspaceConstruction.inc). The cursor is temporary workspace
    // state; references are document data edited only through the document's reference and transform commands.
    std::array<double, 3> cursorWorld { 0, 0, 0 };
    bool cursorShown = true, cursorSnapping = true;
    juce::String cursorNote = "origin";
    juce::String editingReferenceId, constructionKey, snapCacheKey, manipulatorPivotRef;
    std::map<juce::String, double> formExact;           // exact stored value behind each numeric field's display text
    std::map<juce::String, juce::String> formInitial;   // text each numeric field showed when its form was built: unchanged fields are never re-submitted
    juce::var markerState() const;
    std::map<juce::String, std::vector<djehuti::cad::CadSnapPoint>> snapCache;
    juce::StringArray sourceChoiceIds, targetChoiceIds, referenceChoiceIds;   // option ids behind the most recently built dropdowns
    bool isReference(const juce::String& id) const;
    bool referenceVisible(const juce::String& id) const;
    void updateConstructionDisplay(bool force);
    const std::vector<djehuti::cad::CadSnapPoint>& snapPointsFor(const juce::String& bodyId);
    bool cursorPointAt(juce::Point<float> viewPosition, std::array<double, 3>& world, juce::String& label);
    void setCursor(const std::array<double, 3>& world, const juce::String& note);
    void setCursorPlacing(bool on);
    bool cursorToSelection(juce::String& note);
    void placeCursorFromSketch(double u, double v, const juce::String& snapNote);
    juce::var cursorState() const;
    juce::var cursorCommand(const juce::var& args, juce::String& error);
    bool bodyCentre(const juce::String& id, std::array<double, 3>& centre) const;
    void addCursorFields();
    void addReferenceFields();
    void addReferenceTransformFields();
    juce::var readReferenceForm(juce::String& error) const;
    juce::var readReferenceTransform(juce::String& error) const;
    void acceptReference();
    void acceptReferenceTransform();
    void closeConstructionTask();
    void toggleReferenceVisible(const juce::String& id);
    void showReferenceMenu(const juce::String& id);
    void pickReferenceForTransform(const juce::String& id);
    juce::StringArray referenceOptions(bool includeBlank, const juce::String& blank);
    juce::StringArray targetOptions(const juce::String& blank);
public:
    std::function<void()> onOpenComponentLibrary;   // set by the application: shows the Component Library
    std::function<void()> onOpenLayout;             // set by the application: shows the Manufacturing Layout workspace
    void focusInsertedComponent(const juce::String& instanceId);
private:
    juce::PopupMenu sketchReferenceMenu(const juce::String& id) const;
    void runSketchReferenceMenu(const juce::String& sketch, const juce::String& id, int result);
    bool handleHistoryKey(const juce::KeyPress& key);
    bool moveSketchPoint(const juce::String& pointRef, double u, double v);
    bool insertSketchVertex(const juce::String& lineId, double u, double v);
    void updateToolbar();
    void updateHighlights();
    std::uint64_t shownAppearanceRevision = ~0ull;
    void setMessage(const juce::String& text, int severity);
    void showError(const juce::String& error) { setMessage(error, 2); }
    void showFeatureMenu(const juce::String& id);
    void toggleVisibility(const juce::String& id);
    juce::StringArray visibilityTargets() const;
    bool applyVisibilityCommand(const juce::String& command);
    void deleteFeature(const juce::String& id);
    bool isSolid(const juce::String& id) const;
    juce::String featureName(const juce::String& id) const;
    juce::Colour colourFor(const juce::String& id) const;
    juce::String applicableConstraintTypes() const;
    bool isInstance(const juce::String& id) const;
    bool isJoint(const juce::String& id) const;
    bool isCoupling(const juce::String& id) const;
    void addCouplingFields(const djehuti::cad::CadCoupling* existing);
    bool readCoupling(djehuti::cad::CadCoupling& coupling, juce::String& error) const;
    void addMechanismStatus();
    void mechanismChanged();
    bool isCommandTask() const;
    bool jointReferenceFrame(const juce::String& jointId, gp_Trsf& world) const;
    void addMotionPanels(juce::String& title, juce::String& instruction, juce::String& accept, bool& showAccept, bool& showCancel);
    bool acceptMotionTask();
    void validateMotionTask(juce::String& problem, int& severity);
    void saveMapping();
    void previewJoint(bool reset);
    void sendLifecycle(const juce::String& command);
    void linkChanged();
    // Inverse kinematics task panel. The draft is the edited (possibly unsaved) task; Save stores it.
    bool isIkTask(const juce::String& id) const;
    juce::String supportText(const djehuti::cad::CadSketch& sketch) const;
    // The selected face, if it can support a sketch (planar and persistently named); otherwise why not.
    bool selectedSupport(djehuti::cad::CadFaceInfo& face, juce::String& reason) const;
    void selectionChanged();
    void addSubshapePanel(juce::String& title, juce::String& instruction);
    void loadIkDraft(const juce::String& taskId);
    void addIkPanel(juce::String& title, juce::String& instruction, juce::String& accept, bool& showAccept, bool& showCancel);
    void addInterferencePanel(juce::String& title, juce::String& instruction);
    void markInterferenceStale();
    void validateIkPanel(juce::String& problem, int& severity);
    void readIkForm();
    void showIkMarkers();
    void solveIkDraft();
    bool saveIkDraft();
    void captureIkTarget();
    void ikTargetDragged(const juce::String& targetId, const std::array<float, 3>& point, bool finished);

    std::shared_ptr<djehuti::cad::CadCommandService> service;
    juce::Component::SafePointer<juce::Component> keyHost;   // top-level component this panel listens to for undo/redo keys
    CadTooltipWindow tooltipWindow { *this };
    juce::Label modeLabel, statusLabel, unitsLabel, treeHeading;
    juce::TextButton sketchButton { "Create Sketch" }, boxButton { "Box" }, cylinderButton { "Cylinder" }, extrudeButton { "Extrude" }, cutButton { "Cut Sketch" },
        filletButton { "Fillet" }, revolveButton { "Revolve" }, latheButton { "Virtual Lathe" }, chamferButton { "Chamfer" }, holeButton { "Drill Press" },
        subtractButton { "Subtract" }, unionButton { "Union" }, intersectButton { "Intersect" }, undoButton { "Undo" }, redoButton { "Redo" },
        fitButton { "Fit All" }, resetViewButton { "Reset View" }, viewsButton { "3D Views" },
        selectToolButton { "Select" }, lineButton { "Line" }, rectangleButton { "Rectangle" }, circleButton { "Circle" }, curveButton { "Curve" }, constrainButton { "Constrain" },
        fitSketchButton { "Fit Sketch" }, finishSketchButton { "Finish Sketch" },
        instanceButton { "Instance" }, jointButton { "Joint" }, couplingButton { "Coupling" }, linkButton { "Motion Link" }, ikButton { "IK" },
        bodyModeButton { "Body" }, faceModeButton { "Face" }, edgeModeButton { "Edge" };
    juce::TreeView tree { "Model" };
    std::unique_ptr<juce::TreeViewItem> rootItem;
    juce::Component centre, side;
    Viewport3D modelView { 0 };
    // Presentation mode (cad_ui action "presentation"): the 3D view covers the whole workspace with no menu, tree,
    // properties, toolbars or overlays, for recording. fullScreen also maximises the window holding the workspace.
    bool presentationMode = false, presentationFullScreen = false;
    struct PresentationWindow { bool nativeTitleBar = true, resizable = true; int titleBarHeight = 0; juce::Rectangle<int> bounds; } presentationWindow;
    bool setPresentation(bool on, bool fullScreen, juce::String& error);
    std::unique_ptr<SketchCanvas> sketchCanvas;
    std::unique_ptr<SketchToolPalette> sketchPalette, selectionPalette;
    std::map<juce::String,juce::TreeViewItem*> entityTreeItems;
    juce::Label taskTitle, taskInstruction, messageLabel;
    juce::Viewport taskViewport { "CAD Task" };
    std::unique_ptr<TaskForm> form;
    juce::TextButton acceptButton { "Apply" }, cancelButton { "Cancel" };
    juce::StretchableLayoutManager columns;
    juce::StretchableLayoutResizerBar leftBar { &columns, 1, true }, rightBar { &columns, 3, true };

    Task task = Task::none;
    juce::String booleanKind, sketchPlane, formContext;
    juce::StringArray sketchSelection;
    juce::String selectedId, editingSketchId, sketchEntityId, sketchSecondEntityId, sketchVertexRef, sketchConstraintId, selectedParameter;
    juce::StringArray sketchPicks, sketchVertexRefs;   // geometry as clicked (groups are expanded in sketchSelection); selected vertices
    juce::String profileId, targetId, toolId;
    std::vector<int> filletEdges;
    double filletRadius = 2.0;
    juce::String modelingKind,editingModelingId,modelingPick;
    juce::var loftSessionStart; // Section lists when the current Loft selection session began; Esc restores them.
    juce::var modelingSettings;
    bool modelingPreviewActive=false,modelingSourcesActive=false;
    std::uint64_t modelingRevision=0;
    void addModelingFields();
    void addSurfaceFields();
    void startSurfaceCreation(const juce::String& method);
    bool pickSurfaceCurve(const djehuti::cad::CadPick&,const juce::String& entity={});
    bool surfacePreviewWanted=false;double surfacePreviewDue=0;
    void readSurfaceForm(juce::var&,juce::String&) const;
    bool pickSurface(const djehuti::cad::CadPick&);
    juce::var readModelingForm(juce::String& error) const;
    void pickModeling(const djehuti::cad::CadPick&);
    void editLoftSection(int index,int action);
    void captureLoftSessionStart();
    void finishLoftSelection();
    void previewModeling();
    void clearModelingView();
    void showModelingSources();
    void defaultMillFace(const juce::String& target);
    // Gear tools: a single gear uses Task::modeling ("gear"); a matched pair uses Task::gearPair.
    juce::String editingGearPairId;
    juce::var gearPairSettings;
    bool gearPairPreviewActive=false;
    std::uint64_t gearPairRevision=0;
    void addGearFields();
    void addDinFields();
    void addTSlotFields();
    void addTextFields();
    void readTextForm(juce::var& parameters,juce::String& error) const;
    juce::String gearDerivedText(const juce::var& parameters) const;
    void addGearPairFields();
    juce::var readGearPairForm(juce::String& error) const;
    void previewGearPair();
    void clearGearPairView();
    juce::String replicationKind, editingReplicationId, replicationPick="sources";
    juce::var replicationSettings;
    bool replicationPreviewActive=false, replicationSourcesActive=false;
    std::uint64_t replicationRevision=0;
    void addReplicationFields();
    juce::var readReplicationForm(juce::String& error) const;
    void pickReplication(const djehuti::cad::CadPick&);
    void previewReplication();
    void clearReplicationView();
    void showReplicationSources();
    djehuti::cad::CadHoleParameters holeSettings;
    juce::String editingHoleId;
    bool holeSourceActive = false;
    std::uint64_t holeSelectionRevision = 0;
    void addHoleFields(const djehuti::cad::CadHoleParameters&, const juce::String& target);
    juce::var readHoleForm(juce::String& error) const;
    void chooseHoleFace(const djehuti::cad::CadPick&);
    void showHoleSource();
    void clearHoleSource();
    double chamferDistance = 1.0;
    juce::String editingChamferId, editingFilletId;
    bool chamferPreviewActive = false, chamferSourceActive = false;
    std::uint64_t chamferSelectionRevision = 0;
    juce::var chamferArguments(const juce::String& action) const;
    void previewChamfer();
    void clearChamferPreview(bool keepSource = false);
    void showChamferSource();
    void showFilletSource();
    djehuti::cad::CadRevolveParameters revolveSettings;
    juce::StringArray revolveProfileIds;
    juce::String editingLatheId;
    djehuti::cad::CadRevolveParameters latheSettings;
    juce::StringArray latheSketchIds,latheAxisSketchIds,latheAxisEntityIds;
    juce::var latheContourChoices;
    bool latheViewActive=false,lathePreviewWanted=false;
    std::uint64_t latheViewSerial=0;
    void chooseLatheProfile(const juce::String& sketch,const juce::String& entity = {});
    void pickLatheProfile(const djehuti::cad::CadPick&);
    void updateLatheView();
    void clearLatheView();
    void addLatheFields();
    juce::var readLatheForm(juce::String& error) const;
    void addRevolveFields(const djehuti::cad::CadRevolveParameters&, const juce::String& sketchId);
    djehuti::cad::CadRevolveParameters readRevolveForm() const;
    juce::String revolveFormSketch() const;
    juce::String instanceBodyId, jointParentId, jointChildId, couplingJointA, couplingJointB, shownMechanismSummary;
    std::shared_ptr<djehuti::cad::CadMotionRuntime> motionRuntime;
    djehuti::cad::CadInterferenceReport interferenceReport;   // last displayed inspection (pose shown)
    bool interferenceActive = false, interferenceStale = false;
    djehuti::motion::MotionLink* motionLink = nullptr;
    std::uint64_t shownLinkSerial = 0;
    std::shared_ptr<djehuti::cad::CadSelection> selection;
    std::unique_ptr<djehuti::cad::CadIkTask> ikDraft;
    int ikTargetIndex = 0;
    bool ikDirty = false, ikDragEnabled = false, ikMarkersShown = false, ikFormStale = false;   // stale: the form still shows another task or target
    juce::String ikDragPlane = "XY";
    bool ikSolvePending = false;   // a Solve or drag request awaits its outcome message
    std::uint64_t ikDocument = 0;   // document instance the draft belongs to; New/Open discards it
    int activeRole = 0;
    juce::String commandMessage, validationMessage;
    int commandSeverity = 0, validationSeverity = 0;
    bool pendingKeepValues = true, updatingTree = false;
    double boxSize[3] { 20.0, 20.0, 10.0 }, cylinderSize[2] { 5.0, 20.0 }, extrudeDistance = 10.0, cutDepth = 10.0;
    std::uint64_t shownRevision = 0, shownDocument = 0, frameSerial = 0;
    int idleFrameTicks = 0;
    bool fastFrames = true;
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::Component::SafePointer<juce::DialogWindow> materialsManager;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CadWorkspacePanel)
};
