#include "CadExportDialog.h"
#include "CadDocument.h"

#include <atomic>

namespace
{
using namespace djehuti::cad;

const juce::Colour kBackground(0xff171b20), kText(0xffd7dde3), kDim(0xff8b97a3), kError(0xffff8a80), kGood(0xff8fd19e);

// Runs the writer on a worker thread from the plan's private geometry copies; never touches the document.
class ExportJob final : public juce::Thread
{
public:
    ExportJob(CadExportPlan planIn, std::function<void()> doneIn) : juce::Thread("CAD export"), plan(std::move(planIn)), done(std::move(doneIn)) {}
    ~ExportJob() override { cancel = true; stopThread(60000); }
    void run() override
    {
        result = CadCommandService::runExport(plan, [this](double fraction, const juce::String& text)
        {
            progress = fraction;
            { const juce::ScopedLock lock(stageLock); stage = text; }
            return !cancel.load() && !threadShouldExit();
        });
        juce::MessageManager::callAsync(done);
    }
    juce::String currentStage() const { const juce::ScopedLock lock(stageLock); return stage; }

    CadExportPlan plan;
    CadExportResult result;
    std::atomic<bool> cancel { false };
    std::atomic<double> progress { 0.0 };
private:
    std::function<void()> done;
    juce::CriticalSection stageLock;
    juce::String stage;
};

class ExportDialog final : public juce::Component, private juce::Timer
{
public:
    ExportDialog(std::shared_ptr<CadCommandService> serviceIn, const juce::StringArray& preselected) : service(std::move(serviceIn))
    {
        for (auto* l : { &formatLabel, &partsLabel, &unitsLabel, &placementLabel, &qualityLabel, &outputLabel, &fileUnitsLabel, &assetLabel }) { l->setColour(juce::Label::textColourId, kDim); addAndMakeVisible(*l); }
        for (auto* l : { &summary, &placementNote, &formatNote, &assetNote, &status }) { l->setColour(juce::Label::textColourId, kText); l->setJustificationType(juce::Justification::topLeft); addAndMakeVisible(*l); }
        placementNote.setText("Reference configuration: authored body and instance placements. Simulation and IK poses are not exported.", juce::dontSendNotification);

        format.addItem("3MF - preferred for 3-D printing", 1);
        format.addItem("Binary STL - one file per part", 2);
        format.addItem("STEP AP214 - exact solids for CAD exchange", 3);
        format.addItem("glTF 2.0 Binary (GLB) - game engines, one file", 4);
        format.addItem("glTF 2.0 (.gltf) - game engines, readable JSON", 5);
        format.addItem("Wavefront OBJ + MTL - Blender and polygon modeling", 6);
        format.addItem("Binary PLY - polygon mesh with normals", 7);
        format.setSelectedId(1, juce::dontSendNotification);
        format.onChange = [this] { formatChanged(); };
        addAndMakeVisible(format);

        quality.addItem("Standard - surface 0.05 mm, angle 15 deg", 1);
        quality.addItem("Fine - surface 0.01 mm, angle 5 deg", 2);
        quality.addItem("Custom", 3);
        quality.addItem("Low - surface 0.2 mm, angle 28 deg (draft)", 4);
        quality.addItem("High detail - surface 0.005 mm, angle 3 deg (rendering, normal-map baking)", 5);
        quality.addItem("Game resolution - low polygon, 4% of feature size, angle 25 deg", 6);
        quality.setSelectedId(1, juce::dontSendNotification);
        unitsBox.addItem("Millimetres (mm)", 1); unitsBox.addItem("Centimetres (cm)", 2); unitsBox.addItem("Metres (m)", 3); unitsBox.addItem("Inches (in)", 4);
        unitsBox.setSelectedId(1, juce::dontSendNotification); unitsBox.onChange = [this] { refreshSummary(); };
        upBox.addItem("Z up (CAD, 3-D printing)", 1); upBox.addItem("Y up (Blender OBJ default, game engines)", 2);
        upBox.setSelectedId(1, juce::dontSendNotification); upBox.onChange = [this] { refreshSummary(); };
        addAndMakeVisible(unitsBox); addAndMakeVisible(upBox);
        quality.onChange = [this] { qualityChanged(); };
        addAndMakeVisible(quality);
        relativeToggle.setColour(juce::ToggleButton::textColourId, kText); relativeToggle.setTooltip("Custom only: read the surface tolerance as a fraction of each feature's own size instead of millimetres, so a small and a large part get proportionate meshes.");
        relativeToggle.onClick = [this] { qualityChanged(); }; addAndMakeVisible(relativeToggle);
        countButton.setTooltip("Mesh the chosen parts at this quality without writing a file, and report the triangle count and accuracy."); countButton.onClick = [this] { countTriangles(); }; addAndMakeVisible(countButton);
        countLabel.setColour(juce::Label::textColourId, kDim); addAndMakeVisible(countLabel);
        for (auto* e : { &chordal, &angular }) { e->setInputRestrictions(8, "0123456789."); e->onTextChange = [this] { refreshSummary(); }; addAndMakeVisible(*e); }
        // Bambu Studio / OrcaSlicer filament metadata (3MF only). Slot numbers are the user's; nothing is guessed.
        bambuToggle.setToggleState(true, juce::dontSendNotification);
        bambuToggle.setColour(juce::ToggleButton::textColourId, kText);
        bambuToggle.onClick = [this] { formatChanged(); };
        filamentMap.setMultiLine(false); filamentMap.setTextToShowWhenEmpty("e.g. PETG - Standard = 1; TPU 95A = 2 external", kDim);
        filamentMap.setTooltip("Material = filament number in your slicer project (1, 2, ...). Add \"external\" if that filament is an external spool. Unlisted materials keep the slicer's default filament.");
        filamentMap.onTextChange = [this] { refreshSummary(); };
        prefillFilamentMap();
        for (juce::Component* c : { (juce::Component*) &bambuToggle, (juce::Component*) &filamentMap, (juce::Component*) &filamentLabel }) addAndMakeVisible(*c);
        filamentLabel.setColour(juce::Label::textColourId, kDim);
        chordalUnit.setText("mm surface (chordal)", juce::dontSendNotification); angularUnit.setText("deg between facets", juce::dontSendNotification);
        for (auto* l : { &chordalUnit, &angularUnit }) { l->setColour(juce::Label::textColourId, kDim); addAndMakeVisible(*l); }

        // Exportable parts: the visible modeled assembly (bodies, or the instances of instanced bodies).
        CadExportPlan preview; juce::String error;
        CadExportSettings all; all.format = CadExportFormat::step;
        if (service->planExport(all, preview, error))
            for (const auto& part : preview.parts)
            {
                auto* toggle = partToggles.add(new juce::ToggleButton(part.name + (part.instance ? "  (instance)" : "") + "   "
                                                                     + juce::String(part.max[0] - part.min[0], 1) + " x " + juce::String(part.max[1] - part.min[1], 1) + " x " + juce::String(part.max[2] - part.min[2], 1) + " mm"));
                toggle->setComponentID(part.id);
                toggle->setColour(juce::ToggleButton::textColourId, kText);
                toggle->setToggleState(preselected.isEmpty() || preselected.contains(part.id), juce::dontSendNotification);
                toggle->onClick = [this] { refreshSummary(); };
                partsContent.addAndMakeVisible(toggle);
            }
        else status.setText(error, juce::dontSendNotification);
        // A preselected hidden or otherwise non-listed id still exports if asked for explicitly.
        for (const auto& id : preselected) { bool listed = false; for (auto* t : partToggles) listed = listed || t->getComponentID() == id; if (!listed) extraIds.add(id); }
        partsView.setViewedComponent(&partsContent, false);
        partsView.setScrollBarsShown(true, false);
        addAndMakeVisible(partsView);
        for (auto* b : { &allButton, &noneButton }) addAndMakeVisible(*b);
        allButton.onClick = [this] { for (auto* t : partToggles) t->setToggleState(true, juce::dontSendNotification); refreshSummary(); };
        noneButton.onClick = [this] { for (auto* t : partToggles) t->setToggleState(false, juce::dontSendNotification); refreshSummary(); };

        const auto file = service->document().file();
        const auto folder = file.existsAsFile() ? file.getParentDirectory() : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        path.setText(folder.getChildFile(file.existsAsFile() ? file.getFileNameWithoutExtension() : juce::String("model")).withFileExtension(".3mf").getFullPathName(), juce::dontSendNotification);
        addAndMakeVisible(path);
        // Djehuti Engine asset id for glTF/GLB (Bridge protocol section 5): shows the id linked to the chosen scope; a
        // pasted asset id or Bridge result JSON is linked on export, and clearing the field removes the link.
        assetId.setTextToShowWhenEmpty("none yet - the Engine assigns one on first import", kDim);
        assetId.onTextChange = [this] { updateAssetNote(); };
        addAndMakeVisible(assetId);
        chooseButton.onClick = [this] { choose(false); };
        exportButton.onClick = [this] { startExport(); };
        closeButton.onClick = [this] { if (job != nullptr) { job->cancel = true; status.setText("Cancelling...", juce::dontSendNotification); } else close(); };
        for (auto* b : { &chooseButton, &exportButton, &closeButton }) addAndMakeVisible(*b);
        addAndMakeVisible(bar);
        bar.setVisible(false);
        qualityChanged();
        formatChanged();
        setSize(620, 774);
    }

