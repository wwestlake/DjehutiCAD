#include "CadLayoutDialog.h"
#include "CadDocument.h"
#include "CadExport.h"
#include "CadManufacturing.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

namespace
{
using namespace djehuti::cad;

const juce::Colour kBackground(0xff171b20), kPanel(0xff1f252c), kText(0xffd7dde3), kDim(0xff8b97a3), kError(0xffff8a80), kGood(0xff8fd19e), kSelected(0xffffd34d);
constexpr juce::uint32 kDefaultPartColour = 0xff2e9ec7;   // the viewport's default body colour

void closeDialogOf(juce::Component* c) { if (auto* window = c->findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState(0); }

//==============================================================================
class ColourDialog final : public juce::Component, private juce::ChangeListener
{
public:
    ColourDialog(std::optional<juce::uint32> current, const juce::String& clearLabel, std::function<void(std::optional<juce::uint32>)> doneIn) : done(std::move(doneIn)), clearButton(clearLabel)
    {
        const juce::Colour start(current.value_or(kDefaultPartColour));
        selector.setCurrentColour(start, juce::dontSendNotification);
        selector.addChangeListener(this);
        addAndMakeVisible(selector);
        hex.setText(mfg::colourToHex(start.getARGB()), juce::dontSendNotification);
        hex.setInputRestrictions(24);
        hex.setTextToShowWhenEmpty("#RRGGBB or a colour name", kDim);
        hex.onReturnKey = [this] { fromText(); };
        hex.onFocusLost = [this] { fromText(); };
        addAndMakeVisible(hex);
        const char* names[] = { "Black", "White", "Grey", "Red", "Orange", "Yellow", "Green", "Blue", "Purple", "Pink", "Brown", "Metallic blue", "Silver", "Natural", "Signal red" };
        named.addItem("Named colour...", 1000);
        for (int i = 0; i < (int) std::size(names); ++i) named.addItem(names[i], i + 1);
        named.setSelectedId(1000, juce::dontSendNotification);
        named.onChange = [this]
        {
            juce::uint32 argb = 0;
            if (named.getSelectedId() != 1000 && mfg::colourFromText(named.getText(), argb)) setColour(argb);
        };
        addAndMakeVisible(named);
        message.setColour(juce::Label::textColourId, kError);
        addAndMakeVisible(message);
        applyButton.onClick = [this] { if (fromText()) { const auto argb = selector.getCurrentColour().getARGB(); auto cb = done; closeDialogOf(this); if (cb) cb(argb | 0xff000000u); } };
        clearButton.onClick = [this] { auto cb = done; closeDialogOf(this); if (cb) cb(std::nullopt); };
        cancelButton.onClick = [this] { closeDialogOf(this); };
        for (auto* b : { &applyButton, &clearButton, &cancelButton }) addAndMakeVisible(*b);
        setSize(360, 470);
    }

    void paint(juce::Graphics& g) override { g.fillAll(kBackground); }
    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        selector.setBounds(area.removeFromTop(290)); area.removeFromTop(8);
        auto row = area.removeFromTop(26); hex.setBounds(row.removeFromLeft(130)); row.removeFromLeft(8); named.setBounds(row); area.removeFromTop(6);
        message.setBounds(area.removeFromTop(22)); area.removeFromTop(6);
        auto buttons = area.removeFromTop(28);
        applyButton.setBounds(buttons.removeFromLeft(80)); buttons.removeFromLeft(8); clearButton.setBounds(buttons.removeFromLeft(130)); buttons.removeFromLeft(8); cancelButton.setBounds(buttons.removeFromLeft(80));
    }

private:
    void setColour(juce::uint32 argb)
    {
        selector.setCurrentColour(juce::Colour(argb | 0xff000000u), juce::dontSendNotification);
        hex.setText(mfg::colourToHex(argb), juce::dontSendNotification); message.setText({}, juce::dontSendNotification);
    }
    bool fromText()
    {
        juce::uint32 argb = 0;
        if (!mfg::colourFromText(hex.getText(), argb)) { message.setText("Not a colour: use #RRGGBB, #RGB or a colour name.", juce::dontSendNotification); return false; }
        setColour(argb); return true;
    }
    void changeListenerCallback(juce::ChangeBroadcaster*) override { hex.setText(mfg::colourToHex(selector.getCurrentColour().getARGB()), juce::dontSendNotification); message.setText({}, juce::dontSendNotification); }

    std::function<void(std::optional<juce::uint32>)> done;
    juce::ColourSelector selector { juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace, 4, 4 };
    juce::TextEditor hex;
    juce::ComboBox named;
    juce::Label message;
    juce::TextButton applyButton { "Apply" }, clearButton, cancelButton { "Cancel" };
};

//==============================================================================
class LayoutDialog final : public juce::Component, private juce::ListBoxModel
{
public:
    LayoutDialog(std::shared_ptr<CadCommandService> serviceIn, std::function<void()> changed) : service(std::move(serviceIn)), onChanged(std::move(changed)), catalog(mfg::PrinterCatalog::defaultUserFile())
    {
        for (auto* l : { &printerLabel, &spacingLabel, &snapLabel, &filamentLabel, &partLabel, &itemLabel }) { l->setColour(juce::Label::textColourId, kDim); addAndMakeVisible(*l); }
        for (auto* l : { &status, &printerNote }) { l->setColour(juce::Label::textColourId, kText); l->setJustificationType(juce::Justification::topLeft); addAndMakeVisible(*l); }
        for (const auto& p : catalog.all()) printerBox.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : "  (custom)"), (int) (&p - catalog.all().data()) + 1);
        printerBox.onChange = [this] { printerChosen(); };
        addAndMakeVisible(printerBox);
        profileButton.onClick = [this] { editProfile(); };
        updateButton.onClick = [this] { updateFromCad(); };
        for (auto* e : { &spacing, &snap }) { e->setInputRestrictions(6, "0123456789."); addAndMakeVisible(*e); }
        spacing.onReturnKey = [this] { settingsEdited(); }; spacing.onFocusLost = [this] { settingsEdited(); };
        snap.onReturnKey = [this] { settingsEdited(); }; snap.onFocusLost = [this] { settingsEdited(); };
        snapToggle.setToggleState(true, juce::dontSendNotification); snapToggle.setColour(juce::ToggleButton::textColourId, kText);
        for (auto* b : { &profileButton, &updateButton, &addPlateButton, &removePlateButton, &duplicatePlateButton, &renamePlateButton, &moveButton, &arrangeButton, &arrangeNewButton, &alignButton, &distributeButton, &gridButton, &snapNowButton,
                         &exportButton, &closeButton, &quantityApply, &rotLeft, &rotRight, &colourButton, &cadColourButton, &poseApply })
            addAndMakeVisible(*b);
        addAndMakeVisible(snapToggle);
        addPlateButton.onClick = [this] { edit([this](mfg::Layout& l, juce::String&) { activePlate = mfg::addPlate(l); return true; }); };
        removePlateButton.onClick = [this] { removeActivePlate(); };
        duplicatePlateButton.onClick = [this] { edit([this](mfg::Layout& l, juce::String& e) { const auto id = mfg::duplicatePlate(l, activePlate, e); if (id.isEmpty()) return false; activePlate = id; return true; }); };
        renamePlateButton.onClick = [this] { renameActivePlate(); };
        moveButton.onClick = [this] { moveMenu(); };
        arrangeButton.onClick = [this] { arrangeAll(false); };
        arrangeNewButton.onClick = [this] { arrangeAll(true); };
        alignButton.onClick = [this] { alignMenu(); };
        distributeButton.onClick = [this] { distributeMenu(); };
        gridButton.onClick = [this] { if (const auto* p = printer()) edit([this, p](mfg::Layout& l, juce::String& e) { return mfg::gridArrange(l, geometry, selectionOrPlate(l), *p, e); }); };
        snapNowButton.onClick = [this] { edit([this](mfg::Layout& l, juce::String& e) { return mfg::snapItems(l, selectionOrPlate(l), e); }); };
        quantityApply.onClick = [this] { applyQuantity(); };
        quantity.setInputRestrictions(3, "0123456789"); quantity.onReturnKey = [this] { applyQuantity(); };
        rotLeft.onClick = [this] { turnSelected(-90.0); }; rotRight.onClick = [this] { turnSelected(90.0); };
        poseApply.onClick = [this] { applyPose(); };
        for (auto* e : { &poseX, &poseY, &poseRot }) { e->setInputRestrictions(9, "-0123456789."); e->onReturnKey = [this] { applyPose(); }; addAndMakeVisible(*e); }
        for (auto* c : { &orientX, &orientY }) { for (int i = 0; i < 4; ++i) c->addItem(juce::String(i * 90) + " deg", i + 1); c->onChange = [this] { orientChanged(); }; addAndMakeVisible(*c); }
        colourButton.onClick = [this] { chooseOverride(); };
        cadColourButton.onClick = [this] { edit([this](mfg::Layout& l, juce::String&) { if (auto* p = l.findPart(selectedPart)) p->colourOverride.reset(); return true; }); };
        exportButton.onClick = [this] { chooseExport(); };
        closeButton.onClick = [this] { closeDialogOf(this); };
        bambuToggle.setToggleState(true, juce::dontSendNotification); bambuToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(bambuToggle);
        filaments.setTextToShowWhenEmpty("Material = filament number, e.g. PETG - Standard = 1; TPU 95A = 2 external", kDim);
        filaments.setTooltip("Your explicit mapping of CAD materials to filament numbers in the slicer project. Nothing is guessed from AMS slots. Add \"external\" for an external spool.");
        addAndMakeVisible(filaments);
        partList.setModel(this); partList.setRowHeight(24); addAndMakeVisible(partList);
        canvas = std::make_unique<Canvas>(*this); addAndMakeVisible(*canvas);
        loadFromDocument();
        setSize(1060, 760);
    }

    void paint(juce::Graphics& g) override { g.fillAll(kBackground); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        auto top = area.removeFromTop(28);
        printerLabel.setBounds(top.removeFromLeft(54)); printerBox.setBounds(top.removeFromLeft(250)); top.removeFromLeft(6); profileButton.setBounds(top.removeFromLeft(110)); top.removeFromLeft(14);
        spacingLabel.setBounds(top.removeFromLeft(86)); spacing.setBounds(top.removeFromLeft(48)); top.removeFromLeft(10);
        snapLabel.setBounds(top.removeFromLeft(36)); snap.setBounds(top.removeFromLeft(44)); top.removeFromLeft(4); snapToggle.setBounds(top.removeFromLeft(70)); top.removeFromLeft(8);
        updateButton.setBounds(top.removeFromLeft(130));
        printerNote.setBounds(area.removeFromTop(34)); area.removeFromTop(4);
        auto bottom = area.removeFromBottom(140);
        auto right = area.removeFromRight(330); area.removeFromRight(10);
        auto plateRow = area.removeFromTop(26);
        for (auto* b : { &addPlateButton, &removePlateButton, &duplicatePlateButton, &renamePlateButton, &moveButton }) { b->setBounds(plateRow.removeFromLeft(b == &moveButton ? 130 : 104)); plateRow.removeFromLeft(6); }
        area.removeFromTop(6);
        canvas->setBounds(area);

        partLabel.setBounds(right.removeFromTop(20));
        partList.setBounds(right.removeFromTop(190)); right.removeFromTop(8);
        auto q = right.removeFromTop(26); quantityLabelBounds = q.removeFromLeft(60); quantity.setBounds(q.removeFromLeft(54)); q.removeFromLeft(6); quantityApply.setBounds(q.removeFromLeft(70)); right.removeFromTop(6);
        auto o = right.removeFromTop(26); orientX.setBounds(o.removeFromLeft(100)); o.removeFromLeft(6); orientY.setBounds(o.removeFromLeft(100)); orientLabelBounds = o; right.removeFromTop(6);
        auto c = right.removeFromTop(26); colourButton.setBounds(c.removeFromLeft(150)); c.removeFromLeft(6); cadColourButton.setBounds(c.removeFromLeft(130)); swatchBounds = right.removeFromTop(18); right.removeFromTop(8);
        itemLabel.setBounds(right.removeFromTop(20));
        auto p = right.removeFromTop(26); poseX.setBounds(p.removeFromLeft(64)); p.removeFromLeft(4); poseY.setBounds(p.removeFromLeft(64)); p.removeFromLeft(4); poseRot.setBounds(p.removeFromLeft(64)); p.removeFromLeft(6); poseApply.setBounds(p.removeFromLeft(60)); right.removeFromTop(6);
        auto r = right.removeFromTop(26); rotLeft.setBounds(r.removeFromLeft(100)); r.removeFromLeft(6); rotRight.setBounds(r.removeFromLeft(100));

        auto row1 = bottom.removeFromTop(28);
        for (auto* b : { &arrangeButton, &arrangeNewButton, &alignButton, &distributeButton, &gridButton, &snapNowButton }) { b->setBounds(row1.removeFromLeft(b == &arrangeNewButton ? 150 : 110)); row1.removeFromLeft(6); }
        bottom.removeFromTop(6);
        auto row2 = bottom.removeFromTop(28);
        bambuToggle.setBounds(row2.removeFromLeft(250)); filamentLabel.setBounds(row2.removeFromLeft(60)); closeButton.setBounds(row2.removeFromRight(90)); row2.removeFromRight(6); exportButton.setBounds(row2.removeFromRight(190)); row2.removeFromRight(8); filaments.setBounds(row2);
        bottom.removeFromTop(6);
        status.setBounds(bottom);
    }