    ~ExportDialog() override { stopTimer(); job.reset(); }

    void paint(juce::Graphics& g) override { g.fillAll(kBackground); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16);
        const auto row = [&](juce::Label& label, int height) { auto r = area.removeFromTop(height); label.setBounds(r.removeFromLeft(110)); area.removeFromTop(8); return r; };
        format.setBounds(row(formatLabel, 26));
        formatNote.setBounds(area.removeFromTop(34).withTrimmedLeft(110)); area.removeFromTop(4);
        auto parts = row(partsLabel, 150);
        auto buttons = parts.removeFromBottom(26); parts.removeFromBottom(4);
        allButton.setBounds(buttons.removeFromLeft(70)); buttons.removeFromLeft(6); noneButton.setBounds(buttons.removeFromLeft(70));
        partsView.setBounds(parts);
        int y = 0; for (auto* t : partToggles) { t->setBounds(0, y, parts.getWidth() - 14, 24); y += 24; }
        partsContent.setSize(parts.getWidth() - 14, juce::jmax(y, 1));
        summary.setBounds(row(unitsLabel, 36));
        placementNote.setBounds(row(placementLabel, 36));
        auto fileUnits = row(fileUnitsLabel, 26); unitsBox.setBounds(fileUnits.removeFromLeft(190)); fileUnits.removeFromLeft(8); upBox.setBounds(fileUnits);
        auto q = row(qualityLabel, 26); quality.setBounds(q);
        auto tolerances = area.removeFromTop(26).withTrimmedLeft(110); area.removeFromTop(8);
        chordal.setBounds(tolerances.removeFromLeft(60)); chordalUnit.setBounds(tolerances.removeFromLeft(150));
        angular.setBounds(tolerances.removeFromLeft(60)); angularUnit.setBounds(tolerances);
        auto counting = area.removeFromTop(26).withTrimmedLeft(110); area.removeFromTop(4);
        relativeToggle.setBounds(counting.removeFromLeft(90)); countButton.setBounds(counting.removeFromLeft(110)); counting.removeFromLeft(8); countLabel.setBounds(counting);
        if (currentFormat() == CadExportFormat::threeMF)
        {
            auto bambu = area.removeFromTop(24).withTrimmedLeft(110); area.removeFromTop(4);
            bambuToggle.setBounds(bambu);
            filamentMap.setBounds(row(filamentLabel, 26));
        }
        if (isGltf(currentFormat()))
        {
            assetId.setBounds(row(assetLabel, 26));
            assetNote.setBounds(area.removeFromTop(30).withTrimmedLeft(110)); area.removeFromTop(4);
        }
        auto out = row(outputLabel, 26);
        chooseButton.setBounds(out.removeFromRight(90)); out.removeFromRight(6); path.setBounds(out);
        auto bottom = area.removeFromBottom(30);
        closeButton.setBounds(bottom.removeFromRight(100)); bottom.removeFromRight(8); exportButton.setBounds(bottom.removeFromRight(100));
        area.removeFromBottom(8);
        bar.setBounds(area.removeFromBottom(18));
        area.removeFromBottom(6);
        status.setBounds(area);
    }

private:
    CadExportFormat currentFormat() const
    {
        switch (format.getSelectedId())
        {
            case 2: return CadExportFormat::stl;
            case 3: return CadExportFormat::step;
            case 4: return CadExportFormat::glb;
            case 5: return CadExportFormat::gltf;
            case 6: return CadExportFormat::obj;
            case 7: return CadExportFormat::ply;
            default: return CadExportFormat::threeMF;
        }
    }

    static double number(const juce::TextEditor& editor)
    {
        const auto text = editor.getText().trim();
        return text.isEmpty() || text.containsAnyOf("eE") || text.indexOfChar('.') != text.lastIndexOfChar('.') ? std::nan("") : text.getDoubleValue();
    }

    CadExportSettings settings() const
    {
        CadExportSettings s;
        s.format = currentFormat();
        bool everything = extraIds.isEmpty();
        for (auto* t : partToggles) { if (t->getToggleState()) s.partIds.add(t->getComponentID()); else everything = false; }
        s.partIds.addArray(extraIds);
        if (everything) s.partIds.clear();   // the whole visible model
        juce::String ignored;
        exporting::qualityPreset(qualityKey(), s.quality, ignored);
        s.units = unitsBox.getSelectedId() == 2 ? CadExportUnit::centimetre : unitsBox.getSelectedId() == 3 ? CadExportUnit::metre : unitsBox.getSelectedId() == 4 ? CadExportUnit::inch : CadExportUnit::millimetre;
        s.yUp = upBox.getSelectedId() == 2;
        s.bambuCompatibility = bambuToggle.getToggleState();
        filamentError = {};
        if (s.format == CadExportFormat::threeMF && s.bambuCompatibility && !exporting::parseFilamentMap(filamentMap.getText(), s.filamentMap, filamentError)) s.filamentMap.clear();
        if (quality.getSelectedId() == 3) { s.quality.chordalMm = number(chordal); s.quality.angularDeg = number(angular); s.quality.relative = relativeToggle.getToggleState(); }
        return s;
    }