private:
    //----- state -----
    const mfg::PrinterProfile* printer() const { return catalog.find(layout.printerId); }
    CadDocument& document() { return service->document(); }

    void loadFromDocument()
    {
        juce::String error;
        if (!mfg::extractParts(document(), geometry, error)) { geometry.clear(); showStatus(error, kError); }
        layout = document().manufacturingData().layout;
        if (catalog.find(layout.printerId) == nullptr) layout.printerId = catalog.find("bambu-p2s") != nullptr ? "bambu-p2s" : catalog.all().front().id;
        if (layout.plates.empty() && !geometry.empty())
        {
            // First use: the physical parts of the assembly become the layout (the CAD model is not touched).
            const auto created = mfg::createFromParts(geometry, *printer());
            layout = created; layout.printerId = printer()->id;
            juce::String saveError; document().setManufacturingLayout(layout, saveError);
            if (onChanged) onChanged();
        }
        if (!layout.plates.empty()) activePlate = layout.plates.front().id;
        syncControls();
    }

    void syncControls()
    {
        int index = 0; for (const auto& p : catalog.all()) { if (p.id == layout.printerId) printerBox.setSelectedId(index + 1, juce::dontSendNotification); ++index; }
        spacing.setText(juce::String(layout.spacingMm), juce::dontSendNotification); snap.setText(juce::String(layout.snapMm), juce::dontSendNotification);
        if (layout.findPlate(activePlate) == nullptr && !layout.plates.empty()) activePlate = layout.plates.front().id;
        orientCache.clear();
        refreshIssues(); partList.updateContent(); partList.repaint(); syncSelectionControls();
        const auto* p = printer();
        printerNote.setText(p == nullptr ? juce::String() : p->manufacturer + " " + p->model + ": " + juce::String(p->bedWidthMm, 0) + " x " + juce::String(p->bedDepthMm, 0) + " mm, up to " + juce::String(p->maxHeightMm, 0) + " mm tall. " + p->materialHandling
                            + "  Source: " + p->sourceName + (p->sourceVersion.isNotEmpty() ? " (" + p->sourceVersion + ")" : ""), juce::dontSendNotification);
        canvas->repaint();
    }

    void refreshIssues()
    {
        const auto* p = printer();
        issues = p != nullptr ? mfg::evaluate(layout, geometry, *p) : std::map<juce::String, int>();
        int bad = 0; juce::StringArray lines;
        for (const auto& [id, flags] : issues)
            if (flags != 0)
            {
                ++bad;
                if (lines.size() < 3) { const auto* item = layout.findItem(id); const auto g = item != nullptr ? geometry.find(item->partId) : geometry.end(); lines.add((g != geometry.end() ? g->second.name : id) + ": " + mfg::describeIssues(flags)); }
            }
        std::set<juce::String> usedPlates; for (const auto& i : layout.items) usedPlates.insert(i.plateId);
        const auto summary = juce::String((int) layout.items.size()) + " parts on " + juce::String((int) layout.plates.size()) + " plates.";
        if (bad == 0) showStatus(summary + " Every part is inside the printable area, within the height limit and clear of the others.", kGood);
        else showStatus(summary + " " + juce::String(bad) + " need attention (red outline): " + lines.joinIntoString("; ") + (bad > lines.size() ? "; ..." : ""), kError);
    }

    void showStatus(const juce::String& text, juce::Colour colour) { status.setText(text, juce::dontSendNotification); status.setColour(juce::Label::textColourId, colour); }

    // One undoable document command per edit: a trial edit of a copy, saved only when it is valid.
    void edit(const std::function<bool(mfg::Layout&, juce::String&)>& action)
    {
        auto copy = layout; juce::String error;
        if (!action(copy, error)) { showStatus(error, kError); return; }
        if (!document().setManufacturingLayout(copy, error)) { showStatus(error, kError); return; }
        layout = std::move(copy);
        if (onChanged) onChanged();
        syncControls();
    }

    juce::StringArray selectionOrPlate(const mfg::Layout& l) const
    {
        if (!selectedItems.isEmpty()) return selectedItems;
        juce::StringArray ids; for (const auto& i : l.items) if (i.plateId == activePlate) ids.add(i.id);
        return ids;
    }

    //----- actions -----
    void printerChosen()
    {
        const int index = printerBox.getSelectedId() - 1;
        if (index < 0 || index >= (int) catalog.all().size()) return;
        const auto id = catalog.all()[(size_t) index].id;
        edit([id](mfg::Layout& l, juce::String&) { l.printerId = id; return true; });
    }

    void settingsEdited()
    {
        const double s = spacing.getText().getDoubleValue(), n = snap.getText().getDoubleValue();
        if (std::abs(s - layout.spacingMm) < 1e-9 && std::abs(n - layout.snapMm) < 1e-9) return;
        edit([s, n](mfg::Layout& l, juce::String& e) { if (s < 0.0 || s > 100.0 || n <= 0.0 || n > 100.0) { e = "Spacing must be 0 to 100 mm and snap greater than 0 up to 100 mm."; return false; } l.spacingMm = s; l.snapMm = n; return true; });
    }

    void updateFromCad()
    {
        juce::String error;
        if (!mfg::extractParts(document(), geometry, error)) { showStatus(error, kError); return; }
        const auto* p = printer(); if (p == nullptr) return;
        edit([this, p](mfg::Layout& l, juce::String&)
        {
            // New physical parts join the first plate; parts that no longer exist leave the layout. Existing placements stay.
            std::set<juce::String> gone; for (const auto& part : l.parts) if (geometry.count(part.partId) == 0) gone.insert(part.partId);
            l.items.erase(std::remove_if(l.items.begin(), l.items.end(), [&](const mfg::LayoutItem& i) { return gone.count(i.partId) != 0; }), l.items.end());
            l.parts.erase(std::remove_if(l.parts.begin(), l.parts.end(), [&](const mfg::LayoutPart& part) { return gone.count(part.partId) != 0; }), l.parts.end());
            if (l.plates.empty()) mfg::addPlate(l);
            for (const auto& [id, g] : geometry) if (l.findPart(id) == nullptr) { l.parts.push_back({ id, 0, 0, std::nullopt }); juce::String ignored; mfg::setQuantity(l, id, 1, l.plates.front().id, ignored); }
            mfg::arrange(l, geometry, *p, true);
            return true;
        });
    }

    void arrangeAll(bool onlyNew)
    {
        const auto* p = printer(); if (p == nullptr) return;
        mfg::ArrangeResult result;
        edit([&](mfg::Layout& l, juce::String&) { result = mfg::arrange(l, geometry, *p, onlyNew); return true; });
        if (!result.notes.isEmpty()) showStatus(result.notes.joinIntoString("  "), kError);
    }

    void removeActivePlate()
    {
        juce::String moveTo; for (const auto& p : layout.plates) if (p.id != activePlate) { moveTo = p.id; break; }
        bool hasItems = false; for (const auto& i : layout.items) hasItems = hasItems || i.plateId == activePlate;
        if (hasItems && layout.plates.size() > 1) { showStatus("The plate holds parts; they move to " + layout.findPlate(moveTo)->name + ". Press Arrange new/Arrange to place them.", kText); }
        edit([this, moveTo](mfg::Layout& l, juce::String& e) { return mfg::removePlate(l, activePlate, moveTo, e); });
    }

    void renameActivePlate()
    {
        auto* window = new juce::AlertWindow("Rename plate", "Plate name:", juce::MessageBoxIconType::NoIcon, this);
        const auto* plate = layout.findPlate(activePlate); if (plate == nullptr) { delete window; return; }
        window->addTextEditor("name", plate->name);
        window->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey)); window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        window->enterModalState(true, juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<LayoutDialog>(this), window](int result)
        {
            if (safe != nullptr && result == 1) { const auto name = window->getTextEditorContents("name"); safe->edit([safe, name](mfg::Layout& l, juce::String& e) { return mfg::renamePlate(l, safe->activePlate, name, e); }); }
        }), true);
    }

    void moveMenu()
    {
        if (selectedItems.isEmpty()) { showStatus("Select one or more parts on a plate first.", kText); return; }
        juce::PopupMenu menu; int n = 1;
        for (const auto& p : layout.plates) menu.addItem(n++, p.name);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&moveButton), [safe = juce::Component::SafePointer<LayoutDialog>(this)](int result)
        {
            if (safe == nullptr || result <= 0 || result > (int) safe->layout.plates.size()) return;
            const auto target = safe->layout.plates[(size_t) result - 1].id;
            safe->edit([safe, target](mfg::Layout& l, juce::String& e) { return mfg::moveItems(l, safe->selectedItems, target, e); });
            safe->activePlate = target;
        });
    }

    void alignMenu()
    {
        juce::PopupMenu menu;
        const char* names[] = { "Left edges", "Right edges", "Front edges", "Back edges", "Centre horizontally", "Centre vertically" };
        for (int i = 0; i < 6; ++i) menu.addItem(i + 1, names[i]);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&alignButton), [safe = juce::Component::SafePointer<LayoutDialog>(this)](int result)
        {
            if (safe == nullptr || result <= 0) return;
            const mfg::Align modes[] = { mfg::Align::left, mfg::Align::right, mfg::Align::front, mfg::Align::back, mfg::Align::centreX, mfg::Align::centreY };
            safe->edit([safe, mode = modes[result - 1]](mfg::Layout& l, juce::String& e) { return mfg::alignItems(l, safe->geometry, safe->selectedItems, mode, e); });
        });
    }

    void distributeMenu()
    {
        juce::PopupMenu menu; menu.addItem(1, "Equal gaps left to right"); menu.addItem(2, "Equal gaps front to back");
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&distributeButton), [safe = juce::Component::SafePointer<LayoutDialog>(this)](int result)
        {
            if (safe == nullptr || result <= 0) return;
            safe->edit([safe, alongX = result == 1](mfg::Layout& l, juce::String& e) { return mfg::distributeItems(l, safe->geometry, safe->selectedItems, alongX, e); });
        });
    }

    void applyQuantity()
    {
        if (selectedPart.isEmpty()) return;
        const int n = quantity.getText().getIntValue();
        edit([this, n](mfg::Layout& l, juce::String& e) { return mfg::setQuantity(l, selectedPart, n, activePlate, e); });
        const auto* p = printer();
        if (p != nullptr) { mfg::ArrangeResult r; edit([&](mfg::Layout& l, juce::String&) { r = mfg::arrange(l, geometry, *p, true); return true; }); }   // new copies find free room
    }

    void orientChanged()
    {
        if (selectedPart.isEmpty() || updatingControls) return;
        const int ox = (orientX.getSelectedId() - 1) * 90, oy = (orientY.getSelectedId() - 1) * 90;
        edit([this, ox, oy](mfg::Layout& l, juce::String& e) { return mfg::setOrientation(l, selectedPart, ox, oy, e); });
    }

    void turnSelected(double degrees)
    {
        edit([this, degrees](mfg::Layout& l, juce::String&) { for (const auto& id : selectedItems) if (auto* i = l.findItem(id)) i->rotZ = std::fmod(i->rotZ + degrees + 360.0, 360.0); return true; });
    }

    void applyPose()
    {
        if (selectedItems.size() != 1) { showStatus("Select exactly one part to type its position.", kText); return; }
        const auto id = selectedItems[0]; const double x = poseX.getText().getDoubleValue(), y = poseY.getText().getDoubleValue(), r = poseRot.getText().getDoubleValue();
        edit([&](mfg::Layout& l, juce::String& e) { return mfg::setPose(l, id, x, y, r, e); });
    }

    void chooseOverride()
    {
        if (selectedPart.isEmpty()) return;
        const auto* part = layout.findPart(selectedPart);
        showColourChooser("Manufacturing colour", part != nullptr ? (part->colourOverride.has_value() ? part->colourOverride : cadColourOf(selectedPart)) : std::nullopt, "Use CAD colour",
                          [safe = juce::Component::SafePointer<LayoutDialog>(this), partId = selectedPart](std::optional<juce::uint32> chosen)
                          {
                              if (safe != nullptr) safe->edit([partId, chosen](mfg::Layout& l, juce::String&) { if (auto* p = l.findPart(partId)) p->colourOverride = chosen; return true; });
                          });
    }

    void editProfile()
    {
        const auto* current = printer(); if (current == nullptr) return;
        auto* window = new juce::AlertWindow("Printer profile", "Save a custom profile (a built-in profile is saved as a copy under a new id).", juce::MessageBoxIconType::NoIcon, this);
        window->addTextEditor("id", current->builtIn ? current->id + "-custom" : current->id, "Id");
        window->addTextEditor("manufacturer", current->manufacturer, "Manufacturer"); window->addTextEditor("model", current->model + (current->builtIn ? " (custom)" : ""), "Model");
        window->addTextEditor("w", juce::String(current->bedWidthMm), "Bed width mm"); window->addTextEditor("d", juce::String(current->bedDepthMm), "Bed depth mm"); window->addTextEditor("h", juce::String(current->maxHeightMm), "Max height mm");
        window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey)); window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        const auto base = *current;
        window->enterModalState(true, juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<LayoutDialog>(this), window, base](int result)
        {
            if (safe == nullptr || result != 1) return;
            auto profile = base; profile.builtIn = false;
            profile.id = window->getTextEditorContents("id").trim(); profile.manufacturer = window->getTextEditorContents("manufacturer").trim(); profile.model = window->getTextEditorContents("model").trim();
            profile.bedWidthMm = window->getTextEditorContents("w").getDoubleValue(); profile.bedDepthMm = window->getTextEditorContents("d").getDoubleValue(); profile.maxHeightMm = window->getTextEditorContents("h").getDoubleValue();
            if (base.builtIn) { profile.excluded = base.excluded; profile.sourceName = "User-defined (based on " + base.manufacturer + " " + base.model + ")"; profile.sourceUrl = base.sourceUrl; profile.sourceVersion = base.sourceVersion; }
            juce::String error;
            if (!safe->catalog.save(profile, error)) { safe->showStatus(error, kError); return; }
            safe->printerBox.clear(juce::dontSendNotification);
            for (const auto& p : safe->catalog.all()) printerBoxItem(safe->printerBox, p, (int) (&p - safe->catalog.all().data()) + 1);
            safe->edit([id = profile.id](mfg::Layout& l, juce::String&) { l.printerId = id; return true; });
        }), true);
    }
    static void printerBoxItem(juce::ComboBox& box, const mfg::PrinterProfile& p, int id) { box.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : "  (custom)"), id); }

    std::optional<juce::uint32> cadColourOf(const juce::String& partId) const
    {
        const auto g = geometry.find(partId);
        if (g != geometry.end() && g->second.cadColour.has_value()) return g->second.cadColour;
        return std::nullopt;
    }
    juce::uint32 effectiveColour(const juce::String& partId) const
    {
        if (const auto* p = layout.findPart(partId); p != nullptr && p->colourOverride.has_value()) return *p->colourOverride;
        return cadColourOf(partId).value_or(kDefaultPartColour);
    }
    juce::String partName(const juce::String& partId) const { const auto g = geometry.find(partId); return g != geometry.end() ? g->second.name : partId + " (missing)"; }

    void chooseExport()
    {
        const auto* p = printer(); if (p == nullptr) return;
        std::map<juce::String, CadFilamentSlot> map; juce::String error;
        if (!exporting::parseFilamentMap(filaments.getText(), map, error)) { showStatus(error, kError); return; }
        const auto folder = document().file().existsAsFile() ? document().file().getParentDirectory() : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        chooser = std::make_unique<juce::FileChooser>("Export manufacturing project", folder.getChildFile(document().file().existsAsFile() ? document().file().getFileNameWithoutExtension() + "-layout.3mf" : juce::String("layout.3mf")), "*.3mf");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting, [safe = juce::Component::SafePointer<LayoutDialog>(this), map](const juce::FileChooser& c)
        {
            if (safe != nullptr && c.getResult() != juce::File()) safe->runExport(c.getResult(), map);
        });
    }

    void runExport(const juce::File& file, const std::map<juce::String, CadFilamentSlot>& map)
    {
        const auto* p = printer(); if (p == nullptr) return;
        mfg::ExportOptions options; options.output = file; options.overwrite = true; options.bambuCompatibility = bambuToggle.getToggleState();
        for (const auto& [name, slot] : map) { options.filamentSlotByMaterial[name] = slot.slot; options.externalByMaterial[name] = slot.external; }
        auto plan = std::make_shared<CadExportPlan>(); juce::String error;
        if (!mfg::planLayoutExport(document(), layout, geometry, *p, options, *plan, error)) { showStatus(error, kError); return; }
        showStatus("Exporting...", kText); exportButton.setEnabled(false);
        std::thread([safe = juce::Component::SafePointer<LayoutDialog>(this), plan]
        {
            const auto result = exporting::run(*plan);
            juce::MessageManager::callAsync([safe, result]
            {
                if (safe == nullptr) return;
                safe->exportButton.setEnabled(true);
                if (!result.ok) { safe->showStatus(result.error, kError); return; }
                safe->showStatus("Saved " + result.files.joinIntoString(", ") + (result.warnings.isEmpty() ? juce::String() : "\n" + result.warnings.joinIntoString("\n")), result.warnings.isEmpty() ? kGood : kText);
            });
        }).detach();
    }

    //----- selection -----
    void syncSelectionControls()
    {
        updatingControls = true;
        juce::StringArray stillThere; for (const auto& id : selectedItems) if (layout.findItem(id) != nullptr) stillThere.add(id);
        selectedItems = stillThere;
        if (!selectedItems.isEmpty()) selectedPart = layout.findItem(selectedItems[0])->partId;
        else if (layout.findPart(selectedPart) == nullptr) selectedPart = {};
        const auto* part = layout.findPart(selectedPart);
        partLabel.setText(part != nullptr ? "Part: " + partName(selectedPart) + (geometry.count(selectedPart) != 0 && geometry.at(selectedPart).materialName.isNotEmpty() ? "  -  " + geometry.at(selectedPart).materialName : juce::String()) : "Parts", juce::dontSendNotification);
        quantity.setText(part != nullptr ? juce::String(layout.quantity(selectedPart)) : juce::String(), juce::dontSendNotification);
        orientX.setSelectedId(part != nullptr ? part->orientX / 90 + 1 : 1, juce::dontSendNotification); orientY.setSelectedId(part != nullptr ? part->orientY / 90 + 1 : 1, juce::dontSendNotification);
        const auto* item = selectedItems.size() == 1 ? layout.findItem(selectedItems[0]) : nullptr;
        poseX.setText(item != nullptr ? juce::String(item->x, 2) : juce::String(), juce::dontSendNotification); poseY.setText(item != nullptr ? juce::String(item->y, 2) : juce::String(), juce::dontSendNotification); poseRot.setText(item != nullptr ? juce::String(item->rotZ, 1) : juce::String(), juce::dontSendNotification);
        itemLabel.setText(selectedItems.size() > 1 ? juce::String(selectedItems.size()) + " parts selected: X, Y (mm) and turn about Z (deg) for one part" : "Selected copy: X, Y (mm) and turn about Z (deg)", juce::dontSendNotification);
        partList.selectRow(layout.parts.empty() ? -1 : indexOfPart(selectedPart), true, false);
        updatingControls = false;
        repaint();
    }
    int indexOfPart(const juce::String& id) const { for (size_t i = 0; i < layout.parts.size(); ++i) if (layout.parts[i].partId == id) return (int) i; return -1; }

    // ListBoxModel
    int getNumRows() override { return (int) layout.parts.size(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) layout.parts.size()) return;
        const auto& part = layout.parts[(size_t) row];
        if (selected) g.fillAll(juce::Colour(0xff2b3a47));
        g.setColour(juce::Colour(effectiveColour(part.partId))); g.fillRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(0.5f)); g.drawRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f, 1.0f);
        const bool missing = geometry.count(part.partId) == 0;
        g.setColour(missing ? kError : kText); g.setFont(14.0f);
        g.drawText(partName(part.partId), 28, 0, w - 90, h, juce::Justification::centredLeft, true);
        g.setColour(kDim); g.drawText("x " + juce::String(layout.quantity(part.partId)), w - 60, 0, 54, h, juce::Justification::centredRight);
    }
    void selectedRowsChanged(int row) override
    {
        if (updatingControls || row < 0 || row >= (int) layout.parts.size()) return;
        selectedPart = layout.parts[(size_t) row].partId;
        selectedItems.clear(); for (const auto& i : layout.items) if (i.partId == selectedPart) selectedItems.add(i.id);
        syncSelectionControls();
    }

    //==========================================================================
    // Visual build plates: every plate is drawn to scale in a grid; copies are drawn as their convex-hull footprints in their colours.
    class Canvas final : public juce::Component
    {
    public:
        explicit Canvas(LayoutDialog& o) : owner(o) {}

        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff10151a));
            const auto* printer = owner.printer();
            if (printer == nullptr || owner.layout.plates.empty()) { g.setColour(kDim); g.drawText("No parts to lay out. Create a model with solid parts first.", getLocalBounds(), juce::Justification::centred); return; }
            computeCells();
            for (size_t k = 0; k < cells.size(); ++k)
            {
                const auto& plate = owner.layout.plates[k]; const auto cell = cells[k];
                const bool active = plate.id == owner.activePlate;
                g.setColour(juce::Colour(0xff222a32)); g.fillRect(cell);
                g.setColour(juce::Colour(0xff2f3a44));
                for (double x = 0; x <= printer->bedWidthMm + 1e-6; x += 50.0) g.drawVerticalLine((int) (cell.getX() + x * scale), cell.getY(), cell.getBottom());
                for (double y = 0; y <= printer->bedDepthMm + 1e-6; y += 50.0) g.drawHorizontalLine((int) (cell.getBottom() - y * scale), cell.getX(), cell.getRight());
                for (const auto& r : printer->excluded)
                {
                    const juce::Rectangle<float> rr((float) (cell.getX() + r.x0 * scale), (float) (cell.getBottom() - r.y1 * scale), (float) ((r.x1 - r.x0) * scale), (float) ((r.y1 - r.y0) * scale));
                    g.setColour(juce::Colour(0x55c0392b)); g.fillRect(rr);
                    g.setColour(juce::Colour(0xaac0392b)); g.drawRect(rr, 1.0f);
                }
                g.setColour(active ? kSelected : juce::Colour(0xff58626d)); g.drawRect(cell, active ? 2.0f : 1.0f);
                g.setColour(active ? kSelected : kText); g.setFont(13.0f);
                g.drawText(plate.name + "  (" + juce::String(printer->bedWidthMm, 0) + " x " + juce::String(printer->bedDepthMm, 0) + " mm)", (int) cell.getX(), (int) cell.getY() - 18, (int) cell.getWidth(), 16, juce::Justification::centredLeft);
            }
            for (const auto& item : owner.layout.items)
            {
                const int k = owner.layout.plateIndex(item.plateId); if (k < 0 || k >= (int) cells.size()) continue;
                const auto poly = screenPolygon(item, cells[(size_t) k], *printer);
                if (poly.isEmpty()) continue;
                const bool selected = owner.selectedItems.contains(item.id);
                const int flags = owner.issues.count(item.id) != 0 ? owner.issues.at(item.id) : 0;
                const auto colour = juce::Colour(owner.effectiveColour(item.partId));
                g.setColour(colour.withAlpha(0.92f)); g.fillPath(poly);
                g.setColour(flags != 0 ? juce::Colour(0xffff3b30) : selected ? kSelected : colour.contrasting(0.5f).withAlpha(0.7f)); g.strokePath(poly, juce::PathStrokeType(flags != 0 || selected ? 2.5f : 1.0f));
                const auto bounds = poly.getBounds();
                if (bounds.getWidth() > 40.0f) { g.setColour(colour.contrasting(0.9f)); g.setFont(12.0f); g.drawText(owner.partName(item.partId) + (flags != 0 ? " !" : ""), bounds.toNearestInt(), juce::Justification::centred, true); }
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (owner.printer() == nullptr) return;
            computeCells();
            dragging = false; moved = false;
            const auto hit = itemAt(e.position);
            if (hit.isNotEmpty())
            {
                if (e.mods.isShiftDown() || e.mods.isCtrlDown()) { if (owner.selectedItems.contains(hit)) owner.selectedItems.removeString(hit); else owner.selectedItems.add(hit); }
                else if (!owner.selectedItems.contains(hit)) { owner.selectedItems.clear(); owner.selectedItems.add(hit); }
                if (const auto* item = owner.layout.findItem(hit)) owner.activePlate = item->plateId;
                dragging = owner.selectedItems.contains(hit);
            }
            else
            {
                owner.selectedItems.clear();
                for (size_t k = 0; k < cells.size(); ++k) if (cells[k].contains(e.position)) owner.activePlate = owner.layout.plates[k].id;
            }
            dragOffset = {}; primary = hit;
            owner.syncSelectionControls(); owner.canvas->repaint();
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (!dragging) return;
            dragOffset = e.getOffsetFromDragStart().toFloat(); moved = moved || dragOffset.getDistanceFromOrigin() > 2.0f; repaint();
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            if (!dragging || !moved) { dragging = false; dragOffset = {}; return; }
            dragging = false;
            const auto* printer = owner.printer(); if (printer == nullptr) return;
            const auto offset = dragOffset; dragOffset = {};
            const auto* first = owner.layout.findItem(primary); if (first == nullptr) return;
            const int fromPlate = owner.layout.plateIndex(first->plateId);
            int target = fromPlate;
            const auto drop = e.position;
            for (size_t k = 0; k < cells.size(); ++k) if (cells[k].contains(drop)) target = (int) k;
            const auto ids = owner.selectedItems; const auto cellsCopy = cells; const double s = scale; const bool snap = owner.snapToggle.getToggleState();
            owner.edit([&](mfg::Layout& l, juce::String&)
            {
                for (const auto& id : ids)
                {
                    auto* item = l.findItem(id); if (item == nullptr) continue;
                    const int k = l.plateIndex(item->plateId);
                    const auto cell = cellsCopy[(size_t) juce::jmax(0, k)];
                    const double sx = cell.getX() + item->x * s + offset.x, sy = cell.getBottom() - item->y * s + offset.y;
                    const auto& dest = cellsCopy[(size_t) target];
                    item->plateId = l.plates[(size_t) target].id;
                    item->x = (sx - dest.getX()) / s; item->y = (dest.getBottom() - sy) / s;
                    if (snap && l.snapMm > 0.0) { item->x = std::round(item->x / l.snapMm) * l.snapMm; item->y = std::round(item->y / l.snapMm) * l.snapMm; }
                }
                return true;
            });
            owner.activePlate = owner.layout.plates[(size_t) target].id;
        }

    private:
        void computeCells()
        {
            const auto* printer = owner.printer(); cells.clear();
            if (printer == nullptr) return;
            const int n = (int) owner.layout.plates.size(); const int cols = std::max(1, (int) std::ceil(std::sqrt((double) n))), rows = (n + cols - 1) / cols;
            const float gap = 26.0f, titleH = 20.0f;
            const float availW = (float) getWidth() - 16.0f - (cols - 1) * gap, availH = (float) getHeight() - 16.0f - rows * titleH - (rows - 1) * gap;
            scale = juce::jmax(0.05, juce::jmin((double) availW / (cols * printer->bedWidthMm), (double) availH / (rows * printer->bedDepthMm)));
            const float cw = (float) (printer->bedWidthMm * scale), ch = (float) (printer->bedDepthMm * scale);
            for (int k = 0; k < n; ++k)
            {
                const int c = k % cols, r = k / cols;
                cells.push_back({ 8.0f + c * (cw + gap), 8.0f + titleH + r * (ch + gap + titleH), cw, ch });
            }
        }

        juce::Path screenPolygon(const mfg::LayoutItem& item, const juce::Rectangle<float>& cell, const mfg::PrinterProfile&) const
        {
            juce::Path path;
            const auto* part = owner.layout.findPart(item.partId); const auto g = owner.geometry.find(item.partId);
            if (part == nullptr || g == owner.geometry.end()) return path;
            const auto key = item.partId + "|" + juce::String(part->orientX) + "|" + juce::String(part->orientY);
            auto cached = owner.orientCache.find(key);
            if (cached == owner.orientCache.end()) cached = owner.orientCache.emplace(key, mfg::orient(g->second, part->orientX, part->orientY)).first;
            const auto poly = mfg::footprint(cached->second, item);
            const bool shifted = dragging && owner.selectedItems.contains(item.id);
            for (size_t i = 0; i < poly.size(); ++i)
            {
                const float sx = (float) (cell.getX() + poly[i].x * scale) + (shifted ? dragOffset.x : 0.0f), sy = (float) (cell.getBottom() - poly[i].y * scale) + (shifted ? dragOffset.y : 0.0f);
                if (i == 0) path.startNewSubPath(sx, sy); else path.lineTo(sx, sy);
            }
            path.closeSubPath();
            return path;
        }

        juce::String itemAt(juce::Point<float> p) const
        {
            const auto* printer = owner.printer(); if (printer == nullptr) return {};
            for (size_t n = owner.layout.items.size(); n-- > 0;)
            {
                const auto& item = owner.layout.items[n]; const int k = owner.layout.plateIndex(item.plateId);
                if (k < 0 || k >= (int) cells.size()) continue;
                if (screenPolygon(item, cells[(size_t) k], *printer).contains(p)) return item.id;
            }
            return {};
        }

        LayoutDialog& owner;
        std::vector<juce::Rectangle<float>> cells;
        double scale = 1.0;
        bool dragging = false, moved = false;
        juce::Point<float> dragOffset;
        juce::String primary;
    };

    std::shared_ptr<CadCommandService> service;
    std::function<void()> onChanged;
    mfg::PrinterCatalog catalog;
    mfg::Geometry geometry;
    mfg::Layout layout;
    std::map<juce::String, int> issues;
    std::map<juce::String, mfg::OrientedPart> orientCache;
    juce::String activePlate, selectedPart;
    juce::StringArray selectedItems;
    bool updatingControls = false;

    juce::Label printerLabel { {}, "Printer" }, spacingLabel { {}, "Spacing (mm)" }, snapLabel { {}, "Snap" }, filamentLabel { {}, "Filaments" }, partLabel { {}, "Parts" }, itemLabel { {}, "Selected copy" }, status, printerNote;
    juce::ComboBox printerBox, orientX, orientY;
    juce::TextEditor spacing, snap, quantity, poseX, poseY, poseRot, filaments;
    juce::ToggleButton snapToggle { "Snap drag" }, bambuToggle { "Bambu Studio project metadata" };
    juce::TextButton profileButton { "Printer profile..." }, updateButton { "Update from CAD" }, addPlateButton { "Add plate" }, removePlateButton { "Remove plate" }, duplicatePlateButton { "Duplicate plate" }, renamePlateButton { "Rename plate" }, moveButton { "Move selected to..." },
        arrangeButton { "Arrange all" }, arrangeNewButton { "Arrange new / free" }, alignButton { "Align..." }, distributeButton { "Distribute..." }, gridButton { "Grid" }, snapNowButton { "Snap now" },
        exportButton { "Export Bambu project..." }, closeButton { "Close" }, quantityApply { "Set" }, rotLeft { "Turn -90" }, rotRight { "Turn +90" }, colourButton { "Manufacturing colour..." }, cadColourButton { "Use CAD colour" }, poseApply { "Apply" };
    juce::Rectangle<int> quantityLabelBounds, orientLabelBounds, swatchBounds;
    juce::ListBox partList;
    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<juce::FileChooser> chooser;
};
}