    // The hint names the materials this model actually uses; no slot is ever filled in for the user.
    void prefillFilamentMap()
    {
        CadExportPlan preview; juce::String ignored; CadExportSettings all; all.format = CadExportFormat::step;
        juce::StringArray names;
        if (service->planExport(all, preview, ignored)) for (const auto& part : preview.parts) if (part.materialName.isNotEmpty()) names.addIfNotAlreadyThere(part.materialName);
        if (!names.isEmpty()) filamentMap.setTextToShowWhenEmpty(names.joinIntoString(" = ?;  ") + " = ?   (slot number in your slicer project)", kDim);
    }

    juce::String qualityKey() const { return quality.getSelectedId() == 2 ? "fine" : quality.getSelectedId() == 3 ? "custom" : quality.getSelectedId() == 4 ? "low" : quality.getSelectedId() == 5 ? "detail" : quality.getSelectedId() == 6 ? "game" : "standard"; }

    void formatChanged()
    {
        const auto f = currentFormat();
        const bool mesh = f != CadExportFormat::step;
        // Fixed by the format: glTF is metres and Y up, 3MF and STEP are Z up.
        const bool gltf = f == CadExportFormat::glb || f == CadExportFormat::gltf;
        if (gltf) { unitsBox.setSelectedId(3, juce::dontSendNotification); upBox.setSelectedId(2, juce::dontSendNotification); }
        else if (f == CadExportFormat::threeMF || f == CadExportFormat::step) upBox.setSelectedId(1, juce::dontSendNotification);
        updateFileControls();
        for (juce::Component* c : { (juce::Component*) &assetLabel, (juce::Component*) &assetId, (juce::Component*) &assetNote }) c->setVisible(gltf);
        for (juce::Component* c : { (juce::Component*) &quality, (juce::Component*) &qualityLabel, (juce::Component*) &chordal, (juce::Component*) &angular, (juce::Component*) &chordalUnit, (juce::Component*) &angularUnit, (juce::Component*) &relativeToggle, (juce::Component*) &countButton, (juce::Component*) &countLabel }) c->setVisible(mesh);
        const bool threeMF = f == CadExportFormat::threeMF;
        for (juce::Component* c : { (juce::Component*) &bambuToggle, (juce::Component*) &filamentLabel }) c->setVisible(threeMF);
        filamentMap.setVisible(threeMF && bambuToggle.getToggleState());
        formatNote.setText(f == CadExportFormat::threeMF ? "Millimetre units; one named object per part, placed by its build transform. Slicer settings stay in the slicer."
                           : f == CadExportFormat::stl ? "Binary STL has no units: coordinates are millimetres. Several parts give one file per part (<name>-<part>.stl); use 3MF to keep an assembly in one file."
                           : f == CadExportFormat::glb ? "glTF 2.0 Binary: metres and Y up (the glTF rules), indexed triangles, normals, named nodes, assembly hierarchy, joint pivots and document material names."
                           : f == CadExportFormat::gltf ? "glTF 2.0 as one readable .gltf file with the mesh buffer embedded: metres and Y up, named nodes, assembly hierarchy and material names."
                           : f == CadExportFormat::obj ? "Wavefront OBJ plus a .mtl file: one named object per part with placement applied, normals, material names. No hierarchy. Choose Y up for the default Blender import."
                           : f == CadExportFormat::ply ? "Binary PLY with vertex normals. PLY has no objects, names or hierarchy: all parts are merged into one mesh."
                           : "Exact B-rep solids in millimetres with part names and placements. Feature history, scripts, constraints and simulation are not transferred.", juce::dontSendNotification);
        const auto current = juce::File::isAbsolutePath(path.getText().trim()) ? juce::File(path.getText().trim()) : juce::File();
        if (current != juce::File()) path.setText(current.withFileExtension(exporting::extension(f)).getFullPathName(), juce::dontSendNotification);
        resized();
        refreshSummary();
    }

    // Units are fixed for glTF (metres); the up axis is a choice only for STL, OBJ and PLY.
    void updateFileControls()
    {
        const auto f = currentFormat();
        unitsBox.setEnabled(f != CadExportFormat::glb && f != CadExportFormat::gltf);
        upBox.setEnabled(f == CadExportFormat::stl || f == CadExportFormat::obj || f == CadExportFormat::ply);
    }

    void qualityChanged()
    {
        const bool custom = quality.getSelectedId() == 3;
        if (!custom)
        {
            CadMeshQuality q; juce::String ignored;
            exporting::qualityPreset(qualityKey(), q, ignored);
            chordal.setText(juce::String(q.chordalMm), juce::dontSendNotification); angular.setText(juce::String(q.angularDeg), juce::dontSendNotification);
            relativeToggle.setToggleState(q.relative, juce::dontSendNotification);
        }
        chordal.setEnabled(custom); angular.setEnabled(custom); relativeToggle.setEnabled(custom);
        chordalUnit.setText(relativeToggle.getToggleState() ? "of feature size (chordal)" : "mm surface (chordal)", juce::dontSendNotification);
        countLabel.setText({}, juce::dontSendNotification);   // the counts belong to the settings they were measured at
        refreshSummary();
    }

    void refreshSummary()
    {
        if (job != nullptr) return;
        CadExportPlan preview; juce::String error;
        auto s = settings();
        int checked = extraIds.size();
        for (auto* t : partToggles) if (t->getToggleState()) ++checked;
        if (checked == 0) { summary.setText("No parts checked.", juce::dontSendNotification); exportButton.setEnabled(false); return; }
        if (filamentError.isNotEmpty()) { summary.setText({}, juce::dontSendNotification); status.setText(filamentError, juce::dontSendNotification); status.setColour(juce::Label::textColourId, kError); exportButton.setEnabled(false); return; }
        if (!service->planExport(s, preview, error)) { summary.setText({}, juce::dontSendNotification); status.setText(error, juce::dontSendNotification); status.setColour(juce::Label::textColourId, kError); exportButton.setEnabled(false); return; }
        summary.setText("Sizes in mm; file units " + exporting::unitName(exporting::effectiveUnits(s)) + ", " + (exporting::effectiveYUp(s) ? "Y up. " : "Z up. ") + preview.scope + ", overall " + juce::String(preview.max[0] - preview.min[0], 2) + " x " + juce::String(preview.max[1] - preview.min[1], 2)
                        + " x " + juce::String(preview.max[2] - preview.min[2], 2) + " mm (X x Y x Z).", juce::dontSendNotification);
        status.setText({}, juce::dontSendNotification);
        exportButton.setEnabled(true);
        // A different scope (parts or format) shows that scope's own linked id; edits within one scope are kept.
        const auto scope = isGltf(s.format) ? preview.djehutiAssetScope : juce::String();
        if (scope != assetScope) { assetScope = scope; assetId.setText(preview.djehutiAssetId, juce::dontSendNotification); }
        updateAssetNote();
    }