void showColourChooser(const juce::String& title, std::optional<juce::uint32> current, const juce::String& clearLabel, std::function<void(std::optional<juce::uint32>)> done)
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new ColourDialog(current, clearLabel, std::move(done)));
    options.dialogTitle = title; options.dialogBackgroundColour = kBackground; options.escapeKeyTriggersCloseButton = true; options.useNativeTitleBar = true; options.resizable = false;
    options.launchAsync();
}

void showCadColourDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::String& featureId, std::function<void()> onChanged)
{
    if (service == nullptr) return;
    const auto& appearance = service->document().manufacturingData().appearance;
    const auto found = appearance.find(featureId);
    const auto* feature = service->document().find(featureId);
    showColourChooser("Colour: " + (feature != nullptr ? feature->name : featureId), found != appearance.end() ? std::optional<juce::uint32>(found->second) : std::nullopt, "No colour (default)",
                      [service, featureId, onChanged](std::optional<juce::uint32> chosen)
                      {
                          juce::String error;
                          if (!service->document().setAppearanceColour(featureId, chosen, error)) { juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Colour", error); return; }
                          if (onChanged) onChanged();
                      });
}

void showCadLayoutDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, std::function<void()> onChanged)
{
    if (service == nullptr) return;
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new LayoutDialog(std::move(service), std::move(onChanged)));
    options.dialogTitle = "Manufacturing Layout"; options.dialogBackgroundColour = kBackground; options.escapeKeyTriggersCloseButton = true; options.useNativeTitleBar = true; options.resizable = true;
    options.launchAsync();
}