    static bool isGltf(CadExportFormat f) { return f == CadExportFormat::glb || f == CadExportFormat::gltf; }

    juce::String linkedAssetId() const { return assetScope.isEmpty() ? juce::String() : service->document().engineAssetLinksData().find(assetScope); }

    void updateAssetNote()
    {
        if (assetScope.isEmpty()) { assetNote.setText({}, juce::dontSendNotification); return; }
        const auto text = assetId.getText().trim();
        juce::String error;
        const auto id = text.isEmpty() ? juce::String() : engineasset::parseIdOrBridgeResult(text, error);
        const auto linked = linkedAssetId();
        assetNote.setColour(juce::Label::textColourId, error.isNotEmpty() ? kError : kDim);
        assetNote.setText(error.isNotEmpty() ? error
                          : id.isEmpty() ? (linked.isEmpty() ? "No Engine asset id: the first Bridge import creates the asset. Paste the assetId from Imports/.results/<file>.json here."
                                                             : "Clearing removes the stored link; the Engine will then create a new asset.")
                          : id == linked ? "Written to asset.extras.djehuti_asset_id: a re-send updates the same Engine asset."
                                         : "Linked to this export scope on export and written to asset.extras.djehuti_asset_id.",
                          juce::dontSendNotification);
    }

    static juce::String describe(const CadMeshReport& report)
    {
        const auto& level = report.levels.front(); double worst = 0.0;
        for (const auto& part : level.parts) worst = std::max(worst, part.volumeErrorPercent);
        return juce::String(level.triangles) + " triangles, " + juce::String(worst, 2) + "% volume error";
    }

public:
    // Chooses a quality, measures it now (no worker thread) and returns the dialog as an image.
    juce::Image render(const juce::String& qualityKey)
    {
        const int id = qualityKey == "fine" ? 2 : qualityKey == "low" ? 4 : qualityKey == "detail" ? 5 : qualityKey == "game" ? 6 : 1;
        quality.setSelectedId(id, juce::dontSendNotification); qualityChanged();
        auto s = settings(); CadExportPlan plan; juce::String error;
        if (!service->planExport(s, plan, error)) return {};
        const auto report = exporting::measureMesh(plan, { s.quality });
        if (!report.ok) return {};
        countLabel.setText(describe(report), juce::dontSendNotification);
        resized();
        juce::Image image(juce::Image::RGB, getWidth(), getHeight(), true);
        juce::Graphics g(image); g.fillAll(kBackground); paintEntireComponent(g, false);
        return image;
    }

private:
    // Meshes the checked parts at the chosen quality on a worker thread (plans on this thread, from copies of the geometry) and reports the sizes.
    void countTriangles()
    {
        if (job != nullptr || counting) return;
        auto s = settings(); juce::String error; CadExportPlan plan;
        if (!exporting::validateQuality(s.quality, error) || !service->planExport(s, plan, error)) { countLabel.setText(error, juce::dontSendNotification); return; }
        counting = true; countButton.setEnabled(false); countLabel.setText("Meshing...", juce::dontSendNotification);
        auto shared = std::make_shared<CadExportPlan>(std::move(plan)); const auto quality = s.quality;
        juce::Thread::launch([safe = juce::Component::SafePointer<ExportDialog>(this), shared, quality]
        {
            const auto report = exporting::measureMesh(*shared, { quality });
            juce::MessageManager::callAsync([safe, report]
            {
                if (safe == nullptr) return;
                safe->counting = false; safe->countButton.setEnabled(true);
                if (!report.ok) { safe->countLabel.setText(report.error, juce::dontSendNotification); return; }
                safe->countLabel.setText(describe(report), juce::dontSendNotification);
            });
        });
    }

    void choose(bool thenExport)
    {
        const auto f = currentFormat();
        const auto current = juce::File::isAbsolutePath(path.getText().trim()) ? juce::File(path.getText().trim()) : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("model");
        chooser = std::make_unique<juce::FileChooser>("Export " + exporting::formatName(f), current.withFileExtension(exporting::extension(f)), "*" + exporting::extension(f));
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,   // replacing is confirmed in startExport
                             [safe = juce::Component::SafePointer<ExportDialog>(this), thenExport](const juce::FileChooser& c)
                             {
                                 if (safe == nullptr || c.getResult() == juce::File()) return;
                                 safe->path.setText(c.getResult().getFullPathName(), juce::dontSendNotification);
                                 if (thenExport) safe->startExport();
                             });
    }

    void startExport()
    {
        if (job != nullptr) return;
        const auto text = path.getText().trim();
        if (!juce::File::isAbsolutePath(text)) { choose(true); return; }
        auto s = settings();
        s.output = juce::File(text);
        s.overwrite = true;   // existing destinations are listed and confirmed below
        CadExportPlan plan; juce::String error;
        if (isGltf(s.format) && assetScope.isNotEmpty())
        {
            // Store the id shown (or its removal) as the scope's link first, so the file and the document agree.
            const auto shown = assetId.getText().trim();
            const auto id = shown.isEmpty() ? juce::String() : engineasset::parseIdOrBridgeResult(shown, error);
            if (shown.isNotEmpty() && id.isEmpty()) { showStatus(error, kError); return; }
            if (!service->document().setEngineAssetLink(assetScope, id, error)) { showStatus(error, kError); return; }
            assetId.setText(id, juce::dontSendNotification);
        }
        if (!service->planExport(s, plan, error)) { showStatus(error, kError); return; }
        juce::StringArray existing;
        for (const auto& file : plan.outputs) if (file.exists()) existing.add(file.getFullPathName());
        if (!existing.isEmpty())
        {
            auto shared = std::make_shared<CadExportPlan>(std::move(plan));
            juce::AlertWindow::showOkCancelBox(juce::AlertWindow::QuestionIcon, "Replace existing files?",
                                               "These files already exist and will be replaced only after the new export completes:\n" + existing.joinIntoString("\n"),
                                               "Replace", "Cancel", this,
                                               juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<ExportDialog>(this), shared](int choice)
                                               {
                                                   if (safe != nullptr && choice == 1) safe->run(std::move(*shared));
                                               }));
            return;
        }
        run(std::move(plan));
    }

    void run(CadExportPlan plan)
    {
        if (job != nullptr) return;
        setRunning(true);
        job = std::make_unique<ExportJob>(std::move(plan), [safe = juce::Component::SafePointer<ExportDialog>(this)] { if (safe != nullptr) safe->finished(); });
        job->startThread();
        startTimerHz(10);
    }

    void finished()
    {
        stopTimer();
        const auto result = job->result;
        job.reset();
        setRunning(false);
        if (result.ok)
        {
            auto text = "Saved " + juce::String(result.files.size()) + (result.files.size() == 1 ? " file:\n" : " files:\n") + result.files.joinIntoString("\n");
            if (!result.warnings.isEmpty()) text += "\nWarnings:\n" + result.warnings.joinIntoString("\n");
            showStatus(text, result.warnings.isEmpty() ? kGood : kText);
        }
        else showStatus(result.error, result.cancelled ? kText : kError);
    }

    void timerCallback() override
    {
        if (job == nullptr) return;
        progressValue = job->progress.load();
        if (!job->cancel) status.setText(job->currentStage(), juce::dontSendNotification);
    }

    void setRunning(bool running)
    {
        for (juce::Component* c : { (juce::Component*) &bambuToggle, (juce::Component*) &filamentMap, (juce::Component*) &format, (juce::Component*) &quality, (juce::Component*) &unitsBox, (juce::Component*) &upBox, (juce::Component*) &chordal, (juce::Component*) &angular, (juce::Component*) &path,
                                    (juce::Component*) &chooseButton, (juce::Component*) &assetId, (juce::Component*) &exportButton, (juce::Component*) &partsView, (juce::Component*) &allButton, (juce::Component*) &noneButton })
            c->setEnabled(!running);
        if (!running) { qualityChanged(); updateFileControls(); }
        closeButton.setButtonText(running ? "Cancel" : "Close");
        progressValue = 0.0;
        bar.setVisible(running);
        if (running) showStatus("Preparing...", kText);
    }

    void showStatus(const juce::String& text, juce::Colour colour) { status.setText(text, juce::dontSendNotification); status.setColour(juce::Label::textColourId, colour); }

    void close() { if (auto* window = findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState(0); }   // deletes the window

    std::shared_ptr<CadCommandService> service;
    juce::Label formatLabel { {}, "Format" }, partsLabel { {}, "Parts" }, unitsLabel { {}, "Units and size" }, placementLabel { {}, "Placement" },
                qualityLabel { {}, "Mesh quality" }, fileUnitsLabel { {}, "Units / axes" }, outputLabel { {}, "Output" }, assetLabel { {}, "Engine asset" }, summary, placementNote, formatNote, assetNote, status, chordalUnit, angularUnit;
    juce::ComboBox format, quality, unitsBox, upBox;
    juce::TextEditor chordal, angular, path, filamentMap, assetId;
    juce::ToggleButton relativeToggle { "Relative" };
    juce::TextButton countButton { "Count triangles" };
    juce::Label countLabel;
    bool counting = false;
    juce::ToggleButton bambuToggle { "Bambu Studio / OrcaSlicer compatibility (filament numbers per object)" };
    juce::Label filamentLabel { {}, "Filaments" };
    mutable juce::String filamentError;
    juce::String assetScope;   // export scope the asset field shows; empty when the format is not glTF
    juce::OwnedArray<juce::ToggleButton> partToggles;
    juce::StringArray extraIds;
    juce::Component partsContent;
    juce::Viewport partsView;
    juce::TextButton allButton { "All" }, noneButton { "None" }, chooseButton { "Choose..." }, exportButton { "Export" }, closeButton { "Close" };
    double progressValue = 0.0;
    juce::ProgressBar bar { progressValue };
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<ExportJob> job;
};
}

void showCadExportDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::StringArray& preselected)
{
    if (service == nullptr) return;
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new ExportDialog(std::move(service), preselected));
    options.dialogTitle = "Export";
    options.dialogBackgroundColour = kBackground;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

bool renderCadExportDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::String& qualityKey, const juce::File& png)
{
    if (service == nullptr) return false;
    ExportDialog dialog(std::move(service), {});
    const auto image = dialog.render(qualityKey);
    if (!image.isValid()) return false;
    png.deleteFile(); juce::FileOutputStream out(png);
    return out.openedOk() && juce::PNGImageFormat().writeImageToStream(image, out);
}
