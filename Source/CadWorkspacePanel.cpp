// Advanced Sketch editing and focused validation.
#include "CadSketchEditing.h"
#include "CadDinRail.h"
#include "CadTSlot.h"
#include "CadMaterialsManager.h"
#include "CadWorkspacePanel.h"
#include "CadDrawing.h"
#include "CadSketchSolver.h"
#include "CadExportDialog.h"
#include "CadLayoutDialog.h"
#include "CadExplodeDialog.h"
#include "SketchToolPalette.h"
#include "CadFloatingToolbar.h"
#include "CadSketchReferences.h"
#include "CadReferenceControls.h"
#include "CadSketchSymmetry.h"
#include "CadSketchSymmetryControls.h"
#include "CadGear.h"
#include "CadKinematics.h"
#include <gp_Quaternion.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <TopLoc_Location.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRep_Tool.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopExp.hxx>

#include <deque>
#include <charconv>
#include <cstdlib>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>

using djehuti::cad::CadFeature;

namespace
{
juce::String surfaceCreationMethod(const juce::String& command)
{const int i=juce::StringArray{"surfacePlanar","surfaceExtrude","surfaceRevolve","surfaceRuled"}.indexOf(command);return i<0?juce::String():juce::StringArray{"planar","extrude","revolve","ruled"}[i];}
bool phaseOneSurface(const juce::var& p){return juce::StringArray{"planar","extrude","revolve","ruled"}.contains(p["method"].toString());}
juce::var surfaceUiSource(const juce::var& p,bool second=false)
{
    const auto source=p[second?"secondSource":"source"];if(source.isObject()&&source.getDynamicObject()->getProperties().size()>0)return juce::JSON::parse(juce::JSON::toString(source,false,17));
    auto* v=new juce::DynamicObject();if(!second){v->setProperty("sketch",p["profile"]);if(p["profileEntities"].isArray())v->setProperty("entities",p["profileEntities"]);}return v;
}
}

namespace
{
const juce::Colour backgroundColour(0xff11161b), panelColour(0xff141a1f), toolbarColour(0xff161d23), borderColour(0xff26323a);
const juce::Colour textColour(0xffdce9ee), dimTextColour(0xff8fa4ad), accentColour(0xff2a8c99);
const juce::Colour selectedColour(0xffffb86b), targetColour(0xff63d48a), toolColour(0xffff7b72);
const juce::Colour interferenceColour(0xffe0303a);           // parts of an interfering pair
constexpr juce::uint32 interferenceRegionArgb = 0xffffe14d;  // outline of the common volume

bool isSolidType(const juce::String& type) { return (djehuti::cad::isModelingType(type)&&!djehuti::cad::isSurfaceType(type)) || type=="surface_solidify" || type=="surface_thicken" || type=="surface_hollow" || djehuti::cad::isReplicationType(type) || type == "box" || type == "cylinder" || type == "extrude" || type == "revolve" || type == "cut" || type == "union" || type == "subtract" || type == "intersect" || type == "chamfer" || type == "hole" || type == "component" || type == "fillet"; }
bool isPrimitiveType(const juce::String& type) { return type == "box" || type == "cylinder"; }
// Joint coordinates are radians/metres everywhere except the UI, which shows degrees/millimetres.
double toUi(const juce::String& jointType, double value) { return jointType == "revolute" ? value * 180.0 / juce::MathConstants<double>::pi : value * 1000.0; }
double fromUi(const juce::String& jointType, double value) { return jointType == "revolute" ? value * juce::MathConstants<double>::pi / 180.0 : value / 1000.0; }
juce::String uiUnit(const juce::String& jointType) { return jointType == "revolute" ? "deg" : "mm"; }
juce::String friendlyEntity(const juce::String& id) { const auto type = id.upToFirstOccurrenceOf("-", false, false); if (type == "bezier") return "Curve " + id.fromLastOccurrenceOf("-", false, false); return type.substring(0, 1).toUpperCase() + type.substring(1) + " " + id.fromLastOccurrenceOf("-", false, false); }
double volumeOf(const TopoDS_Shape& shape) { if (shape.IsNull()) return 0.0; GProp_GProps properties; BRepGProp::VolumeProperties(shape, properties); return properties.Mass(); }
bool circleDiameterDriven(const djehuti::cad::CadSketch& sketch, const juce::String& entityId)
{
    bool radius = false, diameter = false;
    for (const auto& c : sketch.constraints) if (c.firstEntity == entityId) { radius = radius || c.type == "radius"; diameter = diameter || c.type == "diameter"; }
    return diameter && !radius;
}
void styleButton(juce::TextButton& button, const juce::String& tip, bool accent = false)
{
    button.setColour(juce::TextButton::buttonColourId, accent ? accentColour : juce::Colour(0xff1c252c));
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff2f5560));
    button.setColour(juce::TextButton::textColourOffId, textColour);
    button.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    button.setTooltip(tip);
}
}

//==============================================================================
// A small vertical form whose rows are created for the active task only.
class CadWorkspacePanel::TaskForm final : public juce::Component
{
public:
    std::function<void()> onChange;

    void addHeader(const juce::String& text)
    {
        auto& row = add({}, 28);
        row.caption = makeLabel(text, textColour, 13.5f, true);
    }
    void addNote(const juce::String& key, const juce::String& text, int lines = 2)
    {
        auto& row = add(key, 18 * lines + 2);
        row.caption = makeLabel(text, dimTextColour, 13.0f, false);
        row.caption->setJustificationType(juce::Justification::topLeft);
        row.wide = true;
    }
    juce::TextEditor& addNumber(const juce::String& key, const juce::String& caption, double value, const juce::String& unit, const juce::String& tip, int decimals = 4)
    {
        auto& editor = addText(key, caption, juce::String(value, decimals).trimCharactersAtEnd("0").trimCharactersAtEnd("."), tip);
        editor.setInputRestrictions(24, "0123456789.-");
        rows.back().unit = makeLabel(unit, dimTextColour, 13.0f, false);
        return editor;
    }
    juce::TextEditor& addText(const juce::String& key, const juce::String& caption, const juce::String& value, const juce::String& tip)
    {
        auto& row = add(key, 28);
        row.caption = makeLabel(caption, dimTextColour, 13.5f, false);
        auto editor = std::make_unique<juce::TextEditor>();
        editor->setText(value, false); editor->setTooltip(tip);
        editor->setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1c252c)); editor->setColour(juce::TextEditor::textColourId, textColour);
        editor->setColour(juce::TextEditor::outlineColourId, borderColour);
        editor->onTextChange = [this] { if (onChange) onChange(); };
        auto& result = *editor; row.control = std::move(editor); addAndMakeVisible(*row.control); return result;
    }
    juce::TextEditor& addMultiline(const juce::String& key, const juce::String& caption, const juce::String& value, const juce::String& tip)
    {
        auto& editor=addText(key,caption,value,tip);editor.setMultiLine(true);editor.setReturnKeyStartsNewLine(true);rows.back().height=116;return editor;
    }
    juce::ToggleButton& addToggle(const juce::String& key, const juce::String& caption, bool state, const juce::String& tip)
    {
        auto& row = add(key, 26);
        auto toggle = std::make_unique<juce::ToggleButton>(caption);
        toggle->setToggleState(state, juce::dontSendNotification); toggle->setTooltip(tip);
        toggle->setColour(juce::ToggleButton::textColourId, textColour);
        toggle->onClick = [this] { if (onChange) onChange(); };
        row.wide = true;
        auto& result = *toggle; row.control = std::move(toggle); addAndMakeVisible(*row.control); return result;
    }
    juce::ComboBox& addChoice(const juce::String& key, const juce::String& caption, const juce::StringArray& items, int selected, const juce::String& tip)
    {
        auto& row = add(key, 28);
        row.caption = makeLabel(caption, dimTextColour, 13.5f, false);
        auto box = std::make_unique<juce::ComboBox>();
        box->addItemList(items, 1); box->setSelectedItemIndex(selected, juce::dontSendNotification); box->setTooltip(tip);
        box->onChange = [this] { if (onChange) onChange(); };
        auto& result = *box; row.control = std::move(box); addAndMakeVisible(*row.control); return result;
    }
    juce::TextButton& addSlot(const juce::String& key, const juce::String& caption, const juce::String& value, juce::Colour colour, bool active, std::function<void()> click, const juce::String& tip)
    {
        auto& row = add(key, 32);
        row.caption = makeLabel(caption, colour, 13.5f, true);
        auto button = std::make_unique<juce::TextButton>(value);
        styleButton(*button, tip);
        button->setColour(juce::TextButton::buttonColourId, active ? juce::Colour(0xff23343b) : juce::Colour(0xff1a2228));
        button->setColour(juce::TextButton::textColourOffId, value.startsWith("Select") ? dimTextColour : textColour);
        button->onClick = std::move(click);
        auto& result = *button; row.control = std::move(button); addAndMakeVisible(*row.control); return result;
    }
    juce::TextButton& addButton(const juce::String& key, const juce::String& text, std::function<void()> click, const juce::String& tip)
    {
        auto& row = add(key, 30);
        auto button = std::make_unique<juce::TextButton>(text);
        styleButton(*button, tip);
        button->onClick = std::move(click);
        row.wide = true;
        auto& result = *button; row.control = std::move(button); addAndMakeVisible(*row.control); return result;
    }
    void setRowVisible(const juce::String& key, bool visible)
    {
        for (auto& row : rows) if (row.key == key) { row.visible = visible; if (row.caption) row.caption->setVisible(visible); if (row.unit) row.unit->setVisible(visible); if (row.control) row.control->setVisible(visible); }
        resized();
    }
    void setCaption(const juce::String& key, const juce::String& text) { for (auto& row : rows) if (row.key == key && row.caption) row.caption->setText(text, juce::dontSendNotification); }
    void setUnit(const juce::String& key, const juce::String& text) { for (auto& row : rows) if (row.key == key && row.unit) row.unit->setText(text, juce::dontSendNotification); }
    juce::Component* control(const juce::String& key) const { for (const auto& row : rows) if (row.key == key) return row.control.get(); return nullptr; }
    juce::String text(const juce::String& key) const { if (auto* e = dynamic_cast<juce::TextEditor*>(control(key))) return e->getText().trim(); return {}; }
    // strtod rounds correctly; JUCE's getDoubleValue drops digits beyond about 15 significant ones.
    double number(const juce::String& key) const { const auto s = text(key).toStdString(); return s.empty() ? 0.0 : std::strtod(s.c_str(), nullptr); }
    bool numberValid(const juce::String& key) const
    {
        const auto value = text(key).toStdString(); char* end = nullptr;
        const auto number = std::strtod(value.c_str(), &end);
        return !value.empty() && end == value.c_str() + value.size() && std::isfinite(number);
    }
    bool toggle(const juce::String& key) const { if (auto* b = dynamic_cast<juce::ToggleButton*>(control(key))) return b->getToggleState(); return false; }
    int choice(const juce::String& key) const { if (auto* b = dynamic_cast<juce::ComboBox*>(control(key))) return b->getSelectedItemIndex(); return -1; }
    juce::String choiceText(const juce::String& key) const { if (auto* b = dynamic_cast<juce::ComboBox*>(control(key))) return b->getText(); return {}; }
    bool rowVisible(const juce::String& key) const { for (const auto& row : rows) if (row.key == key) return row.visible; return false; }

    juce::NamedValueSet values() const
    {
        juce::NamedValueSet result;
        for (const auto& row : rows)
        {
            if (row.key.isEmpty() || row.control == nullptr) continue;
            if (auto* e = dynamic_cast<juce::TextEditor*>(row.control.get())) result.set(row.key, e->getText());
            else if (auto* b = dynamic_cast<juce::ToggleButton*>(row.control.get())) result.set(row.key, b->getToggleState());
            else if (auto* c = dynamic_cast<juce::ComboBox*>(row.control.get())) result.set(row.key, c->getSelectedItemIndex());
        }
        return result;
    }
    void restore(const juce::NamedValueSet& saved)
    {
        for (auto& row : rows)
        {
            if (!saved.contains(row.key) || row.control == nullptr) continue;
            const auto value = saved[row.key];
            if (auto* e = dynamic_cast<juce::TextEditor*>(row.control.get())) e->setText(value.toString(), false);
            else if (auto* b = dynamic_cast<juce::ToggleButton*>(row.control.get())) b->setToggleState((bool) value, juce::dontSendNotification);
            else if (auto* c = dynamic_cast<juce::ComboBox*>(row.control.get())) c->setSelectedItemIndex((int) value, juce::dontSendNotification);
        }
    }


    juce::var describe() const
    {
        juce::Array<juce::var> result;
        for (const auto& row : rows)
        {
            if (row.key.isEmpty() || !row.visible || (!row.control && !row.caption)) continue;
            auto* item = new juce::DynamicObject(); item->setProperty("id", row.key);
            item->setProperty("label", row.caption ? row.caption->getText() : row.key);
            item->setProperty("enabled", row.control != nullptr && row.control->isEnabled());
            if (row.control == nullptr)
            { item->setProperty("type", "note"); item->setProperty("value", row.caption->getText()); }
            else if (auto* e = dynamic_cast<juce::TextEditor*>(row.control.get()))
            { item->setProperty("type", row.unit ? "number" : "text"); item->setProperty("value", e->getText()); if (row.unit) item->setProperty("unit", row.unit->getText()); }
            else if (auto* t = dynamic_cast<juce::ToggleButton*>(row.control.get()))
            { item->setProperty("type", "toggle"); item->setProperty("label", t->getButtonText()); item->setProperty("value", t->getToggleState()); }
            else if (auto* c = dynamic_cast<juce::ComboBox*>(row.control.get()))
            {
                item->setProperty("type", "choice"); item->setProperty("value", c->getText());
                juce::Array<juce::var> options; for (int i = 0; i < c->getNumItems(); ++i) options.add(c->getItemText(i)); item->setProperty("options", options);
            }
            else if (auto* b = dynamic_cast<juce::TextButton*>(row.control.get()))
            { item->setProperty("type", "button"); item->setProperty("text", b->getButtonText()); }
            result.add(item);
        }
        return result;
    }
    bool assign(const juce::String& key, const juce::var& value, juce::String& error)
    {
        auto* c = control(key);
        if (!c || !rowVisible(key) || !c->isEnabled()) { error = "Field is absent, hidden or disabled: " + key; return false; }
        std::function<void()> changed;
        if (auto* e = dynamic_cast<juce::TextEditor*>(c))
        {
            bool numeric = false; for (const auto& row : rows) if (row.key == key) numeric = row.unit != nullptr;
            if (numeric)
            {
                // Consume the whole value: JUCE's getDoubleValue alone accepts trailing garbage.
                const auto text = value.toString().trim().toStdString(); char* end = nullptr;
                const auto number = std::strtod(text.c_str(), &end);
                if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(number)) { error = "Expected a finite number for " + key; return false; }
                // Shortest text that parses back to the same double: a typed value is never rounded for display.
                char shortest[40]; const auto written = std::to_chars(shortest, shortest + sizeof shortest, number);
                e->setText(written.ec == std::errc() ? juce::String(shortest, (size_t)(written.ptr - shortest)) : juce::String(number, 17), false);
                if(key=="direction"&&!e->hasKeyboardFocus(true))e->setCaretPosition(0);
            }
            else { if (!value.isString()) { error = "Expected text for " + key; return false; } e->setText(value.toString(), false); }
            changed = e->onTextChange;
        }
        else if (auto* b = dynamic_cast<juce::ToggleButton*>(c))
        { if (!value.isBool()) { error = "Expected a boolean for " + key; return false; } b->setToggleState((bool)value, juce::dontSendNotification); changed = b->onClick; }
        else if (auto* b = dynamic_cast<juce::ComboBox*>(c))
        {
            int index = -1;
            for (int i = 0; i < b->getNumItems(); ++i) if (b->getItemText(i) == value.toString()) index = i;
            if (index < 0) { error = "Choose a listed option for " + key; return false; }
            b->setSelectedItemIndex(index, juce::dontSendNotification); changed = b->onChange;
        }
        else { error = "Use click for buttons."; return false; }
        if (changed) changed(); // Copy before invoking: a callback may rebuild and destroy this form.
        return true;
    }
    int preferredHeight() const { int h = 4; for (const auto& row : rows) if (row.visible) h += row.height + 4; return h + 4; }
    void resized() override
    {
        auto area = getLocalBounds().reduced(2, 4);
        const auto captionWidth = juce::jlimit(70, 140, area.getWidth() * 2 / 5);
        for (auto& row : rows)
        {
            if (!row.visible) continue;
            auto line = area.removeFromTop(row.height); area.removeFromTop(4);
            if (row.control == nullptr) { if (row.caption) row.caption->setBounds(line); continue; }
            if (row.wide) { row.control->setBounds(line.withSizeKeepingCentre(line.getWidth(), juce::jmin(line.getHeight(), 28))); continue; }
            if (row.caption) row.caption->setBounds(line.removeFromLeft(captionWidth));
            if (row.unit) row.unit->setBounds(line.removeFromRight(30).withTrimmedLeft(6));
            row.control->setBounds(line.withSizeKeepingCentre(line.getWidth(), juce::jmin(line.getHeight(), 28)));
        }
    }

private:
    struct Row
    {
        juce::String key;
        int height = 26;
        bool visible = true, wide = false;
        std::unique_ptr<juce::Label> caption, unit;
        std::unique_ptr<juce::Component> control;
    };
    Row& add(const juce::String& key, int height) { rows.emplace_back(); rows.back().key = key; rows.back().height = height; return rows.back(); }
    std::unique_ptr<juce::Label> makeLabel(const juce::String& text, juce::Colour colour, float size, bool bold)
    {
        auto label = std::make_unique<juce::Label>(juce::String(), text);
        label->setFont(juce::Font(size, bold ? juce::Font::bold : juce::Font::plain)); label->setColour(juce::Label::textColourId, colour);
        label->setMinimumHorizontalScale(0.8f); label->setBorderSize({ 1, 2, 1, 4 });
        addAndMakeVisible(*label);
        return label;
    }
    std::deque<Row> rows;
};

//==============================================================================
class CadWorkspacePanel::GroupItem final : public juce::TreeViewItem
{
public:
    explicit GroupItem(juce::String textIn) : text(std::move(textIn)) {}
    bool mightContainSubItems() override { return getNumSubItems() > 0; }
    bool canBeSelected() const override { return false; }
    juce::String getUniqueName() const override { return text; }
    int getItemHeight() const override { return 24; }
    void paintItem(juce::Graphics& g, int w, int h) override { g.setColour(dimTextColour); g.setFont(juce::Font(13.0f)); g.drawText(text, 4, 0, w - 8, h, juce::Justification::centredLeft, true); }
private:
    juce::String text;
};

class CadWorkspacePanel::FeatureItem final : public juce::TreeViewItem
{
public:
    FeatureItem(CadWorkspacePanel& owner, const CadFeature& feature) : panel(owner), id(feature.id), name(feature.name), type(feature.type), visible(feature.visible) {}
    FeatureItem(CadWorkspacePanel& owner, juce::String idIn, juce::String nameIn, juce::String typeIn) : panel(owner), id(std::move(idIn)), name(std::move(nameIn)), type(std::move(typeIn)), visible(true) {}
    bool mightContainSubItems() override { return type=="sketch" && getNumSubItems()>0; }
    int getItemHeight() const override { return 26; }
    juce::String getUniqueName() const override { return id; }
    const juce::String& featureId() const { return id; }
    void paintItem(juce::Graphics& g, int w, int h) override
    {
        const auto highlight = panel.colourFor(id);
        if (isSelected() || highlight != juce::Colour()) { g.setColour(juce::Colour(0xff22313a)); g.fillRoundedRectangle(1.0f, 1.0f, (float) w - 2.0f, (float) h - 2.0f, 4.0f); }
        g.setColour(highlight != juce::Colour() ? highlight : (visible ? textColour : dimTextColour.withAlpha(0.8f)));
        g.setFont(juce::Font(14.0f));
        g.drawText(name, 8, 0, w - 66, h, juce::Justification::centredLeft, true);
        g.setColour(dimTextColour); g.setFont(juce::Font(11.5f));
        if(hasEye()){
            const bool on=type=="sketch"?panel.sketchShown(id):panel.isReference(id)?panel.referenceVisible(id):panel.sketchReferenceShown(id);
            const auto eye=juce::Rectangle<float>((float)w-23,h*.5f-5,18,10);g.setColour(on?accentColour:dimTextColour);g.drawEllipse(eye,1.3f);g.fillEllipse(eye.getCentreX()-2,eye.getCentreY()-2,4,4);if(!on)g.drawLine(eye.getX(),eye.getBottom()+2,eye.getRight(),eye.getY()-2,1.5f);
            if(type!="sketch"){g.setColour(dimTextColour);g.drawText(visible?type:"hidden",w-86,0,58,h,juce::Justification::centredRight,true);}
        }else g.drawText(visible?type:"hidden",w-60,0,56,h,juce::Justification::centredRight,true);
    }
    // Sketches always have a visibility eye; while a sketch is open every other displayable item gets a
    // sketch-reference eye. The toggle runs after the click: it may rebuild the tree that owns this item.
    bool hasEye() const { return type=="sketch"||panel.isReference(id)||panel.sketchReferenceApplicable(id); }
    void itemClicked(const juce::MouseEvent& e) override { if(hasEye()&&!e.mods.isPopupMenu()&&e.x>=getItemPosition(true).getWidth()-26){panel.postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(&panel),target=id]{if(safe!=nullptr)safe->toggleVisibility(target);});return;}if (e.mods.isPopupMenu()) panel.showFeatureMenu(id); else panel.featureClicked(id); }
    void itemDoubleClicked(const juce::MouseEvent& e) override { if(hasEye()&&e.x>=getItemPosition(true).getWidth()-26)return;if (type == "sketch") {if(panel.editingSketchId.isNotEmpty()&&id!=panel.editingSketchId)panel.featureClicked(id);else panel.enterSketch(id);} }
    juce::String getTooltip() override { return (panel.isReference(id)?"Click the eye to show/hide this construction reference; right-click for actions. ":panel.editingSketchId.isNotEmpty()&&panel.sketchReferenceApplicable(id)?"Click the eye to show/hide this item as a reference in the open sketch (3D visibility is unchanged). ":type=="sketch"?"Click the eye to show/hide; double-click the name to edit. ":juce::String())+name + " (" + type + (visible ? "" : ", hidden") + ")  Right-click for actions."; }
private:
    CadWorkspacePanel& panel;
    juce::String id, name, type;
    bool visible;
};

class CadWorkspacePanel::SketchEntityItem final : public juce::TreeViewItem
{
public:
    SketchEntityItem(CadWorkspacePanel& p,const juce::String& sketch,const djehuti::cad::CadSketchEntity& entity):panel(p),sketchId(sketch),id(entity.id),label(friendlyEntity(entity.id)),tiny(entity.type=="circle"&&entity.radius<djehuti::cad::minimumSketchCircleRadius){}
    bool mightContainSubItems() override{return false;}
    int getItemHeight() const override{return 25;}
    juce::String getUniqueName() const override{return id;}
    void paintItem(juce::Graphics& g,int w,int h) override
    {
        if(isSelected()){g.setColour(juce::Colour(0xff29534e));g.fillRect(0,0,w,h);}
        g.setColour(tiny?juce::Colour(0xffffcf85):textColour);g.setFont(juce::Font(13));g.drawText(label,6,0,w-12,h,juce::Justification::centredLeft,true);
    }
    juce::String getTooltip() override{return id+(tiny?" | Degenerate legacy circle; select and Delete to remove it.":" | Select to edit; Delete removes geometry; Shift-click adds or removes entities.");}
    void itemClicked(const juce::MouseEvent& e) override
    {
        // TreeViewItem receives a row-relative position, but JUCE retains the original event
        // component and mouse-down position. The latter converts correctly through any dock/peer.
        if(e.mods.isPopupMenu())
        {
            const auto screen=e.getNumberOfClicks()==0 ? panel.tree.localPointToGlobal(getItemPosition(true).getCentre()) : e.getMouseDownScreenPosition();
            panel.showSketchEntityMenu(sketchId,id,screen);
        }
        else panel.sketchEntityClicked(sketchId,id,e.mods.isShiftDown());
    }
    void itemSelectionChanged(bool selected) override
    {
        if(!selected||panel.updatingTree)return;
        // JUCE changes tree selection before itemClicked. Defer keyboard/accessibility
        // selection so Shift-click can preserve the existing two-entity selection.
        const auto instance=panel.service->document().documentInstance();
        juce::MessageManager::callAsync([safe=juce::Component::SafePointer<CadWorkspacePanel>(&panel),sketch=sketchId,entity=id,instance]
        {
            if(safe==nullptr||safe->service->document().documentInstance()!=instance)return;
            const auto it=safe->entityTreeItems.find(sketch+"/"+entity);
            if(it!=safe->entityTreeItems.end()&&it->second->isSelected()&&!safe->sketchSelection.contains(entity))safe->sketchEntityClicked(sketch,entity,false);
        });
    }
    CadWorkspacePanel& panel;juce::String sketchId,id,label;bool tiny=false;
};

//==============================================================================
// Large sketch drawing surface in plane coordinates (millimetres) with zoom, pan, previews and snapping.
class CadWorkspacePanel::SketchCanvas final : public juce::Component
{
public:
    using Point=juce::Point<double>;
#include "CadSketchCanvasEditing.inc"
#include "CadSketchConstraintGlyphs.inc"
#include "CadSketchDimensionGlyphs.inc"
    friend bool runAdvancedSketchCheck(juce::var&);
    friend bool runSketchToolboxCheck(juce::var&);
    friend bool runSketchUsabilityCheck(juce::var&);
    friend bool runCadWorkflowUiCheck(juce::var&);
    explicit SketchCanvas(CadWorkspacePanel& ownerIn) : owner(ownerIn) { setWantsKeyboardFocus(true); }
    void setSketch(const juce::String& id) { if(id!=sketchId)owner.sketchSelection.clear(); owner.pickingSymmetryCentre=false;sketchId = id; gestureActive = false; needsFit = true; if (getWidth() > 0) fitToContent(); repaint(); }
    void setSelection(const juce::String& first, const juce::String& second) { selectedEntity = first; secondEntity = second; repaint(); }
    juce::String tool() const { return mode; }
    void setTool(const juce::String& next) { cancelGesture(); mode = next; setMouseCursor(mode == "select" ? juce::MouseCursor::NormalCursor : juce::MouseCursor::CrosshairCursor); repaint(); }
    bool escape()
    {
        if(mode=="cursor"){setTool("select");owner.updateFloatingTools();owner.setMessage("Cursor placement cancelled.",0);return true;}
        if(owner.pickingSymmetryCentre){owner.pickingSymmetryCentre=false;repaint();return true;}
        if (hasActiveGesture()) { cancelGesture(); owner.setMessage("Gesture cancelled; committed sketch geometry is unchanged.", 0); return true; }
        if (mode != "select") { owner.setSketchTool("select"); return true; }
        if (selectedEntity.isNotEmpty()) { owner.selectSketchEntity({}, false); return true; }
        return false;
    }
    bool hasActiveGesture() const { return gestureActive || pointDragActive || primitiveActive || transformAnchor || !pending.empty(); }
    // Arc and Spline are click-click tools: the points picked so far (and what each snapped to) wait here until the shape is complete.
    void finishSpline()
    {
        if (mode != "spline" || pending.size() < 2) { pending.clear(); pendingTargets.clear(); repaint(); return; }
        std::vector<std::pair<double, double>> points; for (const auto& p : pending) points.push_back({ p.x, p.y });
        juce::String id, error;
        const bool ok = owner.service->document().addSketchSpline(sketchId, points, id, error, pendingTargets[0], pendingTargets[pendingTargets.size() - 1]);
        pending.clear(); pendingTargets.clear();
        if (ok) owner.sketchGeometryAdded(mode, id); else owner.showError(error);
        repaint();
    }
    void clickTool(const juce::MouseEvent& e) { const auto snap = nearestSnap(fromPoint(e.position)); clickAt(snap.point, snap.target, e.getNumberOfClicks()); }
    void clickAt(Point p, const juce::String& target, int clicks)
    {
        juce::String id, error;
        if (mode == "point")
        {
            if (owner.service->addSketchPoint(sketchId, p.x, p.y, id, error)) owner.sketchGeometryAdded(mode, id); else owner.showError(error);
            repaint(); return;
        }
        if (mode == "spline" && clicks >= 2 && !pending.empty()) { finishSpline(); return; }   // the first click of a double-click already added the point
        pending.push_back(p); pendingTargets.add(target); current = p;
        if (mode == "arc" && pending.size() == 3)
        {
            // Start, end, then a point on the arc.
            const bool ok = owner.service->document().addSketchArcThrough(sketchId, pending[0].x, pending[0].y, pending[2].x, pending[2].y, pending[1].x, pending[1].y, id, error, pendingTargets[0], pendingTargets[1]);
            pending.clear(); pendingTargets.clear();
            if (ok) owner.sketchGeometryAdded(mode, id); else owner.showError(error);
        }
        repaint();
    }
    void cancelGesture() { pending.clear();pendingTargets.clear();primitiveActive=false;transformAnchor=false;lasso.clear();directionDegrees=std::numeric_limits<double>::quiet_NaN(); owner.pickingSymmetryCentre=false;gestureActive = false; panning = false; pointDragActive = false; dragRef.clear(); snapTarget.clear();lastSnap={}; repaint(); }
    void fitToContent()
    {
        needsFit = false;
        double minX = 0, minY = 0, maxX = 0, maxY = 0; bool found = false;
        auto include = [&](double x, double y) { if (!found) { minX = maxX = x; minY = maxY = y; found = true; } else { minX = std::min(minX, x); maxX = std::max(maxX, x); minY = std::min(minY, y); maxY = std::max(maxY, y); } };
        if (const auto* sketch = owner.service->document().findSketch(sketchId))
            for (const auto& e : sketch->entities)
            {
                if (e.type == "circle") { include(e.x1 - e.radius, e.y1 - e.radius); include(e.x1 + e.radius, e.y1 + e.radius); }
                else if(e.type=="ellipse"||e.type=="arc"||e.type=="spline"||e.type=="point"){for(const auto& p:djehuti::cad::sketch_edit::outline(e))include(p.x,p.y);}
                else { include(e.x1, e.y1); include(e.x2, e.y2); if (e.type == "bezier") { include(e.cx1, e.cy1); include(e.cx2, e.cy2); } }
            }
        ensureReferences();const auto referenceBounds=referenceScene.referenceBounds();if(!referenceBounds.isEmpty()){include(referenceBounds.getX(),referenceBounds.getY());include(referenceBounds.getRight(),referenceBounds.getBottom());}
        if (!found) { minX = minY = -50.0; maxX = maxY = 50.0; }
        const auto span = std::max({ maxX - minX, maxY - minY, 10.0 });
        centre = { (minX + maxX) * 0.5, (minY + maxY) * 0.5 };
        scale = juce::jlimit(0.05, 400.0, 0.75 * std::max(1, std::min(getWidth(), getHeight())) / span);
        repaint();
    }
    // A new sketch is framed on its (empty) content, so references chosen afterwards can lie outside the view. When none of them is in view,
    // frame the content again with them included, exactly as reopening the sketch does; a view that already shows some is left alone.
    bool referencesInView() const
    {
        ensureReferences(); const auto b = referenceScene.referenceBounds();
        if (b.isEmpty() || getWidth() <= 0 || scale <= 0.0) return false;
        const double halfW = getWidth() / scale * 0.5, halfH = getHeight() / scale * 0.5;
        return juce::Rectangle<double>(centre.x - halfW, centre.y - halfH, 2.0 * halfW, 2.0 * halfH).intersects(b.expanded(0.01));   // a single line has no area
    }
    juce::String viewDescription() const
    {
        ensureReferences(); const auto b = referenceScene.referenceBounds();
        return "canvas " + juce::String(getWidth()) + "x" + juce::String(getHeight()) + ", centre " + juce::String(centre.x, 1) + "," + juce::String(centre.y, 1) + ", scale " + juce::String(scale, 3) + ", reference bounds " + b.toString();
    }
    void revealReferences()
    {
        ensureReferences(); if (referenceScene.referenceBounds().isEmpty() || getWidth() <= 0) return;
        if (!referencesInView()) fitToContent();
    }
    void resized() override { if (needsFit && getWidth() > 0) fitToContent(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff0b1014));
        const auto* sketch = owner.service->document().findSketch(sketchId);
        const auto plane = sketch != nullptr ? (sketch->onFace() ? juce::String("UV") : sketch->plane) : juce::String("XY");
        const auto step = gridStep();
        const auto bottomLeft = fromPoint({ 0.0f, (float) getHeight() }), topRight = fromPoint({ (float) getWidth(), 0.0f });
        for (auto i = std::floor(bottomLeft.x / step); i * step <= topRight.x; i += 1.0)
        {
            g.setColour(std::fmod(std::abs(i), 5.0) < 0.5 ? juce::Colour(0xff1d2e35) : juce::Colour(0xff142026));
            g.drawVerticalLine(juce::roundToInt(toPoint(i * step, 0).x), 0.0f, (float) getHeight());
        }
        for (auto i = std::floor(bottomLeft.y / step); i * step <= topRight.y; i += 1.0)
        {
            g.setColour(std::fmod(std::abs(i), 5.0) < 0.5 ? juce::Colour(0xff1d2e35) : juce::Colour(0xff142026));
            g.drawHorizontalLine(juce::roundToInt(toPoint(0, i * step).y), 0.0f, (float) getWidth());
        }
        const auto origin = toPoint(0, 0);
        g.setColour(juce::Colour(0xffc0605a)); g.drawHorizontalLine(juce::roundToInt(origin.y), 0.0f, (float) getWidth());
        g.setColour(juce::Colour(0xff5aa06a)); g.drawVerticalLine(juce::roundToInt(origin.x), 0.0f, (float) getHeight());
        g.setFont(juce::Font(12.0f));
        g.setColour(juce::Colour(0xffc0605a)); g.drawText(plane.substring(0, 1), getWidth() - 24, juce::roundToInt(origin.y) - 18, 20, 16, juce::Justification::centred);
        g.setColour(juce::Colour(0xff5aa06a)); g.drawText(plane.substring(1, 2), juce::roundToInt(origin.x) + 4, 4, 20, 16, juce::Justification::centredLeft);

        ensureReferences();referenceScene.paint(g,juce::AffineTransform((float)scale,0,(float)(getWidth()*.5-centre.x*scale),0,(float)-scale,(float)(getHeight()*.5+centre.y*scale)),scale,owner.referenceOpacity,owner.selectedReference,lastSnap);
        if (sketch != nullptr)
        {
            // While a vertex or handle is dragged the canvas shows the moved geometry; the document changes once, on release.
            refreshConstraintCache();
            auto entities = pointDragActive ? draggedEntities(*sketch) : sketch->entities;
            if(primitiveActive){if(primitiveGroup.isEmpty()){for(auto& entity:entities)if(entity.id==primitiveEntity.id)entity=primitivePreview;}else djehuti::cad::sketch_edit::resizeRectangle(entities,primitiveGroup,primitivePoint,primitiveHandle);}
            if(pointDragActive){auto preview=*sketch;std::erase_if(entities,[](const auto& e){return e.mirrorOwner.isNotEmpty();});preview.entities=entities;for(const auto& m:preview.mirrors){juce::String error;const auto copies=djehuti::cad::reflectedSketchEntities(preview,m,error);preview.entities.insert(preview.entities.end(),copies.begin(),copies.end());}entities=preview.entities;}
            if(sketch->symmetryMode!="off"){const auto p=toPoint(sketch->symmetryX,sketch->symmetryY);g.setColour(juce::Colour(0xffb793d8).withAlpha(.4f));const float dash[]{5,6};if(sketch->symmetryMode!="vertical")g.drawDashedLine(juce::Line<float>(0,p.y,(float)getWidth(),p.y),dash,2);if(sketch->symmetryMode!="horizontal")g.drawDashedLine(juce::Line<float>(p.x,0,p.x,(float)getHeight()),dash,2);}

            for (const auto& entity : entities)
            {
                g.setColour(owner.sketchSelection.contains(entity.id) ? selectedColour : entity.id == secondEntity ? juce::Colour(0xffc39bff) : tint(entity.id, juce::Colour(0xff78dcca)));
                const auto thickness = owner.sketchSelection.contains(entity.id) || entity.id == secondEntity ? 3.0f : 2.0f;
                if(entity.type=="ellipse"||entity.type=="arc"||entity.type=="spline"||entity.type=="point") {juce::Path path;const auto points=djehuti::cad::sketch_edit::outline(entity);path.startNewSubPath(toPoint(points[0].x,points[0].y));for(size_t i=1;i<points.size();++i)path.lineTo(toPoint(points[i].x,points[i].y));if(entity.construction){juce::Path dashed;const float dash[]{5,5};juce::PathStrokeType(thickness).createDashedStroke(dashed,path,dash,2);g.fillPath(dashed);}else g.strokePath(path,juce::PathStrokeType(thickness));if(entity.type=="point"){const auto c=toPoint(entity.x1,entity.y1);g.drawEllipse(c.x-4,c.y-4,8,8,1.5f);}}
                else if (entity.type == "circle") { const auto c = toPoint(entity.x1, entity.y1); const auto r = (float) (entity.radius * scale); g.drawEllipse(c.x - r, c.y - r, r * 2.0f, r * 2.0f, thickness); }
                else if (entity.type == "bezier") g.strokePath(curvePath(entity), juce::PathStrokeType(thickness));
                else { const auto a = toPoint(entity.x1, entity.y1), b = toPoint(entity.x2, entity.y2);if(entity.construction){const float dash[]{5,5};g.drawDashedLine(juce::Line<float>(a,b),dash,2,thickness);}else g.drawLine(a.x, a.y, b.x, b.y, thickness); }
            }
            // Handles of the selected curve: thin lines from each endpoint to its square control point.
            for (const auto& entity : entities)
                if (entity.type == "bezier" && entity.id == selectedEntity)
                    for (const auto& [px, py, cx, cy, ref] : { std::tuple<double, double, double, double, juce::String> { entity.x1, entity.y1, entity.cx1, entity.cy1, entity.id + ":c1" }, { entity.x2, entity.y2, entity.cx2, entity.cy2, entity.id + ":c2" } })
                    {
                        const auto a = toPoint(px, py), c = toPoint(cx, cy);
                        g.setColour(juce::Colour(0xffb0c4cc)); g.drawLine(a.x, a.y, c.x, c.y, 1.0f);
                        const bool hot = ref == hoverRef || (pointDragActive && ref == dragRef);
                        g.setColour(hot ? juce::Colour(0xffffdf7e) : juce::Colour(0xffe8f0f2));
                        g.fillRect(c.x - (hot ? 5.0f : 4.0f), c.y - (hot ? 5.0f : 4.0f), hot ? 10.0f : 8.0f, hot ? 10.0f : 8.0f);
                    }
            // Endpoints of the selected entity as small dots; the selected vertex filled; the hovered one ringed.
            for(const auto& entity:entities)if(owner.sketchSelection.contains(entity.id))
            {g.setColour(selectedColour);if(entity.type=="circle"||entity.type=="ellipse")for(int i=0;i<4;++i){const auto p=djehuti::cad::sketch_edit::ellipsePoint(entity,i*juce::MathConstants<double>::halfPi);const auto pixel=toPoint(p.x,p.y);g.fillRect(pixel.x-4,pixel.y-4,8.f,8.f);}else if(entity.groupId.isNotEmpty()){const auto pixel=toPoint((entity.x1+entity.x2)*.5,(entity.y1+entity.y2)*.5);g.fillRect(pixel.x-3,pixel.y-3,6.f,6.f);}}
            for (const auto& entity : entities)
                if (entity.id == selectedEntity && entity.type != "circle" && entity.type != "ellipse" && entity.type != "point")
                    for (const auto& [px, py, ref] : { std::tuple<double, double, juce::String> { entity.x1, entity.y1, entity.id + ":p1" }, { entity.x2, entity.y2, entity.id + ":p2" } })
                    {
                        const auto p = toPoint(px, py);
                        const bool picked = ref == selectedPoint || owner.sketchVertexRefs.contains(ref);
                        g.setColour(picked ? juce::Colour(0xffff9f43) : selectedColour);
                        const auto r = picked ? 5.0f : 3.0f;
                        g.fillEllipse(p.x - r, p.y - r, r * 2.0f, r * 2.0f);
                    }
            if (hoverRef.isNotEmpty() && !hoverRef.endsWith(":c1") && !hoverRef.endsWith(":c2") && !gestureActive)
            {
                const auto p = toPoint(hoverPoint.x, hoverPoint.y);
                g.setColour(juce::Colour(0xffffdf7e)); g.drawEllipse(p.x - 7.0f, p.y - 7.0f, 14.0f, 14.0f, 2.0f);
            }
        }

        if (sketch != nullptr) { paintConstraints(g, pointDragActive ? draggedEntities(*sketch) : sketch->entities); paintDimensions(g, pointDragActive ? draggedEntities(*sketch) : sketch->entities); }
        paintEditing(g);
        if (!pending.empty() && (mode == "arc" || mode == "spline"))
        {
            g.setColour(juce::Colour(0xffffdf7e)); juce::Path path; path.startNewSubPath(toPoint(pending[0].x, pending[0].y));
            if (mode == "arc" && pending.size() == 2)
            {
                djehuti::cad::CadSketchEntity preview; double cx = 0, cy = 0;
                if (djehuti::cad::sketchgeom::circleThrough(pending[0].x, pending[0].y, current.x, current.y, pending[1].x, pending[1].y, cx, cy))
                {
                    const double a0 = std::atan2(pending[0].y - cy, pending[0].x - cx), am = std::atan2(current.y - cy, current.x - cx), a1 = std::atan2(pending[1].y - cy, pending[1].x - cx), r = std::hypot(pending[0].x - cx, pending[0].y - cy);
                    const auto norm = [](double v) { while (v < 0) v += 2 * juce::MathConstants<double>::pi; while (v >= 2 * juce::MathConstants<double>::pi) v -= 2 * juce::MathConstants<double>::pi; return v; };
                    const bool forward = norm(am - a0) < norm(a1 - a0); const double sweep = forward ? norm(a1 - a0) : -(2 * juce::MathConstants<double>::pi - norm(a1 - a0));
                    for (int k = 0; k <= 48; ++k) path.lineTo(toPoint(cx + r * std::cos(a0 + sweep * k / 48.0), cy + r * std::sin(a0 + sweep * k / 48.0)));
                }
                else path.lineTo(toPoint(pending[1].x, pending[1].y));
            }
            else
            {
                for (size_t i = 1; i < pending.size(); ++i) path.lineTo(toPoint(pending[i].x, pending[i].y));
                if (hasCursor) path.lineTo(toPoint(current.x, current.y));
            }
            g.strokePath(path, juce::PathStrokeType(1.5f));
            for (const auto& q : pending) { const auto s = toPoint(q.x, q.y); g.fillEllipse(s.x - 3, s.y - 3, 6, 6); }
        }
        if (gestureActive && !mode.endsWith("_select") && mode != "select")
        {
            const auto a = toPoint(start.x, start.y), b = toPoint(current.x, current.y);
            g.setColour(juce::Colour(0xffffdf7e));
            juce::String readout;
            if (mode == "rectangle") { g.drawRect(juce::Rectangle<float>(a, b), 1.5f); readout = juce::String(std::abs(current.x - start.x), 2) + " x " + juce::String(std::abs(current.y - start.y), 2) + " mm"; }
            else if(mode=="ellipse"){g.drawEllipse(a.x-std::abs(b.x-a.x),a.y-std::abs(b.y-a.y),2*std::abs(b.x-a.x),2*std::abs(b.y-a.y),1.5f);}
            else if (mode == "circle") { const auto r = (float) (std::hypot(current.x - start.x, current.y - start.y) * scale); g.drawEllipse(a.x - r, a.y - r, r * 2.0f, r * 2.0f, 1.5f); g.drawLine(a.x, a.y, b.x, b.y, 1.0f); readout = "R " + juce::String(std::hypot(current.x - start.x, current.y - start.y), 2) + " mm"; }
            else if (mode == "polygon")
            {
                const double radius = std::hypot(current.x - start.x, current.y - start.y), turn = std::atan2(current.y - start.y, current.x - start.x); juce::Path path;
                for (int k = 0; k <= owner.polygonSides; ++k) { const auto q = toPoint(start.x + radius * std::cos(turn + 2.0 * juce::MathConstants<double>::pi * k / owner.polygonSides), start.y + radius * std::sin(turn + 2.0 * juce::MathConstants<double>::pi * k / owner.polygonSides)); if (k == 0) path.startNewSubPath(q); else path.lineTo(q); }
                g.strokePath(path, juce::PathStrokeType(1.5f)); readout = juce::String(owner.polygonSides) + " sides, R " + juce::String(radius, 2) + " mm";
            }
            else if (mode == "slot")
            {
                const auto half = (float) (owner.slotWidth * 0.5 * scale); g.drawLine(a.x, a.y, b.x, b.y, 1.0f); g.drawEllipse(a.x - half, a.y - half, half * 2, half * 2, 1.5f); g.drawEllipse(b.x - half, b.y - half, half * 2, half * 2, 1.5f);
                readout = "Slot " + juce::String(std::hypot(current.x - start.x, current.y - start.y), 2) + " x " + juce::String(owner.slotWidth, 2) + " mm";
            }
            else if (mode == "curve") { g.strokePath(curvePath(defaultCurve(start, current)), juce::PathStrokeType(1.5f)); readout = "Curve, chord " + juce::String(std::hypot(current.x - start.x, current.y - start.y), 2) + " mm"; }
            else { g.drawLine(a.x, a.y, b.x, b.y, 1.5f); readout = "L " + juce::String(std::hypot(current.x - start.x, current.y - start.y), 2) + " mm | " + juce::String(std::atan2(current.y-start.y,current.x-start.x)*180/juce::MathConstants<double>::pi,2) + " deg"; }
            if(sketch&&sketch->symmetryMode!="off")
            {
                djehuti::cad::CadSketch preview;djehuti::cad::CadSketchEntity e;e.id="preview";e.type=mode=="curve"?"bezier":mode=="circle"?"circle":"line";e.x1=start.x;e.y1=start.y;e.x2=current.x;e.y2=current.y;
                if(mode=="curve")e=defaultCurve(start,current);if(mode=="circle")e.radius=std::hypot(current.x-start.x,current.y-start.y);
                if(mode=="rectangle"){const double xs[]{start.x,current.x,current.x,start.x},ys[]{start.y,start.y,current.y,current.y};for(int i=0;i<4;++i){e.id="p"+juce::String(i);e.x1=xs[i];e.y1=ys[i];e.x2=xs[(i+1)%4];e.y2=ys[(i+1)%4];preview.entities.push_back(e);}}
                else {e.id="preview";preview.entities.push_back(e);}
                djehuti::cad::CadSketchMirror mirror;mirror.id="preview";mirror.axis=sketch->symmetryMode;mirror.cx=sketch->symmetryX;mirror.cy=sketch->symmetryY;for(const auto& entity:preview.entities)mirror.sources.add(entity.id);juce::String error;
                for(const auto& entity:djehuti::cad::reflectedSketchEntities(preview,mirror,error))
                {if(entity.type=="circle"){const auto p=toPoint(entity.x1,entity.y1);const auto r=(float)(entity.radius*scale);g.drawEllipse(p.x-r,p.y-r,r*2,r*2,1.5f);}else if(entity.type=="bezier")g.strokePath(curvePath(entity),juce::PathStrokeType(1.5f));else{const auto p=toPoint(entity.x1,entity.y1),q=toPoint(entity.x2,entity.y2);g.drawLine(p.x,p.y,q.x,q.y,1.5f);}}
            }
            g.setFont(juce::Font(13.0f)); g.drawText(readout, juce::roundToInt(b.x) + 12, juce::roundToInt(b.y) + 6, 160, 18, juce::Justification::centredLeft);
        }
        if(lastSnap.found)
        {
            g.setColour(juce::Colour(0xffffdf7e));const auto p=toPoint(lastSnap.point.x,lastSnap.point.y);
            if(lastSnap.type=="vertex")g.drawRect(p.x-4,p.y-4,8.f,8.f,1.8f);
            else if(lastSnap.type=="midpoint"){juce::Path marker;marker.addTriangle(p.x,p.y-6,p.x-6,p.y+5,p.x+6,p.y+5);g.strokePath(marker,juce::PathStrokeType(1.8f));}
            else if(lastSnap.type=="intersection"){g.drawLine(p.x-5,p.y-5,p.x+5,p.y+5,1.8f);g.drawLine(p.x-5,p.y+5,p.x+5,p.y-5,1.8f);}
            else{g.drawEllipse(p.x-5,p.y-5,10,10,1.8f);if(lastSnap.type=="center"||lastSnap.type=="grid"){g.drawLine(p.x-8,p.y,p.x+8,p.y,1);g.drawLine(p.x,p.y-8,p.x,p.y+8,1);}}
            g.setFont(juce::Font(12.f));const auto label=lastSnap.type.substring(0,1).toUpperCase()+lastSnap.type.substring(1)+(lastSnap.reference?" (reference)":"");g.drawText(label,juce::jlimit(2,juce::jmax(2,getWidth()-150),(int)p.x+10),juce::jlimit(2,juce::jmax(2,getHeight()-18),(int)p.y-20),148,17,juce::Justification::left);
        }

        paintConstruction(g);
        g.setColour(dimTextColour); g.setFont(juce::Font(12.5f));
        g.drawText(plane + " plane  |  grid " + juce::String(step, step < 1.0 ? 1 : 0) + " mm  |  wheel zooms, right-drag pans", 10, getHeight() - 24, getWidth() - 220, 18, juce::Justification::centredLeft);
        if (hasCursor) g.drawText(plane.substring(0, 1) + " " + juce::String(cursor.x, 2) + "   " + plane.substring(1, 2) + " " + juce::String(cursor.y, 2) + " mm", getWidth() - 210, getHeight() - 24, 200, 18, juce::Justification::centredRight);
    }

    // Construction references and the working cursor, projected onto this sketch plane. Items off the plane are dimmed;
    // only references on the plane take part in snapping.
    void paintConstruction(juce::Graphics& g) const
    {
        const auto& doc = owner.service->document(); djehuti::cad::CadSketchFrame frame;
        if (!doc.sketchFrame(sketchId, frame)) return;
        const auto normal = frame.u.Crossed(frame.v);
        const auto local = [&](double x, double y, double z) { const gp_Vec d(frame.origin, gp_Pnt(x, y, z)); return std::array<double, 3> { d.Dot(gp_Vec(frame.u)), d.Dot(gp_Vec(frame.v)), d.Dot(gp_Vec(normal)) }; };
        for (const auto& r : doc.constructionData())
        {
            if (!r.visible) continue;
            const auto resolved = doc.resolveConstruction(r.id); if (!resolved.ok) continue;
            const auto p = local(resolved.world.x, resolved.world.y, resolved.world.z); const bool onPlane = std::abs(p[2]) < 1.0e-4;
            const juce::uint32 argb = r.kind == "point" ? 0xffffc34d : r.kind == "axis" ? 0xffe070ff : r.kind == "plane" ? 0xff4dd8ff : 0xfff2f2f2;
            const auto c = toPoint(p[0], p[1]); g.setColour(juce::Colour(argb).withAlpha(onPlane ? 1.0f : 0.45f));
            g.drawEllipse(c.x - 5, c.y - 5, 10, 10, 1.6f); g.drawLine(c.x - 8, c.y, c.x + 8, c.y, 1.2f); g.drawLine(c.x, c.y - 8, c.x, c.y + 8, 1.2f);
            if (r.kind != "point")
            {
                const auto z = gp_Dir(0, 0, 1).Transformed(resolved.world.toTrsf()); const double du = gp_Vec(z).Dot(gp_Vec(frame.u)), dv = gp_Vec(z).Dot(gp_Vec(frame.v)), n = std::hypot(du, dv);
                if (n > 1.0e-6) { const auto tip = toPoint(p[0] + du / n * 44.0 / scale, p[1] + dv / n * 44.0 / scale); g.drawLine(c.x, c.y, tip.x, tip.y, 1.6f); }
            }
            g.setFont(juce::Font(12.0f)); g.drawText(r.name + (onPlane ? juce::String() : juce::String(" (off plane)")), (int) c.x + 9, (int) c.y - 20, 190, 14, juce::Justification::left, false);
        }
        if (owner.cursorShown)
        {
            const auto c3 = local(owner.cursorWorld[0], owner.cursorWorld[1], owner.cursorWorld[2]); const auto c = toPoint(c3[0], c3[1]); const bool onPlane = std::abs(c3[2]) < 1.0e-4;
            g.setColour(juce::Colour(0xffff3b3b).withAlpha(onPlane ? 1.0f : 0.5f)); g.drawEllipse(c.x - 9, c.y - 9, 18, 18, 2.0f);
            g.drawLine(c.x - 20, c.y, c.x - 6, c.y, 2.0f); g.drawLine(c.x + 6, c.y, c.x + 20, c.y, 2.0f); g.drawLine(c.x, c.y - 20, c.x, c.y - 6, 2.0f); g.drawLine(c.x, c.y + 6, c.x, c.y + 20, 2.0f);
            g.setFont(juce::Font(12.0f)); g.drawText(onPlane ? juce::String("3D cursor") : "3D cursor (" + juce::String(c3[2], 2) + " mm off plane)", (int) c.x + 14, (int) c.y + 12, 200, 14, juce::Justification::left, false);
        }
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        if (e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown()) { panning = true; panMoved=false; panPress=panStart=e.position; return; }
        if(owner.pickingSymmetryCentre){const auto p=nearestSnap(fromPoint(e.position)).point;auto* v=new juce::DynamicObject();v->setProperty("operation","configure");v->setProperty("x",p.x);v->setProperty("y",p.y);owner.pickingSymmetryCentre=false;owner.symmetryOperation(v);referenceClicked=true;return;}
        if(mode=="cursor"){const auto snap=nearestSnap(fromPoint(e.position));referenceClicked=true;owner.placeCursorFromSketch(snap.point.x,snap.point.y,snap.target);return;}
        const auto point=fromPoint(e.position);
        if(mode=="point"||mode=="arc"||mode=="spline"){clickTool(e);return;}
        if(mode=="paste"){if(clipboard.isVoid()){owner.showError("Copy a sketch selection first.");return;}auto parameters=values({{"x",point.x-clipboardAnchor.x},{"y",point.y-clipboardAnchor.y}});parameters.getDynamicObject()->setProperty("clipboard",clipboard);edit("paste",parameters);return;}
        if(mode=="split"){const auto hit=entityAt(point);if(hit.isNotEmpty())edit("split",values({{"x",point.x},{"y",point.y}}),{hit});return;}
        if(mode=="rotate"||mode=="mirror")
        {if(!transformAnchor){start=point;transformAnchor=true;transformDragged=false;dragPress=e.position;repaint();return;}if(mode=="rotate"){const auto angle=std::atan2(point.y-start.y,point.x-start.x)*180/juce::MathConstants<double>::pi;edit("rotate",values({{"x",start.x},{"y",start.y},{"angle",angle}}));}else edit("mirror",values({{"ax",start.x},{"ay",start.y},{"bx",point.x},{"by",point.y}}));transformAnchor=false;return;}
        if(mode=="box_select"||mode=="circle_select"||mode=="freehand_select"){start=current=point;lasso={e.position};gestureActive=true;return;}
        if(mode=="multi_select"){const auto hit=entityAt(point);if(hit.isNotEmpty())owner.selectSketchEntity(hit,true);return;}
        if(mode=="select"&&!e.mods.isShiftDown()&&beginPrimitiveResize(e.position)){primitivePoint=point;primitivePreview=primitiveEntity;primitivePress=e.position;primitiveMoved=false;return;}
        if (mode == "select")
        {
            const auto glyph = constraintAtPixel(e.position);
            if (glyph.isNotEmpty())
            {
                referenceClicked = true;
                if (isDimensionChip(glyph))   // a dimension label can be dragged to reposition the annotation
                {
                    const auto d = dimensionById(glyph);
                    dimensionDrag = DimensionDrag { true, false, glyph, e.position, (double) d["labelU"], (double) d["labelV"], (double) d["labelU"], (double) d["labelV"] };
                }
                owner.selectSketchConstraint(glyph); return;
            }
            // Pressing on a hovered vertex or handle starts a point drag; it commits on release (one undo step).
            updateHover(e.position);
            if (hoverRef.isNotEmpty() && e.mods.isShiftDown() && (hoverRef.endsWith(":p1") || hoverRef.endsWith(":p2"))) { referenceClicked = true; owner.addSketchVertexToSelection(hoverRef); return; }
            if(owner.referenceSelection&&hoverRef.isEmpty()&&entityAt(fromPoint(e.position)).isEmpty())
            {ensureReferences();const auto p=fromPoint(e.position);const auto hit=referenceScene.referenceAt({p.x,p.y},8/scale);if(hit.isNotEmpty()){owner.selectedReference=hit;referenceClicked=true;owner.setMessage("Reference selected (read-only): "+hit,0);repaint();return;}}
            if (hoverRef.isNotEmpty() && !e.mods.isShiftDown()) { pointDragActive = true; dragMoved = false; dragRef = hoverRef; dragPress = e.position; dragTo = hoverPoint; }
            return;
        }
        if (mode == "line" && !owner.lineClickAndDrag && gestureActive)
        {
            updateLinePreview(e);
            if ((toPoint(current.x,current.y)-toPoint(start.x,start.y)).getDistanceFromOrigin()<3.0f) return;
            const auto endpoint=current;
            juce::String error;
            if(commitDrawing(endpoint.x,endpoint.y,snapTarget,error))
            {
                // Document refresh may reset transient state. Chain from the exact committed endpoint.
                start=current=endpoint;gestureActive=true;startConnection.clear();snapTarget.clear();
                directionDegrees=std::numeric_limits<double>::quiet_NaN();
            }
            repaint();return;
        }
        gestureActive = true; start = current = fromPoint(e.position); startConnection.clear(); snapTarget.clear();
        if (snapsEnds()) { const auto snap = nearestSnap(start); start = current = snap.point; startConnection = snap.target; snapTarget = snap.target; snapPoint = snap.point; }
        repaint();
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        updateCursor(e.position);
        if (dimensionDrag.active)
        {
            const auto delta = e.position - dimensionDrag.press;
            if (delta.getDistanceFromOrigin() >= 3.0f) dimensionDrag.moved = true;
            if (dimensionDrag.moved) { dimensionDrag.u = dimensionDrag.startU + delta.x / scale; dimensionDrag.v = dimensionDrag.startV - delta.y / scale; }
            repaint(); return;
        }
        if (panning) { panMoved=panMoved||e.position.getDistanceFrom(panPress)>=3; const auto d = e.position - panStart; panStart = e.position; centre.x -= d.x / scale; centre.y += d.y / scale; repaint(); return; }
        if(primitiveActive){primitiveMoved=primitiveMoved||e.position.getDistanceFrom(primitivePress)>=3;updatePrimitive(fromPoint(e.position));repaint();return;}
        if((mode=="rotate"||mode=="mirror")&&transformAnchor){transformDragged=transformDragged||e.position.getDistanceFrom(dragPress)>=3;repaint();return;}
        if(gestureActive&&mode.endsWith("_select")){current=fromPoint(e.position);if(mode=="freehand_select")lasso.push_back(e.position);repaint();return;}
        if (pointDragActive)
        {
            if (e.position.getDistanceFrom(dragPress) >= 3.0f) dragMoved = true;
            if (dragMoved)
            {
                const bool isHandleDrag = dragRef.endsWith(":c1") || dragRef.endsWith(":c2");
                dragTo = isHandleDrag ? fromPoint(e.position) : snapPoint;
                if(!isHandleDrag)if(const auto* sketch=owner.service->document().findSketch(sketchId))for(const auto& entity:sketch->entities)
                    if(entity.id==dragRef.upToFirstOccurrenceOf(":",false,false)&&entity.type=="line")
                        dragTo=constrainDrawing(dragRef.endsWith(":p1")?Point{entity.x2,entity.y2}:Point{entity.x1,entity.y1},dragTo,e.mods);
            }
            return;
        }
        if (!gestureActive) return;
        const auto raw = fromPoint(e.position); const auto snap = snapsEnds() ? nearestSnap(raw) : Snap { raw, {} };
        current = mode=="line"?constrainDrawing(start,snap.point,e.mods):snap.point; snapTarget = snap.target; snapPoint = current; repaint();
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (dimensionDrag.active)
        {
            const auto drag = dimensionDrag; dimensionDrag = DimensionDrag {}; referenceClicked = false;
            if (drag.moved) owner.setDimensionLabelFromCanvas(drag.id, drag.u, drag.v);
            repaint(); return;
        }
        if(primitiveActive){primitiveActive=false;if(!primitiveMoved)return;if(primitiveGroup.isEmpty())edit("resize_ellipse",values({{"rx",primitivePreview.radius},{"ry",primitivePreview.type=="ellipse"?primitivePreview.radiusY:primitivePreview.radius}}),{primitiveEntity.id});else edit("resize_rectangle",values({{"x",primitivePoint.x},{"y",primitivePoint.y},{"handle",(double)primitiveHandle}}),{primitiveEntity.id});return;}
        if(gestureActive&&mode.endsWith("_select")){current=fromPoint(e.position);gestureActive=false;finishAreaSelection(e.mods.isShiftDown()||e.mods.isCtrlDown());repaint();return;}
        if((mode=="rotate"||mode=="mirror")&&transformAnchor&&transformDragged)
        {const auto point=fromPoint(e.position);if(mode=="rotate")edit("rotate",values({{"x",start.x},{"y",start.y},{"angle",std::atan2(point.y-start.y,point.x-start.x)*180/juce::MathConstants<double>::pi}}));else edit("mirror",values({{"ax",start.x},{"ay",start.y},{"bx",point.x},{"by",point.y}}));transformAnchor=false;transformDragged=false;return;}
        if(mode=="paste"||mode=="split"||mode=="multi_select"||mode=="rotate"||mode=="mirror")return;
        if(referenceClicked){referenceClicked=false;return;}
        if (panning) { panning = false; if(e.mods.isPopupMenu()&&!panMoved)owner.showSketchEntityMenu(sketchId,entityAt(fromPoint(e.position)),e.getScreenPosition()); return; }
        if (pointDragActive)
        {
            pointDragActive = false;
            const auto ref = dragRef; dragRef.clear();
            if (dragMoved) owner.moveSketchPoint(ref, dragTo.x, dragTo.y);
            else if (ref.endsWith(":p1") || ref.endsWith(":p2")) owner.selectSketchVertex(ref);
            else owner.selectSketchEntity(ref.upToFirstOccurrenceOf(":", false, false), false);
            updateHover(e.position);
            repaint(); return;
        }
        if (mode == "select")
        {
            const auto hit = entityAt(fromPoint(e.position));
            owner.selectSketchEntity(hit, e.mods.isShiftDown() && hit.isNotEmpty());
            return;
        }
        if (mode=="line" && !owner.lineClickAndDrag) return;
        if (!gestureActive) return;
        gestureActive = false;
        const auto endSnap = snapsEnds() ? nearestSnap(fromPoint(e.position)) : Snap { fromPoint(e.position), {} };
        const auto end = mode=="line"?constrainDrawing(start,endSnap.point,e.mods):endSnap.point; snapTarget.clear();
        if ((toPoint(end.x, end.y) - toPoint(start.x, start.y)).getDistanceFromOrigin() < 3.0f) { owner.setMessage("Gesture cancelled: drag at least 3 pixels to define geometry.", 1); repaint(); return; }
        juce::String error; commitDrawing(end.x, end.y, endSnap.target, error);
    }
    bool commitDrawing(double x, double y, const juce::String& endConnection, juce::String& error)
    {
        juce::ignoreUnused(endConnection);
        const juce::Point<double> end(x, y);
        juce::String entityId; bool ok = false;
        if (mode == "rectangle") ok = owner.service->addSketchRectangle(sketchId, std::min(start.x, end.x), std::min(start.y, end.y), std::abs(end.x - start.x), std::abs(end.y - start.y), entityId, error);
        else if(mode=="ellipse"){ok=edit("ellipse",values({{"x",start.x},{"y",start.y},{"rx",std::abs(end.x-start.x)},{"ry",std::abs(end.y-start.y)}}));if(ok){repaint();return true;}error="Ellipse could not be created.";}
        else if (mode == "circle") ok = owner.service->addSketchCircle(sketchId, start.x, start.y, std::hypot(end.x - start.x, end.y - start.y), entityId, error);
        else if (mode == "line") ok = owner.service->addSketchLine(sketchId, start.x, start.y, end.x, end.y, entityId, error);
        else if (mode == "polygon")
        {
            if (owner.form != nullptr && owner.form->control("polygonSides") != nullptr) owner.polygonSides = (int) std::lround(owner.form->number("polygonSides"));
            ok = owner.service->addSketchPolygon(sketchId, start.x, start.y, owner.polygonSides, std::hypot(end.x - start.x, end.y - start.y), std::atan2(end.y - start.y, end.x - start.x) * 180.0 / juce::MathConstants<double>::pi, entityId, error);
        }
        else if (mode == "slot")
        {
            if (owner.form != nullptr && owner.form->control("slotWidth") != nullptr) owner.slotWidth = owner.form->number("slotWidth");
            ok = owner.service->addSketchSlot(sketchId, start.x, start.y, end.x, end.y, owner.slotWidth, entityId, error);
        }
        else if (mode == "curve")
        {
            const auto c = defaultCurve(start, { end.x, end.y });
            ok = owner.service->addSketchBezier(sketchId, c.x1, c.y1, c.cx1, c.cy1, c.cx2, c.cy2, c.x2, c.y2, entityId, error);
        }
        if (ok) owner.sketchGeometryAdded(mode, entityId); else owner.showError(error);
        repaint();
        return ok;
    }
    bool automateGesture(const juce::var& args, juce::String& error)
    {
        const auto phase = args.getProperty("phase", "").toString();
        if (phase == "cancel") { cancelGesture(); return true; }
        if (mode == "select") { error = "Choose Line, Rectangle, Circle or Curve first."; return false; }
        for (const auto* key : { "x", "y" })
        { const auto n = args.getProperty(key, {}); if (!(n.isInt() || n.isInt64() || n.isDouble()) || !std::isfinite((double)n)) { error = "Sketch x/y must be finite millimetre coordinates."; return false; } }
        const auto x = (double)args["x"], y = (double)args["y"];
        const auto snap = snapsEnds() ? nearestSnap({x,y}) : Snap{{x,y},{}};
        if (mode == "point" || mode == "arc" || mode == "spline")   // click-click tools: phase "click" adds a point, "finish" ends a spline
        {
            if (phase == "finish") { finishSpline(); return true; }
            if (phase != "click") { error = "Point, Arc and Spline take phase click (and finish for a spline)."; return false; }
            clickAt(snap.point, snap.target, 1); return true;
        }
        if (phase == "begin") { if (gestureActive) { error = "Finish or cancel the active gesture first."; return false; } start = current = snap.point; startConnection = snap.target; gestureActive = true; }
        else if (phase == "update" || phase == "commit")
        {
            if (!gestureActive) { error = "Begin a sketch gesture first."; return false; }
            current = snap.point;
            if (phase == "commit") { gestureActive = false; snapTarget.clear(); return commitDrawing(current.x, current.y, snap.target, error); }
        }
        else { error = "Unknown sketch phase."; return false; }
        snapTarget = snap.target; snapPoint = snap.point; repaint(); return true;
    }
    juce::var gestureState() const
    {
        auto* o = new juce::DynamicObject(); o->setProperty("active", gestureActive); o->setProperty("tool", mode);
        o->setProperty("startX", start.x); o->setProperty("startY", start.y); o->setProperty("x", current.x); o->setProperty("y", current.y);o->setProperty("snap",lastSnap.state());o->setProperty("pixelsPerMm",scale);o->setProperty("gridStep",gridStep()); return o;
    }
    void updateLinePreview(const juce::MouseEvent& e)
    {
        const auto snap=nearestSnap(fromPoint(e.position));
        current=constrainDrawing(start,snap.point,e.mods);snapTarget=snap.target;snapPoint=current;repaint();
    }
    void mouseMove(const juce::MouseEvent& e) override
    {
        updateHover(e.position);updateCursor(e.position);
        if((mode=="arc"||mode=="spline")&&!pending.empty()){current=nearestSnap(fromPoint(e.position)).point;repaint();}
        if(mode=="line" && !owner.lineClickAndDrag && gestureActive && !panning) updateLinePreview(e);
    }
    void mouseExit(const juce::MouseEvent&) override { hasCursor = false; hoverRef.clear(); repaint(); }
    // Double-click on a line (Select tool) inserts a vertex there.
    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (mode != "select" || e.mods.isRightButtonDown()) return;
        const auto p = fromPoint(e.position);
        const auto hit = entityAt(p);
        if (hit.startsWith("line-") && hoverRef.isEmpty()) owner.insertSketchVertex(hit, p.x, p.y);
    }
    void setSelectedPoint(const juce::String& ref) { selectedPoint = ref; repaint(); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const auto anchor = fromPoint(e.position);
        scale = juce::jlimit(0.05, 400.0, scale * std::exp(w.deltaY * 1.2));
        const auto moved = fromPoint(e.position);
        centre.x += anchor.x - moved.x; centre.y += anchor.y - moved.y; repaint();
    }
    bool keyPressed(const juce::KeyPress& key) override
    {
        return owner.handleSketchKey(key);
    }

private:

    struct Snap { Point point; juce::String target; };
    double gridStep() const { for (const auto s : { 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0 }) if (s * scale >= 16.0) return s; return 1000.0; }
    juce::Point<float> toPoint(double x, double y) const { return { (float) (getWidth() * 0.5 + (x - centre.x) * scale), (float) (getHeight() * 0.5 - (y - centre.y) * scale) }; }
    Point fromPoint(juce::Point<float> p) const { return { centre.x + (p.x - getWidth() * 0.5) / scale, centre.y + (getHeight() * 0.5 - p.y) / scale }; }
    void updateCursor(juce::Point<float> p) { cursor = fromPoint(p); hasCursor = true; const bool isHandleDrag = pointDragActive && (dragRef.endsWith(":c1") || dragRef.endsWith(":c2")); if(snapsEnds()||(pointDragActive && !isHandleDrag)||owner.pickingSymmetryCentre){const auto hit=nearestSnap(cursor);snapTarget=hit.target;snapPoint=hit.point;} else {snapTarget.clear(); snapPoint=cursor;} repaint(); }
    bool snapsEnds() const { return mode=="line"||mode=="curve"||mode=="rectangle"||mode=="circle"||mode=="cursor"||mode=="arc"||mode=="spline"||mode=="polygon"||mode=="slot"||mode=="point"; }
    static double bezierAt(double t, double p0, double p1, double p2, double p3) { const auto s = 1.0 - t; return s * s * s * p0 + 3 * s * s * t * p1 + 3 * s * t * t * p2 + t * t * t * p3; }
    juce::Path curvePath(const djehuti::cad::CadSketchEntity& c) const
    {
        juce::Path path; const auto a = toPoint(c.x1, c.y1), c1 = toPoint(c.cx1, c.cy1), c2 = toPoint(c.cx2, c.cy2), b = toPoint(c.x2, c.y2);
        path.startNewSubPath(a); path.cubicTo(c1, c2, b); return path;
    }
    // A new curve from a drag: control points at the thirds of the chord, lifted to one side so it is visibly curved.
    static djehuti::cad::CadSketchEntity defaultCurve(Point a, Point b)
    {
        djehuti::cad::CadSketchEntity c; c.type = "bezier";
        const auto dx = b.x - a.x, dy = b.y - a.y; const auto nx = -dy * 0.3, ny = dx * 0.3;
        c.x1 = a.x; c.y1 = a.y; c.x2 = b.x; c.y2 = b.y;
        c.cx1 = a.x + dx / 3.0 + nx; c.cy1 = a.y + dy / 3.0 + ny; c.cx2 = a.x + 2.0 * dx / 3.0 + nx; c.cy2 = a.y + 2.0 * dy / 3.0 + ny;
        return c;
    }
    static double distanceToCurve(double px, double py, const djehuti::cad::CadSketchEntity& c)
    {
        double best = std::numeric_limits<double>::max(), ax = c.x1, ay = c.y1;
        for (int k = 1; k <= 48; ++k) { const auto t = k / 48.0; const auto bx = bezierAt(t, c.x1, c.cx1, c.cx2, c.x2), by = bezierAt(t, c.y1, c.cy1, c.cy2, c.y2); best = std::min(best, distanceToSegment(px, py, ax, ay, bx, by)); ax = bx; ay = by; }
        return best;
    }
    static double distanceToEllipse(Point p,const djehuti::cad::CadSketchEntity& entity)
    {
        double best=std::numeric_limits<double>::max();const auto points=djehuti::cad::sketch_edit::outline(entity);
        for(size_t i=1;i<points.size();++i)best=std::min(best,distanceToSegment(p.x,p.y,points[i-1].x,points[i-1].y,points[i].x,points[i].y));return best;
    }
    juce::String entityAt(Point p) const
    {
        juce::String hit; double best = 8.0 / scale;
        if (const auto* sketch = owner.service->document().findSketch(sketchId))
            for (const auto& entity : sketch->entities)
            {
                const auto d = entity.type == "ellipse" || entity.type == "arc" || entity.type == "spline" || entity.type == "point" ? distanceToEllipse(p,entity) : entity.type == "circle" ? std::abs(std::hypot(p.x - entity.x1, p.y - entity.y1) - entity.radius)
                             : entity.type == "bezier" ? distanceToCurve(p.x, p.y, entity) : distanceToSegment(p.x, p.y, entity.x1, entity.y1, entity.x2, entity.y2);
                if (d < best) { best = d; hit = entity.id; }
            }
        return hit;
    }
    // The vertex or handle under the pointer (8 px, independent of zoom): endpoints of lines and curves, and the
    // handles of the selected curve. Shown before any click; drawing tools use the same rings as snap targets.
    void updateHover(juce::Point<float> position)
    {
        juce::String ref; Point at; float bestPixels = 8.0f;
        if (!pointDragActive && !gestureActive && (mode == "select" || snapsEnds()))
            if (const auto* sketch = owner.service->document().findSketch(sketchId))
                for (const auto& entity : sketch->entities)
                {
                    if ((entity.type != "line" && entity.type != "bezier")||entity.mirrorOwner.isNotEmpty()) continue;
                    std::vector<std::tuple<double, double, juce::String>> points { { entity.x1, entity.y1, entity.id + ":p1" }, { entity.x2, entity.y2, entity.id + ":p2" } };
                    if (entity.type == "bezier" && entity.id == selectedEntity && mode == "select") { points.push_back({ entity.cx1, entity.cy1, entity.id + ":c1" }); points.push_back({ entity.cx2, entity.cy2, entity.id + ":c2" }); }
                    for (const auto& [px, py, r] : points)
                    {
                        const auto pixels = toPoint(px, py).getDistanceFrom(position);
                        if (pixels < bestPixels || (pixels <= bestPixels && (r.endsWith(":c1") || r.endsWith(":c2")))) { bestPixels = pixels; ref = r; at = { px, py }; }
                    }
                }
        if (ref != hoverRef || (ref.isNotEmpty() && (at.x != hoverPoint.x || at.y != hoverPoint.y))) { hoverRef = ref; hoverPoint = at; repaint(); }
        setMouseCursor(mode != "select" ? juce::MouseCursor::CrosshairCursor : hoverRef.isNotEmpty() ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
    }
    // The sketch as it will look if the dragged point is released here: an endpoint carries every endpoint joined to
    // it (coincident constraints and same position) and its curve handle; a handle moves alone.
    std::vector<djehuti::cad::CadSketchEntity> draggedEntities(const djehuti::cad::CadSketch& sketch) const
    {
        auto entities = sketch.entities;
        const auto ref = dragRef; const auto colon = ref.indexOfChar(':');
        if (!dragMoved || colon <= 0) return entities;
        const auto id = ref.substring(0, colon), which = ref.substring(colon + 1);
        const auto px = [&](djehuti::cad::CadSketchEntity& e, const juce::String& w) -> double& { return w == "p1" ? e.x1 : w == "p2" ? e.x2 : w == "c1" ? e.cx1 : e.cx2; };
        const auto py = [&](djehuti::cad::CadSketchEntity& e, const juce::String& w) -> double& { return w == "p1" ? e.y1 : w == "p2" ? e.y2 : w == "c1" ? e.cy1 : e.cy2; };
        const auto find = [&](const juce::String& eid) -> djehuti::cad::CadSketchEntity* { for (auto& e : entities) if (e.id == eid) return &e; return nullptr; };
        if (which.startsWith("c")) { if (auto* e = find(id)) { px(*e, which) = dragTo.x; py(*e, which) = dragTo.y; } return entities; }
        juce::StringArray joined { ref };
        for (int i = 0; i < joined.size(); ++i)
        {
            const auto jc = joined[i].indexOfChar(':'); auto* e = find(joined[i].substring(0, jc)); if (e == nullptr) continue;
            const auto w = joined[i].substring(jc + 1); const auto x = px(*e, w), y = py(*e, w);
            for (const auto& c : sketch.constraints) if (c.type == "coincident") { if (c.firstEntity == joined[i]) joined.addIfNotAlreadyThere(c.secondEntity); else if (c.secondEntity == joined[i]) joined.addIfNotAlreadyThere(c.firstEntity); }
            for (const auto& o : sketch.entities) if (o.mirrorOwner.isEmpty()&&(o.type == "line" || o.type == "bezier")) { if (std::hypot(o.x1 - x, o.y1 - y) < 1.0e-7) joined.addIfNotAlreadyThere(o.id + ":p1"); if (std::hypot(o.x2 - x, o.y2 - y) < 1.0e-7) joined.addIfNotAlreadyThere(o.id + ":p2"); }
        }
        auto* origin = find(id); if (origin == nullptr) return entities;
        const auto dx = dragTo.x - px(*origin, which), dy = dragTo.y - py(*origin, which);
        for (const auto& j : joined)
        {
            const auto jc = j.indexOfChar(':'); auto* e = find(j.substring(0, jc)); if (e == nullptr) continue;
            const auto w = j.substring(jc + 1);
            px(*e, w) = dragTo.x; py(*e, w) = dragTo.y;
            if (e->type == "bezier") { const auto c = w == "p1" ? juce::String("c1") : juce::String("c2"); px(*e, c) += dx; py(*e, c) += dy; }
        }
        return entities;
    }
    static double distanceToSegment(double px,double py,double ax,double ay,double bx,double by)
    {const auto dx=bx-ax,dy=by-ay,den=dx*dx+dy*dy;const auto t=den>0?juce::jlimit(0.0,1.0,((px-ax)*dx+(py-ay)*dy)/den):0;return std::hypot(px-ax-t*dx,py-ay-t*dy);}
    Snap nearestSnap(Point candidate) const
    {
        ensureReferences();lastRaw=candidate;rawValid=true;const auto excluded=pointDragActive?dragRef.upToFirstOccurrenceOf(":",false,false):juce::String();
        lastSnap=referenceScene.snap({candidate.x,candidate.y},scale,gridStep(),*owner.snapPreferences,owner.snapReferences,excluded);
        return {{lastSnap.point.x,lastSnap.point.y},lastSnap.found?lastSnap.type+"|"+lastSnap.source+"/"+lastSnap.entity:juce::String()};
    }
    void ensureReferences() const
    {
        const auto sources=owner.referenceInputs();const auto pose=owner.motionRuntime!=nullptr?owner.motionRuntime->pose():nullptr;
        const auto& doc=owner.service->document();const auto key=sketchId+"|"+juce::String(doc.documentInstance())+"|"+juce::String(doc.revision())+"|"+juce::String(owner.referenceSerial)+"|"+juce::String(pose?pose->serial:0);
        if(referenceKey==key)return;referenceScene.rebuild(doc,sketchId,sources);referenceKey=key;
    }
public:
    juce::var probeSnap(double x,double y){const auto hit=nearestSnap({x,y});snapPoint=hit.point;snapTarget=hit.target;repaint();return lastSnap.state();}
    void referencesChanged(){referenceKey.clear();if(rawValid){const auto hit=nearestSnap(lastRaw);snapTarget=hit.target;snapPoint=hit.point;if(gestureActive)current=hit.point;}else lastSnap={};repaint();}
    juce::var referenceCacheState() const{ensureReferences();return referenceScene.state();}
    juce::var snapState() const{return lastSnap.state();}
private:

    CadWorkspacePanel& owner;
    mutable djehuti::cad::ui::SketchReferenceScene referenceScene;
    mutable juce::String referenceKey;
    mutable djehuti::cad::ui::SnapHit lastSnap;
    mutable Point lastRaw;
    mutable bool rawValid=false;
    bool referenceClicked=false;
    bool panMoved=false;juce::Point<float> panPress;
    juce::String sketchId, selectedEntity, secondEntity, mode { "select" }, snapTarget, startConnection;
    juce::String hoverRef, selectedPoint, dragRef;   // point references "<entity>:p1|p2|c1|c2"
    Point start, current, snapPoint, centre, cursor, hoverPoint, dragTo;
    juce::Point<float> panStart, dragPress;
    double scale = 4.0;
    std::vector<Point> pending; juce::StringArray pendingTargets;   // Arc and Spline picks in progress
    bool gestureActive = false, panning = false, needsFit = true, hasCursor = false, pointDragActive = false, dragMoved = false;
};

//==============================================================================
CadWorkspacePanel::~CadWorkspacePanel() { if (keyHost != nullptr) keyHost->removeKeyListener(this); stopTimer(); delete materialsManager.getComponent(); tree.setRootItem(nullptr); }

CadWorkspacePanel::CadWorkspacePanel(std::shared_ptr<djehuti::cad::CadCommandService> s) : service(std::move(s)), sketchCanvas(std::make_unique<SketchCanvas>(*this))
{
    setWantsKeyboardFocus(true);
    modeLabel.setFont(juce::Font(17.0f, juce::Font::bold)); modeLabel.setColour(juce::Label::textColourId, textColour);
    treeHeading.setText("Model", juce::dontSendNotification); treeHeading.setFont(juce::Font(14.0f, juce::Font::bold)); treeHeading.setColour(juce::Label::textColourId, textColour);
    statusLabel.setColour(juce::Label::textColourId, dimTextColour); unitsLabel.setColour(juce::Label::textColourId, dimTextColour);
    unitsLabel.setText("Millimetres  |  Right-handed XYZ", juce::dontSendNotification); unitsLabel.setJustificationType(juce::Justification::centredRight);
    taskTitle.setFont(juce::Font(17.0f, juce::Font::bold)); taskTitle.setColour(juce::Label::textColourId, textColour);
    taskInstruction.setColour(juce::Label::textColourId, dimTextColour); taskInstruction.setJustificationType(juce::Justification::topLeft); taskInstruction.setMinimumHorizontalScale(1.0f);
    messageLabel.setJustificationType(juce::Justification::topLeft); messageLabel.setMinimumHorizontalScale(1.0f);
    snapPreferences=std::make_unique<djehuti::cad::ui::SnapPreferences>();
    referenceVisibility=new juce::DynamicObject();referenceDocuments=new juce::DynamicObject();
    addAndMakeVisible(workspaceMenu);
    workspaceMenu.sections = [this]
    {
        using E = WorkspaceMenu::Entry; using S = WorkspaceMenu::Section;
        const bool sketching = editingSketchId.isNotEmpty();
        return std::vector<S> {
            { "Edit", { E{1,"Undo"}, E{2,"Redo"}, E{36,"Materials and Sheet Stock...",!sketching}, E{120,"Manufacturing Layout...",!sketching} } },
            { "Create", { E{3,"Sketch...",!sketching}, E{4,"Box...",!sketching}, E{5,"Cylinder...",!sketching}, E{68,"Gear...",!sketching}, E{69,"Gear Pair...",!sketching}, E{83,"DIN Rail...",!sketching}, E{84,"DIN Module Bottom...",!sketching}, E{85,"T-Slot Rail...",!sketching}, E{175,"Text...",!sketching}, E{78,"Insert Component...",!sketching}, E{79,"Construction Reference...",true}, E{80,"Working Cursor...",true}, E{81,"Place Cursor by Clicking",true} } },
            { "Modify", { E{77,"Move / Rotate (T)",!sketching,transformTool}, E{82,"Transform with References...",!sketching}, E{6,"Extrude...",!sketching}, E{37,"Revolve...",!sketching}, E{38,"Virtual Lathe...",!sketching}, E{7,"Cut sketch...",!sketching}, E{34,"Fillet...",!sketching}, E{39,"Chamfer...",!sketching}, E{40,"Drill Press / Hole...",!sketching}, E{41,"Mirror...",!sketching}, E{42,"Linear Pattern...",!sketching}, E{43,"Circular Pattern...",!sketching}, E{44,"Sweep...",!sketching}, E{45,"Loft...",!sketching}, E{46,"Virtual Router / Mill...",!sketching}, E{47,"Create Surface...",!sketching}, E{48,"Trim Surface...",!sketching}, E{49,"Extend Surface...",!sketching}, E{50,"Sew Surfaces...",!sketching}, E{51,"Create Solid from Shell...",!sketching}, E{52,"Thicken Surface...",!sketching}, E{8,"Subtract...",!sketching}, E{9,"Union...",!sketching}, E{10,"Intersect...",!sketching} } },
            { "Surfaces", { E{86,"Planar Surface...",!sketching},E{87,"Extruded Surface...",!sketching},E{88,"Revolved Surface...",!sketching},E{89,"Ruled Surface...",!sketching},E{90,"Trim Surface...",!sketching},E{91,"Extend Surface...",!sketching},E{92,"Split Surface...",!sketching},E{93,"Sew Surfaces...",!sketching},E{94,"Create Solid from Shell...",!sketching},E{95,"Thicken Surface...",!sketching},E{96,"Offset Surface...",!sketching},E{97,"Hollow Solid...",!sketching} } },
            { "Sketch", { E{11,"Select",sketching}, E{12,"Line",sketching}, E{13,"Rectangle",sketching}, E{14,"Circle",sketching}, E{35,"Curve",sketching}, E{15,"Constrain...",sketching}, E{16,"Fit sketch",sketching}, E{17,"Finish sketch",sketching}, E{53,"Delete selected entities",sketching&&sketchEntityId.isNotEmpty()} } },
            { "Assembly", { E{18,"Instance...",!sketching}, E{19,"Joint...",!sketching}, E{20,"Coupling...",!sketching}, E{21,"Motion link..."}, E{22,"Inverse kinematics...",!sketching}, E{26,"Check interference",!sketching}, E{27,"Clear interference",interferenceActive} } },
            { "View", { E{23,"Fit all"}, E{24,"Reset camera"}, E{25,"3D Views"}, E{180,"Exploded View..."}, E{181,"Presentation Mode (Esc exits)",!sketching,presentationMode}, E{63,"Focus Selected (Shift+F)",!sketching}, E{64,"Fly Mode (Ctrl+Shift+F)",!sketching,modelView.isFlyMode()}, E{65,"Set Orbit Point...",!sketching}, E{70,"Front view",!sketching}, E{71,"Back view",!sketching}, E{72,"Left view",!sketching}, E{73,"Right view",!sketching}, E{74,"Top view",!sketching}, E{75,"Bottom view",!sketching}, E{76,"Isometric view",!sketching}, E{66,"Show All Sketches"}, E{67,"Hide All Sketches"}, E{176,"Hide Selected (H)",!sketching}, E{177,"Show Selected",!sketching}, E{178,"Isolate Selected (hide the rest)",!sketching}, E{179,"Show All Objects",!sketching}, E{61,"Selection toolbox",true,sketching?selectionPalette->isVisible():modelSelectionPalette->isVisible()}, E{62,"Dock Selection toolbox",true,sketching?selectionPalette->isDocked():modelSelectionPalette->isDocked()}, E{54,"Sketch toolbox",true,sketchPalette->wanted()}, E{55,"Dock sketch toolbox",sketching,sketchPalette->isDocked()}, E{56,"Modify toolbar",true,modifyPalette->visiblePreference()}, E{57,"Dock Modify toolbar",!sketching,modifyPalette->isDocked()}, E{58,"Snap toolbar",true,snapPalette->visiblePreference()}, E{59,"Dock Snap toolbar",true,snapPalette->isDocked()}, E{60,"Reference geometry...",sketching}, E{30,"Floor grid",true,modelView.guideEnabled("floor")}, E{31,"World planes",true,modelView.guideEnabled("world")}, E{32,"Selected local planes",true,modelView.guideEnabled("local")}, E{33,"Joint frames and limits",true,modelView.guideEnabled("joints")} } }
        };
    };
    workspaceMenu.invoke = [this](int id)
    {
        const juce::StringArray names { "undo","redo","sketch","box","cylinder","extrude","cut","subtract","union","intersect","sketchSelect","line","rectangle","circle","constrain","fitSketch","finishSketch","instance","joint","coupling","link","ik","fit","reset","views" };
        if (id >= 1 && id <= names.size()) executeUiCommand(names[id-1]);
        else if(id>=56&&id<=60)executeUiCommand(juce::StringArray{"modifyToolbar","dockModifyToolbar","snapToolbar","dockSnapToolbar","references"}[id-56]);
        else if(id>=86&&id<=89)executeUiCommand(juce::StringArray{"surfacePlanar","surfaceExtrude","surfaceRevolve","surfaceRuled"}[id-86]);
        else if(id>=90&&id<=94)executeUiCommand(juce::StringArray{"surface_trim","surface_extend","surface_split","surface_sew","surface_solidify"}[id-90]);
        else if(id>=95&&id<=97)executeUiCommand(juce::StringArray{"surface_thicken","surface_offset","surface_hollow"}[id-95]);
        else if(id>=176&&id<=179)executeUiCommand(juce::StringArray{"hideSelected","showSelected","isolateSelected","showAllObjects"}[id-176]);
        else if(id>=63&&id<=67)executeUiCommand(juce::StringArray{"focusSelected","flyMode","orbitPoint","showAllSketches","hideAllSketches"}[id-63]);
        else if(id==61||id==62)executeUiCommand(id==61?"selectionToolbox":"dockSelectionToolbox");
        else if(id>=53&&id<=55)executeUiCommand(juce::StringArray{"deleteSketchEntities","sketchToolbox","dockSketchToolbox"}[id-53]);
        else if (id == 180) showCadExplodeDialog(service, motionRuntime);
        else if (id == 181) { juce::String ignored; setPresentation(!presentationMode, false, ignored); modelView.grabKeyboardFocus(); }
        else if (id == 26) executeUiCommand("interference");
        else if (id == 27) executeUiCommand("clearInterference");
        else if (id == 68 || id == 69) executeUiCommand(id == 68 ? "gear" : "gearPair");
        else if (id == 83 || id == 84) executeUiCommand(id == 83 ? "din_rail" : "din_bottom");
        else if (id == 85) executeUiCommand("tslot_rail");
        else if (id == 175) executeUiCommand("text");
        else if (id >= 70 && id <= 76) executeUiCommand(juce::StringArray{"viewFront","viewBack","viewLeft","viewRight","viewTop","viewBottom","viewIsometric"}[id-70]);
        else if (id == 77) executeUiCommand("transform");
        else if (id == 78) executeUiCommand("insertComponent");
        else if (id >= 79 && id <= 82) executeUiCommand(juce::StringArray{"referenceNew","cursor","cursorPlace","referenceTransform"}[id-79]);
        else if (id >= 44 && id <= 52) executeUiCommand(juce::StringArray{"sweep","loft","mill","surface","surface_trim","surface_extend","surface_sew","surface_solidify","surface_thicken"}[id-44]);
        else if (id >= 41 && id <= 43) executeUiCommand(juce::StringArray{"mirror","linearPattern","circularPattern"}[id-41]);
        else if (id == 40) executeUiCommand("hole");
        else if (id == 39) executeUiCommand("chamfer");
        else if (id == 38) executeUiCommand("lathe");
        else if (id == 37) executeUiCommand("revolve");
        else if (id == 34) executeUiCommand("fillet");
        else if (id == 35) executeUiCommand("curve");
        else if (id == 36) executeUiCommand("materials");
        else if (id == 120) executeUiCommand("layout");
        else if (id >= 30 && id <= 33) modelView.toggleGuide(juce::StringArray{"floor","world","local","joints"}[id-30]);
    };
    addAndMakeVisible(modeLabel); addAndMakeVisible(statusLabel); addAndMakeVisible(unitsLabel);

    struct ToolSpec { juce::TextButton* button; const char* tip; };
    for (const auto& spec : { ToolSpec { &sketchButton, "Create a sketch on an origin plane (XY, XZ or YZ)." }, ToolSpec { &boxButton, "Create a solid box; enter width, depth and height in Properties." },
                              ToolSpec { &cylinderButton, "Create a solid cylinder; enter radius and height in Properties." }, ToolSpec { &extrudeButton, "Select a closed sketch, then extrude its profile into a solid." }, ToolSpec { &revolveButton, "Select a closed sketch, then revolve it around a chosen axis." },
                              ToolSpec { &cutButton, "Select a closed sketch and target body, then remove the extruded profile." }, ToolSpec { &filletButton, "Select a solid and its edges, then round them with a radius." },
                              ToolSpec { &subtractButton, "Subtract a Tool body from a Target body." },
                              ToolSpec { &unionButton, "Combine two bodies into one." }, ToolSpec { &intersectButton, "Keep only the volume shared by two bodies." },
                              ToolSpec { &undoButton, "Undo the last modeling command." }, ToolSpec { &redoButton, "Redo the last undone modeling command." },
                              ToolSpec { &fitButton, "Frame all visible bodies in the model view." }, ToolSpec { &resetViewButton, "Return the model view to the default orientation." },
                              ToolSpec { &viewsButton, "Open the multi-view 3D Views workspace." }, ToolSpec { &selectToolButton, "Select sketch entities. Shift-click adds or removes entities." },
                              ToolSpec { &lineButton, "Draw connected lines with clicks (default), or choose click-and-drag in Line input. Enter/Esc ends a sequence." }, ToolSpec { &rectangleButton, "Draw rectangles: drag from corner to corner." },
                              ToolSpec { &circleButton, "Draw circles: drag from the centre outwards." }, ToolSpec { &curveButton, "Draw a cubic Bezier curve: drag from start to end, then drag its square handles to shape it." }, ToolSpec { &constrainButton, "Add a constraint to the selected sketch entity." },
                              ToolSpec { &fitSketchButton, "Frame the whole sketch in the canvas." },
                              ToolSpec { &instanceButton, "Create an assembly instance of a solid body so it can move." },
                              ToolSpec { &jointButton, "Connect two instances (or an instance and the world) with a fixed, revolute or prismatic joint." },
                              ToolSpec { &couplingButton, "Couple two joint coordinates: gear ratio, linear ratio, rack and pinion, or screw lead." },
                              ToolSpec { &linkButton, "Connect joints to DEWB simulation signals over the motion link." },
                              ToolSpec { &ikButton, "Inverse kinematics: solve selected driver joints so an endpoint reaches a target pose." },
                              ToolSpec { &bodyModeButton, "Pick whole bodies in the model view (the default)." },
                              ToolSpec { &faceModeButton, "Pick faces: hover highlights, click selects. A planar face can carry a sketch." },
                              ToolSpec { &edgeModeButton, "Pick edges: hover highlights, click selects." } })
    {
        styleButton(*spec.button, spec.tip);
        addChildComponent(*spec.button);
    }
    styleButton(finishSketchButton, "Leave sketch editing and keep all completed geometry.", true); addChildComponent(finishSketchButton);
    for (auto* b : { &selectToolButton, &lineButton, &rectangleButton, &circleButton, &curveButton }) b->setClickingTogglesState(false);

    sketchButton.onClick = [this] { startTask(Task::createSketch); };
    boxButton.onClick = [this] { startTask(Task::newBox); };
    cylinderButton.onClick = [this] { startTask(Task::newCylinder); };
    extrudeButton.onClick = [this] { startTask(Task::extrude); };
    cutButton.onClick = [this] { startTask(Task::cut); };
    latheButton.onClick = [this] { startTask(Task::lathe); };
    revolveButton.onClick = [this] { startTask(Task::revolve); };
    holeButton.onClick = [this] { startTask(Task::hole); };
    chamferButton.onClick = [this] { startTask(Task::chamfer); };
    filletButton.onClick = [this] { startTask(Task::fillet); };
    subtractButton.onClick = [this] { startTask(Task::boolean, "subtract"); };
    unionButton.onClick = [this] { startTask(Task::boolean, "union"); };
    intersectButton.onClick = [this] { startTask(Task::boolean, "intersect"); };
    instanceButton.onClick = [this] { startTask(Task::newInstance); };
    couplingButton.onClick = [this] { startTask(Task::newCoupling); };
    jointButton.onClick = [this] { startTask(Task::newJoint); };
    linkButton.onClick = [this] { startTask(Task::link); };
    const auto setMode = [this](djehuti::cad::CadSelection::Mode mode) { if (selection != nullptr) selection->setMode(mode); updateToolbar(); };
    bodyModeButton.onClick = [setMode] { setMode(djehuti::cad::CadSelection::Mode::body); };
    faceModeButton.onClick = [setMode] { setMode(djehuti::cad::CadSelection::Mode::face); };
    edgeModeButton.onClick = [setMode] { setMode(djehuti::cad::CadSelection::Mode::edge); };
    ikButton.onClick = [this] { loadIkDraft(isIkTask(selectedId) ? selectedId : juce::String()); startTask(Task::ik); };
    // After undo/redo the task panel and the sketch canvas show the restored values, not the ones of the undone edit.
    undoButton.onClick = [this] { juce::String e; if (!service->undo(e)) showError(e); else { refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint(); setMessage("Undone.", 0); } };
    redoButton.onClick = [this] { juce::String e; if (!service->redo(e)) showError(e); else { refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint(); setMessage("Redone.", 0); } };
    fitButton.onClick = [this] { modelView.fitAll(); };
    resetViewButton.onClick = [this] { modelView.resetCamera(); };
    viewsButton.onClick = [this] { if (onOpenViews) onOpenViews(); };
    selectToolButton.onClick = [this] { setSketchTool("select"); };
    lineButton.onClick = [this] { setSketchTool("line"); };
    rectangleButton.onClick = [this] { setSketchTool("rectangle"); };
    circleButton.onClick = [this] { setSketchTool("circle"); };
    curveButton.onClick = [this] { setSketchTool("curve"); };
    constrainButton.onClick = [this] { chooseConstraint(); };
    fitSketchButton.onClick = [this] { sketchCanvas->fitToContent(); };
    finishSketchButton.onClick = [this] { finishSketch(); };

    tree.setRootItemVisible(false); tree.setIndentSize(14);
    tree.setColour(juce::TreeView::backgroundColourId, panelColour);
    side.setOpaque(false); centre.setOpaque(false);
    addAndMakeVisible(treeHeading); addAndMakeVisible(tree); addAndMakeVisible(leftBar); addAndMakeVisible(centre); addAndMakeVisible(rightBar); addAndMakeVisible(side);
    centre.addAndMakeVisible(modelView); centre.addChildComponent(*sketchCanvas);
    sketchPalette=std::make_unique<SketchToolPalette>();centre.addChildComponent(*sketchPalette);
    sketchPalette->command=[this](const juce::String& name){executeUiCommand(name);};
    sketchPalette->layoutChanged=[this]{sketchPalette->setAvailable(editingSketchId.isNotEmpty());resized();workspaceMenu.refresh();};
    selectionPalette=std::make_unique<SketchToolPalette>(true);centre.addChildComponent(*selectionPalette);
    selectionPalette->command=sketchPalette->command;
    selectionPalette->layoutChanged=[this]{selectionPalette->setAvailable(editingSketchId.isNotEmpty());resized();workspaceMenu.refresh();};
    using Toolbar=CadFloatingToolbar;
    modifyPalette=std::make_unique<Toolbar>("Modify toolbar",std::vector<Toolbar::Tool>{
        {"transform","Select a body or component, then move or rotate it with arrows or rings (T)"},{"extrude","Select a closed sketch; extrude its profile into a solid with a specified distance"},{"revolve","Select a closed sketch; revolve it around a chosen axis and angle"},{"lathe","Virtual Lathe: select or edit a closed turning profile, then revolve it"},{"cut","Select a closed sketch and target body; remove the extruded profile"},{"fillet","Select a solid and one or more edges; round them with a radius"},{"chamfer","Select a solid and one or more edges; bevel them by a distance"},{"hole","Select a planar face on a solid; position and size a blind or through hole"},
        {"mirror","Select a source body and mirror plane; create a reflected body"},{"linearPattern","Select a source body; repeat it along a specified direction and spacing"},{"circularPattern","Select a source body and rotation axis; repeat it by angle and count"},{"sweep","Select a closed profile and connected path; sweep a solid along the path"},{"loft","Select two or more ordered closed profiles; blend or rule a solid between them"},{"mill","Select a target solid, reference face and path or region; remove material"},{"text","Text: editable lettering as raised, engraved, extruded or inlaid solid geometry on a planar face or plane"},
        {"surfacePlanar","Planar Surface: fill a closed sketch or wire"},{"surfaceExtrude","Extruded Surface: extrude curves without caps"},{"surfaceRevolve","Revolved Surface: rotate curves about an axis"},{"surfaceRuled","Ruled Surface: connect two compatible curves"},{"surface_trim","Trim a surface with cutting geometry"},{"surface_extend","Extend surface boundaries"},{"surface_split","Split a surface into independently selectable regions"},{"surface_sew","Sew adjoining surface boundaries into an editable shell"},{"surface_solidify","Create a solid body from one closed shell"},{"surface_thicken","Thicken a surface into a solid"},{"surface_offset","Offset a selected surface face"},{"surface_hollow","Hollow a solid with optional removed faces"},
        {"subtract","Select a target body and tool body; remove their overlapping volume from the target"},{"union","Select two overlapping bodies; combine them into one solid"},{"intersect","Select two bodies; retain only their shared solid volume"}},true,juce::Point<int>{12,12});
    snapPalette=std::make_unique<Toolbar>("Snap toolbar",std::vector<Toolbar::Tool>{{"grid","Grid"},{"vertex","Vertex"},{"edge","Nearest edge"},{"midpoint","Midpoint"},{"center","Circle / arc centre"},{"intersection","Intersection"},{"face","Planar face point (Drill Press)"},{"off","Temporarily disable snapping"},{"references","Reference geometry visibility..."}},false,juce::Point<int>{76,100});
    {juce::String error;snapPalette->configure(juce::JSON::parse(R"({"docked":true,"edge":"right"})"),error);}
    modelSelectionPalette=std::make_unique<Toolbar>("Selection toolbox",std::vector<Toolbar::Tool>{
        {"pointer","Single selection (V)"},{"boxSelect","Box selection (B): left-to-right encloses; right-to-left crosses; includes obscured edges"},{"circleSelect","Circle selection (C): intersects projected geometry, including obscured edges"},{"multipleSelect","Multiple selection (M); Ctrl-click toggles an item"},
        {"bodyMode","Select whole bodies (1)"},{"faceMode","Select individual faces (2)"},{"edgeMode","Select individual edges (3)"},{"selectAll","Select all in the active mode; Fillet/Chamfer selects all eligible target edges (Ctrl+A)"},{"clearSelection","Clear the current body, face or edge selection (Ctrl+Shift+A)"}},true,juce::Point<int>{104,12});
    {juce::String error;modelSelectionPalette->configure(juce::JSON::parse(R"({"docked":true,"edge":"left"})"),error);}
    centre.addChildComponent(*modelSelectionPalette);modelSelectionPalette->command=[this](const auto& c){executeUiCommand(c);};
    modelSelectionPalette->layoutChanged=[this]{updateToolbar();resized();workspaceMenu.refresh();};
    centre.addChildComponent(*modifyPalette);centre.addChildComponent(*snapPalette);
    modifyPalette->command=[this](const auto& c){executeUiCommand(c);};
    snapPalette->command=[this](const auto& c){
        if(c=="references"){showReferenceControls();return;}
        if(c=="off")snapPreferences->enabled=!snapPreferences->enabled;
        else {const int i=djehuti::cad::ui::SnapPreferences::names().indexOf(c);if(i>=0){snapPreferences->modes[(size_t)i]=!snapPreferences->enabled||!snapPreferences->modes[(size_t)i];snapPreferences->enabled=true;}}
        sketchCanvas->referencesChanged();updateFloatingTools();};
    modifyPalette->layoutChanged=snapPalette->layoutChanged=[this]{updateFloatingTools();resized();};
    symmetryControls=std::make_unique<CadSketchSymmetryControls>();sketchPalette->setSymmetryPanel(symmetryControls.get());
    symmetryControls->operate=[this](const auto& v){symmetryOperation(v);};symmetryControls->pickCentre=[this]{sketchCanvas->setTool("select");pickingSymmetryCentre=true;setMessage("Pick symmetry centre in the sketch; enabled snaps apply.",0);};
    modelView.setTitle("Perspective  |  Model  (drag to orbit, Shift/right-drag to pan, wheel to zoom, click to select)");
    modelView.onWorkspaceKey=[this](const auto& key){return editingSketchId.isEmpty()&&handleModelKey(key);};
    modelView.wantsEdgePick=[this]{return task==Task::fillet||task==Task::chamfer;};
    modelView.edgeTarget=[this]{return task==Task::fillet||task==Task::chamfer?targetId:juce::String();};
    modelView.onContextCommand = [this](const juce::String& command,const djehuti::cad::CadPick& pick) { viewContextCommand(command,pick); };
    modelView.onBodyPicked = [this](const juce::String& id) { bodyPicked(id); };
    modelView.onManipulated = [this](const Viewport3D::Manipulation& m) { return applyManipulation(m); };
    modelView.onConstructionPicked = [this](const juce::String& id) { featureClicked(id); };
    modelView.onCursorClick = [this](juce::Point<float> p, const juce::ModifierKeys&)
    {
        std::array<double, 3> w {}; juce::String label;
        if (cursorPointAt(p, w, label)) { modelView.setCursorPlacing(false); setCursor(w, label); setMessage("Cursor placed on " + label + " at " + juce::String(w[0], 3) + ", " + juce::String(w[1], 3) + ", " + juce::String(w[2], 3) + " mm.", 0); updateFloatingTools(); }
        else showError("Nothing to place the cursor on there; click a surface, a snap point, or the XY plane.");
    };
    modelView.onCursorHover = [this](juce::Point<float> p)
    {
        std::array<double, 3> w {}; juce::String label;
        if (cursorPointAt(p, w, label)) modelView.setCursorPreview(true, { (float) w[0], (float) w[1], (float) w[2] }, label); else modelView.setCursorPreview(false, {}, {});
    };
    modelView.onFrameRequested = [this] { wakeFrames(); };
    modelView.wantsBodyPick = [this] { return isCommandTask() && task != Task::hole && task != Task::fillet && task != Task::chamfer && (selection == nullptr || selection->mode() == djehuti::cad::CadSelection::Mode::body); };
    modelView.faceSnapEnabled=[this]{return faceSnapAvailable()&&snapPreferences->enabled&&snapPreferences->modes[6];};
    modelView.refineFaceSnap=[this](auto& pick){return refineFaceSnap(pick);};
    modelView.wantsSketchPick=[this]{return task==Task::lathe||(task==Task::modeling&&((modelingKind=="surface"&&phaseOneSurface(modelingSettings))||(modelingKind=="sweep"&&(modelingPick=="profile"||modelingPick=="path"))||(modelingKind=="loft"&&modelingPick=="sections")||((modelingKind=="surface_trim"||modelingKind=="surface_split"||modelingKind=="surface_extend")&&(modelingPick=="tool"||modelingPick=="toward"))));};
    modelView.onTargetDragged = [this](const juce::String& targetId, const std::array<float, 3>& point, bool finished) { ikTargetDragged(targetId, point, finished); };

    side.addAndMakeVisible(taskTitle); side.addAndMakeVisible(taskInstruction); side.addAndMakeVisible(taskViewport); side.addAndMakeVisible(messageLabel);
    side.addAndMakeVisible(acceptButton); side.addAndMakeVisible(cancelButton);
    taskViewport.setScrollBarsShown(true, false);
    styleButton(acceptButton, "Apply the current command.", true); styleButton(cancelButton, "Cancel the current command; the committed model is unchanged.");
    acceptButton.onClick = [this] { acceptTask(); };
    cancelButton.onClick = [this] { cancelTask(); };

    columns.setItemLayout(0, 170, 420, -0.18);
    columns.setItemLayout(1, 5, 5, 5);
    columns.setItemLayout(2, 240, -1.0, -0.57);
    columns.setItemLayout(3, 5, 5, 5);
    columns.setItemLayout(4, 250, 480, -0.25);

    refreshFromDocument(true);
    rebuildTaskPanel(false);
    startTimerHz(60);
}

// Column widths are stored as fractions of the workspace width so they scale with the window.
juce::String CadWorkspacePanel::layoutState() const
{
    if (getWidth() <= 0) return {};
    return juce::String(leftBar.getX() / (double) getWidth(), 4) + "," + juce::String((getWidth() - rightBar.getRight()) / (double) getWidth(), 4);
}
void CadWorkspacePanel::restoreLayoutState(const juce::String& state)
{
    const auto parts = juce::StringArray::fromTokens(state, ",", {});
    if (parts.size() != 2) return;
    const auto treeShare = juce::jlimit(0.08, 0.4, parts[0].getDoubleValue()), sideShare = juce::jlimit(0.12, 0.45, parts[1].getDoubleValue());
    columns.setItemLayout(0, 170, 420, -treeShare);
    columns.setItemLayout(2, 240, -1.0, -juce::jmax(0.2, 1.0 - treeShare - sideShare));
    columns.setItemLayout(4, 250, 480, -sideShare);
    resized();
}

void CadWorkspacePanel::paint(juce::Graphics& g)
{
    g.fillAll(backgroundColour);
    g.setColour(toolbarColour); g.fillRect(0, 0, getWidth(), 58);
    g.setColour(borderColour); g.drawHorizontalLine(30, 0.0f, (float) getWidth()); g.drawHorizontalLine(58, 0.0f, (float) getWidth());
    g.setColour(panelColour); g.fillRect(tree.getX(), 58, tree.getWidth(), getHeight() - 58 - 28); g.fillRect(side.getX(), 58, side.getWidth(), getHeight() - 58 - 28);
    g.setColour(borderColour); g.drawHorizontalLine(getHeight() - 28, 0.0f, (float) getWidth());
    if (editingSketchId.isNotEmpty()) { g.setColour(accentColour.withAlpha(0.35f)); g.fillRect(0, 30, 4, 28); }
}

bool CadWorkspacePanel::setPresentation(bool on, bool fullScreen, juce::String& error)
{
    if (on && editingSketchId.isNotEmpty()) { error = "Finish the sketch before presentation mode."; return false; }
    // Toolbars stay hidden because updateToolbar() treats presentation as "unavailable"; their visibility
    // preferences are untouched, so leaving presentation brings back exactly what was shown before.
    presentationMode = on;
    if (on && snapPalette) snapPalette->setVisible(false);
    updateToolbar();
    // Full screen makes this workspace's own window (main or floating) borderless and exactly the size of its
    // display. Unlike kiosk mode it does not depend on focus, so a window capture keeps a fixed frame.
    if (auto* window = dynamic_cast<juce::DocumentWindow*>(getTopLevelComponent()))
    {
        auto& w = presentationWindow;
        if (on && fullScreen && !presentationFullScreen)
        {
            w = { window->isUsingNativeTitleBar(), window->isResizable(), window->getTitleBarHeight(), window->getBounds() };
            const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(window->getScreenBounds());
            window->setUsingNativeTitleBar(false); window->setTitleBarHeight(0); window->setResizable(false, false);
            if (display != nullptr) window->setBounds(display->totalArea);
            presentationFullScreen = true;
        }
        if (!on && presentationFullScreen)
        {
            window->setUsingNativeTitleBar(w.nativeTitleBar); window->setTitleBarHeight(w.titleBarHeight);
            window->setResizable(w.resizable, false); window->setBounds(w.bounds);
            presentationFullScreen = false;
        }
    }
    modelView.onPresentationExit = [this] { juce::String ignored; setPresentation(false, false, ignored); };
    modelView.setPresentation(on);
    resized(); repaint();
    return true;
}

void CadWorkspacePanel::resized()
{
    if (presentationMode)
    {
        centre.setBounds(getLocalBounds()); centre.toFront(false);
        modelView.setBounds(centre.getLocalBounds());
        return;
    }
    auto area = getLocalBounds();
    workspaceMenu.setBounds(area.removeFromTop(30));
    auto context = area.removeFromTop(28).reduced(10, 2);
    finishSketchButton.setBounds(context.removeFromRight(140));
    modeLabel.setBounds(context);
    auto status = area.removeFromBottom(28).reduced(12, 2);
    unitsLabel.setBounds(status.removeFromRight(260)); statusLabel.setBounds(status);

    juce::Component* items[] = { &tree, &leftBar, &centre, &rightBar, &side };
    columns.layOutComponents(items, 5, area.getX(), area.getY(), area.getWidth(), area.getHeight(), false, true);
    auto treeArea = tree.getBounds(); treeHeading.setBounds(treeArea.removeFromTop(30).reduced(10, 4)); tree.setBounds(treeArea.reduced(4, 0));
    auto sketchArea = centre.getLocalBounds();
    const bool inSketch = editingSketchId.isNotEmpty();
    if(snapPalette)snapPalette->setSketchContext(inSketch);
    if (!inSketch)
    {
        modelView.setBounds(sketchArea);
        sketchCanvas->setBounds(sketchArea);
        if (modifyPalette)
        {
            if (modifyPalette->getParentComponent() != &modelView)
                modelView.addChildComponent(*modifyPalette);
            modifyPalette->place(modelView.getLocalBounds().withTrimmedTop(30).withTrimmedBottom(28), true);
        }
        if (snapPalette)
        {
            if (snapPalette->getParentComponent() != &modelView)
                modelView.addChildComponent(*snapPalette);
            auto toolbarArea=modelView.getLocalBounds().withTrimmedTop(30).withTrimmedBottom(28);
            if(modelSelectionPalette->getParentComponent()!=&modelView)modelView.addChildComponent(*modelSelectionPalette);
            modifyPalette->reserve(toolbarArea);modelSelectionPalette->place(toolbarArea,true);modelSelectionPalette->reserve(toolbarArea);
            snapPalette->place(toolbarArea,true);if(modifyPalette->isVisible())snapPalette->avoid(modifyPalette->getBounds());if(modelSelectionPalette->isVisible()){modelSelectionPalette->avoid(snapPalette->getBounds());snapPalette->avoid(modelSelectionPalette->getBounds());}
        }
        if (sketchPalette)
            sketchPalette->place(sketchArea);
    }
    else
    {
        modelSelectionPalette->setAvailable(false);
        if (modifyPalette)
        {
            if (modifyPalette->getParentComponent() != &centre)
                centre.addChildComponent(*modifyPalette);
            modifyPalette->setVisible(false);
        }
        if (snapPalette)
        {
            if (snapPalette->getParentComponent() != &centre)
                centre.addChildComponent(*snapPalette);
            snapPalette->place(sketchArea, true);
            snapPalette->reserve(sketchArea);
        }
        sketchPalette->place(sketchArea);
        sketchPalette->reserve(sketchArea);
        selectionPalette->place(sketchArea);
        selectionPalette->reserve(sketchArea);
        if(!selectionPalette->isDocked())selectionPalette->place(sketchArea);
        if (!sketchPalette->isDocked())
            sketchPalette->place(sketchArea);
        if(snapPalette&&!snapPalette->isDocked()){
            snapPalette->place(sketchArea,true);
            if(sketchPalette->isVisible())snapPalette->avoid(sketchPalette->getBounds());
            if(selectionPalette->isVisible())snapPalette->avoid(selectionPalette->getBounds());
        }
        sketchCanvas->setBounds(sketchArea);
        modelView.setBounds(sketchArea);
    }

    auto s = side.getLocalBounds().reduced(12, 10);
    taskTitle.setBounds(s.removeFromTop(28));
    const auto instructionHeight = juce::jlimit(20, 80, juce::roundToInt(juce::Font(14.0f).getStringWidthFloat(taskInstruction.getText()) / juce::jmax(1, s.getWidth() - 10) + 1.0f) * 18 + 4);
    taskInstruction.setBounds(s.removeFromTop(instructionHeight));
    auto buttons = s.removeFromBottom(34);
    if (cancelButton.isVisible()) { cancelButton.setBounds(buttons.removeFromRight(juce::jmax(90, buttons.getWidth() / 3))); buttons.removeFromRight(8); }
    acceptButton.setBounds(buttons);
    s.removeFromBottom(6);
    const auto messageText = messageLabel.getText();
    const auto messageHeight = messageText.isEmpty() ? 0 : juce::jlimit(22, 96, juce::roundToInt(juce::Font(14.0f).getStringWidthFloat(messageText) / juce::jmax(1, s.getWidth() - 10) + 1.0f) * 18 + 6);
    messageLabel.setBounds(s.removeFromBottom(messageHeight));
    s.removeFromBottom(4);
    taskViewport.setBounds(s);
    if (form != nullptr) form->setSize(juce::jmax(1, s.getWidth() - (form->preferredHeight() > s.getHeight() ? taskViewport.getScrollBarThickness() : 0)), form->preferredHeight());
}

// Document history keys: Ctrl+Z undo, Ctrl+Y / Ctrl+Shift+Z redo, on the one OCAF document history. A focused text
// field consumes these keys for its own text undo before they get here.
bool CadWorkspacePanel::handleHistoryKey(const juce::KeyPress& key)
{
    if(auto* focus=juce::Component::getCurrentlyFocusedComponent();focus&&(dynamic_cast<juce::TextEditor*>(focus)||focus->findParentComponentOfClass<juce::TextEditor>()))return false;
    const auto mods = key.getModifiers();
    if (!mods.isCommandDown() || mods.isAltDown()) return false;
    // Windows can report Ctrl+letter as the control character (Ctrl+Z = 26) when no scan code accompanies the key.
    auto keyCode = key.getKeyCode();
    if (keyCode >= 1 && keyCode <= 26) keyCode += 'A' - 1;
    const auto code = juce::CharacterFunctions::toUpperCase((juce::juce_wchar) keyCode);
    if (code != 'Z' && code != 'Y') return false;
    sketchCanvas->cancelGesture();
    executeUiCommand(code == 'Y' || mods.isShiftDown() ? "redo" : "undo");
    return true;
}

// Keyboard focus is often outside this panel (a rebuilt task form, another dock, nothing at all), and JUCE then
// delivers keys to the window's top-level component, which never passes them down. Listening on the top-level
// window catches those; the panel acts only while it is on screen.
bool CadWorkspacePanel::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    if (!isShowing()) return false;
    auto* keyFocus=juce::Component::getCurrentlyFocusedComponent();
    if(editingSketchId.isEmpty()&&keyFocus&&(keyFocus==this||isParentOf(keyFocus))&&handleModelKey(key))return true;
    if (handleHistoryKey(key)) return true;
    auto* focus=juce::Component::getCurrentlyFocusedComponent();
    if(focus!=nullptr&&(focus==this||isParentOf(focus)))return handleSketchKey(key);
    return false;
}

void CadWorkspacePanel::parentHierarchyChanged()
{
    auto* top = getTopLevelComponent();
    if (top == this) top = nullptr;
    if (top == keyHost.getComponent()) return;
    if (keyHost != nullptr) keyHost->removeKeyListener(this);
    keyHost = top;
    if (keyHost != nullptr) keyHost->addKeyListener(this);
}

bool CadWorkspacePanel::keyPressed(const juce::KeyPress& key)
{
    if(key==juce::KeyPress::escapeKey&&task==Task::modeling&&modelingKind=="sweep"&&(modelingPick=="profile"||modelingPick=="path")&&editingSketchId.isEmpty())
    {modelingPick={};juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;clearModelingView();rebuildTaskPanel(false);showModelingSources();setMessage("Selection cancelled; the existing references are unchanged.",0);return true;}
    if(key==juce::KeyPress::escapeKey&&task==Task::modeling&&modelingKind=="loft"&&modelingPick=="sections"&&editingSketchId.isEmpty())
    {juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;if(loftSessionStart.isObject())for(const auto* k:{"sections","offsets","reverseSections","seamAngles"})modelingSettings.getDynamicObject()->setProperty(k,loftSessionStart[k]);modelingPick={};clearModelingView();rebuildTaskPanel(false);showModelingSources();setMessage("Section selection cancelled; the section list is restored.",0);return true;}
    if(editingSketchId.isEmpty()&&handleModelKey(key))return true;
    if (handleHistoryKey(key)) return true;
    if(editingSketchId.isNotEmpty())return handleSketchKey(key);
    if (key != juce::KeyPress::escapeKey) return false;
    if (task == Task::createSketch || task == Task::newBox || task == Task::newCylinder || task == Task::lathe || isCommandTask()) { cancelTask(); return true; }
    return false;
}

// The timer only polls for change: a frame is published and rendered when something changed. After a second
// without change it drops to 10 Hz; camera input, new geometry and poses bring it back to 60 Hz.
void CadWorkspacePanel::timerCallback()
{
    const auto revision = service->document().revision();
    const auto instance = service->document().documentInstance();
    if(surfacePreviewWanted&&surfacePreviewDue>0&&juce::Time::getMillisecondCounterHiRes()>=surfacePreviewDue){surfacePreviewDue=0;if(task==Task::modeling&&((modelingKind=="surface"&&phaseOneSurface(modelingSettings))||juce::StringArray{"surface_trim","surface_extend","surface_split"}.contains(modelingKind)))previewModeling();}
    const bool documentChanged = revision != shownRevision || instance != shownDocument;
    if (const auto colours = service->document().manufacturingRevision(); colours != shownAppearanceRevision) { shownAppearanceRevision = colours; updateHighlights(); }   // agent, undo, redo, open
    refreshFromDocument();
    updateManipulator(false);updateConstructionDisplay(false);
    const bool published = modelView.prepareFrame(0.0f, ++frameSerial);
    if(editingSketchId.isNotEmpty()&&motionRuntime){const auto pose=motionRuntime->pose();const auto serial=pose?pose->serial:0;if(serial!=referencePoseSerial||documentChanged){referencePoseSerial=serial;sketchCanvas->repaint();}}
    if (documentChanged || published) wakeFrames();
    else if (fastFrames && ++idleFrameTicks >= 60) { fastFrames = false; startTimerHz(10); }
}

void CadWorkspacePanel::wakeFrames()
{
    idleFrameTicks = 0;
    if (!fastFrames) { fastFrames = true; startTimerHz(60); }
}

void CadWorkspacePanel::refreshFromDocument(bool force)
{
    const auto& document = service->document();
    if (document.documentInstance() != shownDocument)
    {
        // New or Open: frame the new document once its geometry and pose are available.
        shownDocument = document.documentInstance();
        modelView.requestFit(shownDocument);
        force = true;
    }
    if (!force && document.revision() == shownRevision) return;
    modelingPreviewActive=false;modelingSourcesActive=false;replicationPreviewActive=false;replicationSourcesActive=false;chamferPreviewActive=false;chamferSourceActive=false;holeSourceActive=false;
    shownRevision = document.revision();
    if (interferenceActive && (document.revision() != interferenceReport.documentRevision || document.documentInstance() != interferenceReport.documentInstance)) markInterferenceStale();
    if (editingSketchId.isEmpty()) modelView.setSnapshot(service->snapshot());
    auto missing = [&](const juce::String& id) { return id.isNotEmpty() && document.find(id) == nullptr && document.mechanicsData().findInstance(id) == nullptr && document.mechanicsData().findJoint(id) == nullptr && document.mechanicsData().findCoupling(id) == nullptr && document.mechanicsData().findIkTask(id) == nullptr; };
    if (missing(selectedId)) selectedId.clear();
    if (missing(targetId)) targetId.clear();
    if (missing(toolId)) toolId.clear();
    if (missing(profileId)) profileId.clear();
    if (editingSketchId.isNotEmpty() && document.findSketch(editingSketchId) == nullptr) { editingSketchId.clear(); sketchCanvas->setVisible(false); modelView.setVisible(true); resized(); }
    if (const auto* sketch = document.findSketch(editingSketchId))
    {
        auto exists = [&](const juce::String& id) { for (const auto& e : sketch->entities) if (e.id == id) return true; return false; };
        for(int i=sketchSelection.size();--i>=0;)if(!exists(sketchSelection[i]))sketchSelection.remove(i);
        if (sketchEntityId.isNotEmpty() && !exists(sketchEntityId)) sketchEntityId.clear();
        if (sketchSecondEntityId.isNotEmpty() && !exists(sketchSecondEntityId)) sketchSecondEntityId.clear();
        if (sketchVertexRef.isNotEmpty() && !exists(sketchVertexRef.upToFirstOccurrenceOf(":", false, false))) { sketchVertexRef.clear(); sketchCanvas->setSelectedPoint({}); }
        sketchCanvas->setSelection(sketchEntityId, sketchSecondEntityId);
    }
    if (task == Task::body && selectedId.isEmpty()) task = Task::none;
    if (task == Task::sketch && selectedId.isEmpty()) task = Task::none;
    if ((task == Task::instance || task == Task::joint || task == Task::coupling) && selectedId.isEmpty()) task = Task::none;
    if (task == Task::sketchEntity && sketchEntityId.isEmpty()) task = Task::sketchEdit;
    if (ikDraft != nullptr && ikDocument != document.documentInstance()) { ikDraft.reset(); ikDirty = false; if (task == Task::ik) task = Task::none; }
    if (task == Task::ik && ikDraft != nullptr && ikDraft->id.isNotEmpty())
    {
        if (const auto* stored = document.mechanicsData().findIkTask(ikDraft->id)) { if (!ikDirty) { *ikDraft = *stored; ikTargetIndex = juce::jlimit(0, juce::jmax(0, (int) ikDraft->targets.size() - 1), ikTargetIndex); } }
        else { ikDraft->id.clear(); ikDirty = true; }   // e.g. its creation was undone: keep the values as an unsaved task
    }
    refreshTree();
    updateHighlights();
    updateToolbar();
    requestRebuild(false);
}

void CadWorkspacePanel::refreshTree()
{
    const juce::ScopedValueSetter<bool> guard(updatingTree,true);
    auto openness=tree.getOpennessState(false);entityTreeItems.clear();tree.setRootItem(nullptr);
    rootItem=std::make_unique<GroupItem>("root");
    auto* origin=new GroupItem("Origin  |  XY / XZ / YZ planes");
    auto* bodies=new GroupItem("Bodies");auto* surfaces=new GroupItem("Surfaces");auto* shells=new GroupItem("Shells");auto* sketches=new GroupItem("Sketches");auto* features=new GroupItem("Features");auto* assembly=new GroupItem("Assembly");auto* constructionGroup=new GroupItem("Construction references");
    const auto& model=service->document().mechanicsData();
    for(const auto& instance:model.instances)assembly->addSubItem(new FeatureItem(*this,instance.id,instance.name,instance.grounded?"grounded":"instance"));
    for(const auto& joint:model.joints)assembly->addSubItem(new FeatureItem(*this,joint.id,joint.name,joint.type+(model.mappingForJoint(joint.id)!=nullptr?" *":"")));
    for(const auto& coupling:model.couplings)assembly->addSubItem(new FeatureItem(*this,coupling.id,coupling.name,coupling.type=="rackPinion"?"rack":coupling.type));
    for(const auto& ik:model.ikTasks)assembly->addSubItem(new FeatureItem(*this,ik.id,ik.name,"IK task"));
    for(const auto& ref:service->document().constructionData())constructionGroup->addSubItem(new FeatureItem(*this,ref.id,ref.name,ref.kind));
    for(const auto& f:service->document().features())
    {
        auto* item=new FeatureItem(*this,f);
        if(isPrimitiveType(f.type))bodies->addSubItem(item);
        else if(f.type=="sketch")
        {
            sketches->addSubItem(item);
            if(const auto* sketch=service->document().findSketch(f.id))for(const auto& entity:sketch->entities)
            {
                auto* row=new SketchEntityItem(*this,f.id,entity);item->addSubItem(row);entityTreeItems[f.id+"/"+entity.id]=row;
                row->setSelected(f.id==editingSketchId&&sketchSelection.contains(entity.id),false,juce::dontSendNotification);
            }
            item->setOpen(f.id==editingSketchId);
        }
        else if(djehuti::cad::isSurfaceType(f.type)&&!f.shape.IsNull()&&f.shape.ShapeType()==TopAbs_SHELL)shells->addSubItem(item);
        else if(djehuti::cad::isSurfaceType(f.type)&&!TopExp_Explorer(f.shape,TopAbs_SOLID).More())surfaces->addSubItem(item);
        else features->addSubItem(item);
    }
    rootItem->addSubItem(origin);
    for(auto* group:{bodies,surfaces,shells,sketches,features,assembly,constructionGroup}){rootItem->addSubItem(group);group->setOpen(true);}
    tree.setRootItem(rootItem.get());rootItem->setOpen(true);
    if(openness)tree.restoreOpennessState(*openness,false);
    syncTreeSelection();
}

void CadWorkspacePanel::syncTreeSelection()
{
    const juce::ScopedValueSetter<bool> guard(updatingTree,true);
    if(rootItem==nullptr)return;
    juce::TreeViewItem* primary=nullptr;
    for(int g=0;g<rootItem->getNumSubItems();++g)if(auto* group=rootItem->getSubItem(g))
        for(int i=0;i<group->getNumSubItems();++i)if(auto* item=dynamic_cast<FeatureItem*>(group->getSubItem(i)))
            item->setSelected(item->featureId()==selectedId&&!isCommandTask()&&(editingSketchId.isEmpty()||sketchEntityId.isEmpty()),false,juce::dontSendNotification);
    for(const auto& [key,item]:entityTreeItems)
    {
        const bool selected=key.startsWith(editingSketchId+"/")&&sketchSelection.contains(key.fromFirstOccurrenceOf("/",false,false));
        const bool newlySelected=selected&&!item->isSelected();item->setSelected(selected,false,juce::dontSendNotification);
        if(newlySelected)for(auto* parent=item->getParentItem();parent!=nullptr;parent=parent->getParentItem())parent->setOpen(true);
        if(selected&&key==editingSketchId+"/"+sketchEntityId)primary=item;
    }
    if(primary)tree.scrollToKeepItemVisible(primary);tree.repaint();
}

void CadWorkspacePanel::sketchEntityClicked(const juce::String& sketch,const juce::String& entity,bool second)
{
    if(task==Task::modeling&&modelingKind=="surface"&&phaseOneSurface(modelingSettings)){pickSurfaceCurve({sketch,sketch,-1,-1},entity);return;}
    if(task==Task::modeling&&juce::StringArray{"surface_trim","surface_split","surface_extend"}.contains(modelingKind)&&juce::StringArray{"tool","toward"}.contains(modelingPick))
    {
        const auto* source=service->document().findSketch(sketch);
        if(source==nullptr)return;
        const auto found=std::find_if(source->entities.begin(),source->entities.end(),[&](const auto& candidate){return candidate.id==entity;});
        if(found==source->entities.end()||found->construction){showError("Choose an ordinary sketch curve.");return;}
        juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;
        auto ref=modelingSettings[modelingPick.toRawUTF8()];if(ref["sketch"].toString()!=sketch){ref=juce::var(new juce::DynamicObject());ref.getDynamicObject()->setProperty("sketch",sketch);ref.getDynamicObject()->setProperty("entities",juce::Array<juce::var>());}
        auto selected=ref["entities"];bool removed=false;for(int i=0;i<selected.size();++i)if(selected[i].toString()==entity){selected.getArray()->remove(i);removed=true;break;}if(!removed)selected.append(entity);
        ref.getDynamicObject()->setProperty("entities",selected);modelingSettings.getDynamicObject()->setProperty(modelingPick,ref);
        clearModelingView();rebuildTaskPanel(false);showModelingSources();if(surfacePreviewWanted){surfacePreviewDue=juce::Time::getMillisecondCounterHiRes()+250;wakeFrames();}return;
    }
    if(editingSketchId.isNotEmpty()&&sketch!=editingSketchId){featureClicked(sketch);return;}
    if(task==Task::lathe){chooseLatheProfile(sketch,entity);return;}
    const auto* source=service->document().findSketch(sketch);bool found=false;
    if(source)for(const auto& e:source->entities)if(e.id==entity)found=true;
    if(!found)return;
    const bool treeFocused=tree.hasKeyboardFocus(true);
    if(editingSketchId!=sketch)enterSketch(sketch);
    sketchCanvas->setTool("select");selectSketchEntity(entity,second);
    if(treeFocused)tree.grabKeyboardFocus();
}

juce::PopupMenu::Options CadWorkspacePanel::sketchEntityMenuOptions(juce::Point<int> screenPosition)
{
    // The target component supplies lifetime/scaling context; the explicit screen area supplies
    // placement. JUCE then fits the menu to the display's available work area, including floating peers.
    return juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea({screenPosition.x,screenPosition.y,1,1});
}

void CadWorkspacePanel::showSketchEntityMenu(const juce::String& sketch,const juce::String& entity,juce::Point<int> screenPosition)
{
    if(editingSketchId.isNotEmpty()&&sketch!=editingSketchId){featureClicked(sketch);showReferenceControls();return;}
    if(entity.isNotEmpty()&&(editingSketchId!=sketch||(sketchEntityId!=entity&&sketchSecondEntityId!=entity)))sketchEntityClicked(sketch,entity,false);
    juce::PopupMenu menu;menu.addItem(1,"Delete selected geometry",sketchEntityId.isNotEmpty());
    menu.addItem(2,"Select tool");
    menu.showMenuAsync(sketchEntityMenuOptions(screenPosition),[safe=juce::Component::SafePointer<CadWorkspacePanel>(this)](int id)
    {if(safe!=nullptr){if(id==1)safe->deleteSelectedSketchEntities();else if(id==2)safe->setSketchTool("select");}});
}

bool CadWorkspacePanel::deleteSelectedSketchEntities()
{
    juce::StringArray ids=sketchSelection;if(ids.isEmpty()&&sketchEntityId.isNotEmpty())ids.add(sketchEntityId);
    sketchCanvas->setTool("select");updateToolbar();juce::String error;
    if(editingSketchId.isEmpty()||!service->deleteSketchEntities(editingSketchId,ids,error)){showError("Cannot delete sketch geometry: "+error);return false;}
    refreshFromDocument(true);selectSketchEntity({},false);rebuildTaskPanel(false);sketchCanvas->repaint();
    setMessage("Deleted "+juce::String(ids.size())+" sketch entit"+(ids.size()==1?"y":"ies")+" and attached constraints. Ctrl+Z restores them.",0);return true;
}

bool CadWorkspacePanel::handleSketchKey(const juce::KeyPress& key)
{
    if(editingSketchId.isEmpty())return false;
    if(sketchCanvas->editKey(key))return true;
    if(key==juce::KeyPress::escapeKey)return sketchCanvas->escape();
    if(key==juce::KeyPress::returnKey && sketchCanvas->tool()=="spline" && sketchCanvas->hasActiveGesture())
    {
        auto* focus=juce::Component::getCurrentlyFocusedComponent();
        if(focus&&(dynamic_cast<juce::TextEditor*>(focus)||focus->findParentComponentOfClass<juce::TextEditor>()))return false;
        sketchCanvas->finishSpline();return true;
    }
    if(key==juce::KeyPress::returnKey && sketchCanvas->tool()=="line" && sketchCanvas->hasActiveGesture())
    {
        auto* focus=juce::Component::getCurrentlyFocusedComponent();
        if(focus&&(dynamic_cast<juce::TextEditor*>(focus)||focus->findParentComponentOfClass<juce::TextEditor>()))return false;
        sketchCanvas->cancelGesture();setMessage("Line sequence finished. Click to start another, or choose Select.",0);return true;
    }
    if(key.getKeyCode()!=juce::KeyPress::deleteKey||key.getModifiers().isAnyModifierKeyDown())return false;
    auto* focus=juce::Component::getCurrentlyFocusedComponent();
    if(focus!=nullptr&&(dynamic_cast<juce::TextEditor*>(focus)!=nullptr||focus->findParentComponentOfClass<juce::TextEditor>()!=nullptr))return false;
    if(sketchCanvas->hasActiveGesture()){sketchCanvas->cancelGesture();setMessage("Gesture cancelled; completed geometry is unchanged.",0);return true;}
    if(sketchConstraintId.isNotEmpty())return deleteSelectedConstraint();
    return sketchEntityId.isNotEmpty()&&deleteSelectedSketchEntities();
}

juce::String CadWorkspacePanel::viewState() const
{
    auto state=modelView.viewState();state.getDynamicObject()->setProperty("sketchToolbox",sketchPalette->state());state.getDynamicObject()->setProperty("selectionToolbox",selectionPalette->state());state.getDynamicObject()->setProperty("modelSelectionToolbox",modelSelectionPalette->state());
    state.getDynamicObject()->setProperty("modifyToolbar",modifyPalette->state());state.getDynamicObject()->setProperty("snapToolbar",snapPalette->state());
    state.getDynamicObject()->setProperty("snapping",snapPreferences->state());state.getDynamicObject()->setProperty("references",const_cast<CadWorkspacePanel*>(this)->referenceState());state.getDynamicObject()->setProperty("referenceDocuments",referenceDocuments);
    state.getDynamicObject()->setProperty("sketchLineClickAndDrag",lineClickAndDrag);
    state.getDynamicObject()->setProperty("sketchLineAngleUnit",lineAnglesInRadians?"radians":"degrees");return juce::JSON::toString(state);
}
void CadWorkspacePanel::restoreViewState(const juce::String& json)
{
    const auto state=juce::JSON::parse(json);modelView.restoreViewState(state);
    if(state.hasProperty("modelSelectionToolbox"))modelSelectionPalette->restore(state["modelSelectionToolbox"]);
    if(state.hasProperty("selectionToolbox"))selectionPalette->restore(state["selectionToolbox"]);
    if(state.hasProperty("sketchToolbox"))sketchPalette->restore(state["sketchToolbox"]);
    if(state.hasProperty("modifyToolbar"))modifyPalette->restore(state["modifyToolbar"]);if(state.hasProperty("snapToolbar"))snapPalette->restore(state["snapToolbar"]);
    juce::String ignored;if(state.hasProperty("snapping"))snapPreferences->configure(state["snapping"],ignored);
    if(state["referenceDocuments"].isObject())referenceDocuments=state["referenceDocuments"];
    if(state["references"].isObject()){auto prefs=state["references"].clone();prefs.getDynamicObject()->removeProperty("sources");prefs.getDynamicObject()->removeProperty("selected");configureReferences(prefs,ignored);}
    updateFloatingTools();resized();
    lineClickAndDrag=(bool)state.getProperty("sketchLineClickAndDrag",false);
    lineAnglesInRadians=state["sketchLineAngleUnit"].toString()=="radians";
}

void CadWorkspacePanel::syncLineProperties(bool polar)
{
    if (form == nullptr) return;
    const auto set = [this](const char* key,double value)
    {
        const bool angle=juce::String(key)=="direction";
        if(!angle&&std::abs(value)<0.5e-12)value=0; // Avoid displaying negative zero at the coordinate field's precision.
        if (auto* editor=dynamic_cast<juce::TextEditor*>(form->control(key)))
        {editor->setText(juce::String(value,angle?15:12),false);if(angle&&!editor->hasKeyboardFocus(true))editor->setCaretPosition(0);}
    };
    const bool startValid=form->numberValid("u")&&form->numberValid("v");
    if (polar)
    {
        if (startValid&&form->numberValid("dimension")&&form->numberValid("direction")&&form->number("dimension")>=1.0e-8)
        {
            const auto angle=form->number("direction")*(lineAnglesInRadians?1.0:juce::MathConstants<double>::pi/180.0);
            set("endU",form->number("u")+form->number("dimension")*std::cos(angle));
            set("endV",form->number("v")+form->number("dimension")*std::sin(angle));
        }
    }
    else if (startValid&&form->numberValid("endU")&&form->numberValid("endV"))
    {
        const auto dx=form->number("endU")-form->number("u"),dy=form->number("endV")-form->number("v");
        set("dimension",std::hypot(dx,dy));
        set("direction",std::atan2(dy,dx)*(lineAnglesInRadians?1.0:180.0/juce::MathConstants<double>::pi));
    }
    validateTask();
}

void CadWorkspacePanel::featureClicked(const juce::String& id)
{
    if(id==Viewport3D::cursorMarkerId){startTask(Task::cursor);updateConstructionDisplay(true);return;}   // the working cursor was picked in the view
    if(task==Task::referenceTransform&&form!=nullptr)
    {
        if(isReference(id)){pickReferenceForTransform(id);return;}
        const int targetIndex=targetChoiceIds.indexOf(id);
        if(targetIndex>0){if(auto* box=dynamic_cast<juce::ComboBox*>(form->control("trTarget")))box->setSelectedItemIndex(targetIndex,juce::sendNotificationSync);setMessage("Transforming "+featureName(id)+".",0);return;}
    }
    if(editingSketchId.isNotEmpty()&&id.isNotEmpty()&&id!=editingSketchId&&(service->document().find(id)||isInstance(id)))
    {
        const auto sources=referenceInputs();const auto found=std::find_if(sources.begin(),sources.end(),[&](const auto& source){return source.id==id&&source.visible;});
        if(referenceSelection&&found!=sources.end()){selectedReference=id;setMessage("Reference selected (read-only): "+featureName(id),0);}
        else setMessage("Reference geometry is read-only while this sketch is open. Enable reference selection to highlight visible sources; finish the sketch before editing another source.",0);
        sketchCanvas->repaint();return;
    }
    if(task==Task::lathe){chooseLatheProfile(id);return;}
    if (isCommandTask() && task != Task::link) { assignRole(id); return; }
    if (selection != nullptr)
    {
        djehuti::cad::CadPick picked;
        if (const auto* instance = service->document().mechanicsData().findInstance(id)) picked = { id, instance->featureId, -1, -1 };
        else if (isSolid(id)) picked = { id, id, -1, -1 };
        selection->setSelected(picked);
    }
    selectFeature(id);
}

void CadWorkspacePanel::bodyPicked(const juce::String& id)
{
    if(task==Task::referenceTransform&&id.isNotEmpty()){featureClicked(id);return;}
    if(task==Task::lathe){if(id.isNotEmpty()&&service->document().findSketch(id)!=nullptr)chooseLatheProfile(id);return;}
    if (task == Task::ik && ikDraft != nullptr && isInstance(id) && juce::isPositiveAndBelow(ikTargetIndex, (int) ikDraft->targets.size()))
    {
        readIkForm();
        ikDraft->targets[(size_t) ikTargetIndex].instanceId = id; ikDirty = true; ikFormStale = true;
        rebuildTaskPanel(false); showIkMarkers();
        setMessage("Endpoint instance set to " + featureName(id) + ".", 0);
        return;
    }
    if (isCommandTask() && task != Task::link) { if (id.isNotEmpty()) assignRole(id); return; }
    selectFeature(id);
}

bool CadWorkspacePanel::isCommandTask() const { return task == Task::lathe || task == Task::modeling || task == Task::replication || task == Task::extrude || task == Task::revolve || task == Task::cut || task == Task::fillet || task == Task::chamfer || task == Task::hole || task == Task::boolean || task == Task::newInstance || task == Task::newJoint || task == Task::link || task == Task::newCoupling || task == Task::gearPair; }
// "face <token> of <body>" for a face-attached sketch.
juce::String CadWorkspacePanel::supportText(const djehuti::cad::CadSketch& sketch) const { return "face " + sketch.supportFace + " of " + featureName(sketch.supportFeature); }
bool CadWorkspacePanel::isIkTask(const juce::String& id) const { return id.isNotEmpty() && service->document().mechanicsData().findIkTask(id) != nullptr; }
bool CadWorkspacePanel::isCoupling(const juce::String& id) const { return id.isNotEmpty() && service->document().mechanicsData().findCoupling(id) != nullptr; }
bool CadWorkspacePanel::isInstance(const juce::String& id) const { return id.isNotEmpty() && service->document().mechanicsData().findInstance(id) != nullptr; }
bool CadWorkspacePanel::isJoint(const juce::String& id) const { return id.isNotEmpty() && service->document().mechanicsData().findJoint(id) != nullptr; }

void CadWorkspacePanel::setSelection(std::shared_ptr<djehuti::cad::CadSelection> shared)
{
    selection = std::move(shared);
    modelView.setSelection(selection);
    if (selection != nullptr) selection->addListener([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->selectionChanged(); });
    updateToolbar();
}

// A face or edge picked in any view opens its inspector; clearing it returns to the model.
void CadWorkspacePanel::selectionChanged()
{
    if(task==Task::lathe){if(selection!=nullptr)pickLatheProfile(selection->selected());return;}
    if(modelingPreviewActive){clearModelingView();showModelingSources();return;}
    if(task==Task::modeling){if(selection!=nullptr)pickModeling(selection->selected());return;}
    if(replicationPreviewActive){clearReplicationView();showReplicationSources();return;}
    if(task==Task::replication)
    {
        if(selection!=nullptr){if(replicationPick=="sources"){const auto pickedItems=selection->items();for(const auto& item:pickedItems)pickReplication(item);}else pickReplication(selection->selected());}return;
    }
    if(chamferPreviewActive){clearChamferPreview(true);}
    updateToolbar();
    updateHighlights();
    if (selection == nullptr) return;
    const auto& picked = selection->selected();
    if(task==Task::hole){if(picked.valid()&&picked.face>=0)chooseHoleFace(picked);return;}
    if(task==Task::fillet||task==Task::chamfer){
        if(!selection->isItemChange())return;
        if(!picked.valid()&&!selection->isBulkChange())return;
        if(targetId.isEmpty()&&picked.valid()&&isSolid(picked.featureId))targetId=picked.featureId;
        if(!selection->isBulkChange()&&picked.valid()&&picked.featureId!=targetId&&isSolid(picked.featureId)){targetId=picked.featureId;filletEdges.clear();}
        const auto eligible=eligibleEdges(targetId);int rejected=0;
        if(selection->isBulkChange()){
            std::vector<int> next;for(const auto& p:selection->items())if(p.featureId==targetId&&std::find(eligible.begin(),eligible.end(),p.edge)!=eligible.end()){if(std::find(next.begin(),next.end(),p.edge)==next.end())next.push_back(p.edge);}else ++rejected;filletEdges=std::move(next);
        }else if(picked.edge>=0){
            if(std::find(eligible.begin(),eligible.end(),picked.edge)==eligible.end())++rejected;
            else{auto it=std::find(filletEdges.begin(),filletEdges.end(),picked.edge);if(it==filletEdges.end())filletEdges.push_back(picked.edge);else filletEdges.erase(it);}
        }
        std::vector<djehuti::cad::CadPick> picks;for(const int edge:filletEdges)picks.push_back({targetId,targetId,-1,edge});selection->setChosenItemsQuietly(std::move(picks));modelView.markDirty();clearChamferPreview(false);rebuildTaskPanel(true);
        if(rejected)setMessage(juce::String(rejected)+" edge(s) excluded: wrong target, seam, degenerate, or not shared by two faces.",1);return;
    }
    if(selection->isItemChange()&&selection->isBulkChange()&&!isCommandTask()&&(!picked.valid()||(picked.face<0&&picked.edge<0))){selectFeature(picked.valid()?picked.drawId:juce::String());return;}
    if (picked.valid() && (picked.face >= 0 || picked.edge >= 0))
    {
        if (editingSketchId.isNotEmpty()) finishSketch();
        task = Task::subshape; commandMessage.clear(); validationMessage.clear();
        rebuildTaskPanel(false);
    }
    else if (task == Task::subshape) { task = Task::none; rebuildTaskPanel(false); }
}

bool CadWorkspacePanel::selectedSupport(djehuti::cad::CadFaceInfo& face, juce::String& reason) const
{
    if (selection == nullptr || !selection->selected().valid() || selection->selected().face < 0) { reason = "Select a planar face in Face mode first."; return false; }
    const auto& picked = selection->selected();
    if (!service->describeFace(picked.featureId, picked.face, face, reason)) return false;
    if (!face.planar) { reason = "This face is curved. Sketches can be attached to planar faces only."; return false; }
    if (face.token.isEmpty()) { reason = "This face has no persistent name in the model history, so a sketch cannot be attached to it."; return false; }
    return true;
}

void CadWorkspacePanel::addSubshapePanel(juce::String& title, juce::String& instruction)
{
    const auto& picked = selection->selected();
    const auto body = featureName(picked.featureId);
    const auto instance = picked.drawId != picked.featureId ? featureName(picked.drawId) : juce::String();
    form->addHeader(picked.face >= 0 ? "Face" : "Edge");
    form->addNote({}, "Body: " + body + (instance.isNotEmpty() ? "\nInstance: " + instance : juce::String()), instance.isNotEmpty() ? 2 : 1);
    juce::String error;
    if (picked.face >= 0)
    {
        djehuti::cad::CadFaceInfo face;
        title = "Face of " + body; instruction = "Hover highlights, click selects. A planar, persistently named face can carry a sketch.";
        if (!service->describeFace(picked.featureId, picked.face, face, error)) { form->addNote({}, error, 2); return; }
        form->addNote({}, "Persistent name: " + (face.token.isNotEmpty() ? face.token : juce::String("none (cannot support a sketch)"))
                          + "\n" + (face.planar ? "Planar" : "Curved") + ", area " + juce::String(face.area, 2) + " mm2"
                          + "\nNormal " + juce::String(face.normal.X(), 3) + ", " + juce::String(face.normal.Y(), 3) + ", " + juce::String(face.normal.Z(), 3), 3);
        juce::String reason;
        djehuti::cad::CadFaceInfo support;
        if (selectedSupport(support, reason))
            form->addButton("faceSketch", "Create Sketch on this face", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->startTask(Task::createSketch); }); },
                            "Start a sketch attached to this face; it follows the face when the body changes.");
        else form->addNote({}, reason, 2);
        if(face.planar&&face.token.isNotEmpty())form->addButton("faceHole","Drill a hole on this face...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::hole);});},"Open Drill Press with this planar face selected.");
    }
    else
    {
        juce::String text;
        title = "Edge of " + body; instruction = "Hover highlights, click selects.";
        form->addNote({}, service->describeEdge(picked.featureId, picked.edge, text, error) ? text : error, 2);
        form->addButton("edgeFillet", "Fillet this edge...", [this] {
            postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] {
                if (safe != nullptr) safe->startTask(Task::fillet);
            });
        }, "Create a constant-radius fillet on this edge.");
        form->addButton("edgeChamfer","Chamfer this edge...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::chamfer);});},"Open Chamfer with this edge selected.");
    }
    form->addButton("clearPick", "Clear selection", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr && safe->selection != nullptr) safe->selection->clear(); }); }, "Clear the face or edge selection.");
}

void CadWorkspacePanel::setMotion(std::shared_ptr<djehuti::cad::CadMotionRuntime> runtime, djehuti::motion::MotionLink* link)
{
    motionRuntime = std::move(runtime);
    motionLink = link;
    if (motionRuntime != nullptr) { auto source = motionRuntime; modelView.setPoseSource([source] { return source->displayPose(); }); motionRuntime->onPoseChanged = [this] { mechanismChanged(); }; motionRuntime->onIkChanged = [this]
        {
            if (task != Task::ik) return;
            // A requested solve finished: replace the "Solving" note with its outcome.
            if (ikSolvePending && motionRuntime->hasIkResult())
            {
                ikSolvePending = false;
                const auto& r = motionRuntime->lastIkResult();
                if (r.valid) setMessage("Targets reached (" + djehuti::cad::kin::statusName(r.status) + "). The document is unchanged.", 0);
                else setMessage(djehuti::cad::kin::statusName(r.status) + ": " + r.message + " The last valid pose stays.", r.status == djehuti::cad::kin::Status::invalidInput ? 2 : 1);
            }
            requestRebuild(true);
        }; }
    if (motionLink != nullptr) motionLink->onStatusChanged = [this] { linkChanged(); };
    linkChanged();
}

void CadWorkspacePanel::linkChanged()
{
    if (motionLink == nullptr) return;
    const auto status = motionLink->snapshot();
    const auto mechanism = motionRuntime != nullptr && !service->document().mechanicsData().joints.empty()
                         ? "Mechanism: " + (motionRuntime->showingLastValidPose() ? juce::String("unsolved (last valid pose shown)") : djehuti::cad::kin::statusName(motionRuntime->lastAttempt().status)) + "  |  " : juce::String();
    unitsLabel.setText(mechanism + "Motion link: " + djehuti::motion::stateName(status.state) + "  |  Millimetres  |  Right-handed XYZ", juce::dontSendNotification);
    unitsLabel.setColour(juce::Label::textColourId, status.severity == 2 ? juce::Colour(0xffff8a80) : status.state == djehuti::motion::LinkState::streaming || status.state == djehuti::motion::LinkState::synchronized ? juce::Colour(0xff8fd7c7) : dimTextColour);
    if (status.serial != shownLinkSerial && (task == Task::link || task == Task::joint)) { shownLinkSerial = status.serial; requestRebuild(true); }
}

void CadWorkspacePanel::selectFeature(const juce::String& id)
{
    surfacePreviewWanted=false;surfacePreviewDue=0;
    if (editingSketchId.isNotEmpty() && id != editingSketchId && !isReference(id)) finishSketch();
    clearLatheView();clearModelingView();clearReplicationView();
    selectedId = id;
    commandMessage.clear(); validationMessage.clear();
    const auto* f = service->document().find(id);
    task = f == nullptr ? Task::none : (f->type == "sketch" ? Task::sketch : Task::body);
    if (isInstance(id)) task = Task::instance;
    else if (isJoint(id)) task = Task::joint;
    else if (isCoupling(id)) task = Task::coupling;
    else if (isIkTask(id)) { task = Task::ik; loadIkDraft(id); }
    else if (isReference(id)) { task = Task::reference; editingReferenceId = id; }
    else if (f == nullptr) selectedId.clear();
    syncTreeSelection(); updateHighlights(); updateToolbar();
    rebuildTaskPanel(false);
}

void CadWorkspacePanel::selectSketchVertex(const juce::String& pointRef)
{
    const auto entity = pointRef.upToFirstOccurrenceOf(":", false, false);
    selectSketchEntity(entity, false);
    sketchVertexRef = pointRef; sketchVertexRefs = juce::StringArray(pointRef);
    sketchCanvas->setSelectedPoint(pointRef);
    requestRebuild(false);
}

// Shift-click on a vertex: add it (and its entity) to the picked geometry, keeping what was already picked.
void CadWorkspacePanel::addSketchVertexToSelection(const juce::String& pointRef)
{
    const auto entity = pointRef.upToFirstOccurrenceOf(":", false, false);
    const auto keep = sketchVertexRefs;
    if (!sketchSelection.contains(entity)) selectSketchEntity(entity, true); else sketchConstraintId.clear();
    sketchVertexRefs = keep; sketchVertexRefs.addIfNotAlreadyThere(pointRef);
    if (sketchVertexRef.isEmpty()) sketchVertexRef = pointRef;
    sketchCanvas->repaint();
    requestRebuild(true);
}

bool CadWorkspacePanel::moveSketchPoint(const juce::String& pointRef, double u, double v)
{
    juce::String e;
    const bool ok = service->moveSketchPoint(editingSketchId, pointRef, u, v, e);
    refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
    if (!ok) showError(e);
    else setMessage((pointRef.endsWith(":c1") || pointRef.endsWith(":c2") ? juce::String("Handle moved.") : juce::String("Vertex moved; joined geometry followed.")) + " Ctrl+Z undoes it.", 0);
    return ok;
}

bool CadWorkspacePanel::insertSketchVertex(const juce::String& lineId, double u, double v)
{
    juce::String e, created; juce::StringArray removed;
    const bool ok = service->insertSketchVertex(editingSketchId, lineId, u, v, created, removed, e);
    refreshFromDocument(true);
    if (!ok) { showError(e); return false; }
    selectSketchVertex(lineId + ":p2");   // the new vertex, ready to drag or type
    setMessage("Vertex inserted: " + friendlyEntity(lineId) + " now ends there and " + friendlyEntity(created) + " continues to the old end."
               + (removed.isEmpty() ? juce::String() : " Removed because they described the whole line: " + removed.joinIntoString(", ") + ".") + " Ctrl+Z undoes it.", removed.isEmpty() ? 0 : 1);
    return true;
}

void CadWorkspacePanel::selectSketchEntity(const juce::String& id, bool second)
{
    if(!second){sketchVertexRef.clear();sketchVertexRefs.clear();sketchCanvas->setSelectedPoint({});sketchPicks.clear();}
    if(id.isNotEmpty()){if(second&&sketchPicks.contains(id))sketchPicks.removeString(id);else sketchPicks.addIfNotAlreadyThere(id);}
    sketchConstraintId.clear();
    if(!second)sketchSelection.clear();
    if(id.isNotEmpty())
    {
        juce::StringArray group{id};
        if(const auto* sketch=service->document().findSketch(editingSketchId))
            for(const auto& entity:sketch->entities)if(entity.id==id&&entity.groupId.isNotEmpty())
                for(const auto& member:sketch->entities)if(member.groupId==entity.groupId)group.addIfNotAlreadyThere(member.id);
        const bool remove=second&&sketchSelection.contains(id);
        for(const auto& member:group)if(remove)sketchSelection.removeString(member);else sketchSelection.addIfNotAlreadyThere(member);
    }
    sketchEntityId=sketchSelection.isEmpty()?juce::String():sketchSelection[0];
    sketchSecondEntityId=sketchSelection.size()>1?sketchSelection[1]:juce::String();
    sketchCanvas->setSelection(sketchEntityId, sketchSecondEntityId);
    validationMessage.clear(); commandMessage.clear();
    task = sketchEntityId.isEmpty() ? Task::sketchEdit : Task::sketchEntity;
    syncTreeSelection();updateToolbar();
    requestRebuild(second);
}

void CadWorkspacePanel::startTask(Task next, const juce::String& kind)
{
    if (editingSketchId.isNotEmpty() && next != Task::sketchEdit && next != Task::cursor && next != Task::reference) finishSketch();
    clearLatheView();clearModelingView();clearGearPairView();clearReplicationView();clearHoleSource();clearChamferPreview(false);
    const auto* selected = service->document().find(selectedId);
    surfacePreviewWanted=false;surfacePreviewDue=0;
    task = next; booleanKind = kind;
    if(next==Task::modeling)
    {
        modelingKind=kind;editingModelingId=selected!=nullptr&&selected->type==kind?selectedId:juce::String();
        if(kind=="text"&&selected!=nullptr&&selected->type=="text"&&selected->modeling["operation"].toString()=="inlay_body")editingModelingId=selected->modeling["inlayOf"].toString();
        if(kind=="surface_split"&&selected!=nullptr&&selected->type=="surface_split_region")editingModelingId=selected->modeling["parent"].toString();
        const auto* editingFeature=service->document().find(editingModelingId);
        modelingSettings=editingFeature==nullptr?djehuti::cad::modelingDefaults(kind):juce::JSON::parse(juce::JSON::toString(editingFeature->modeling,false,17));modelingRevision=service->document().revision();
        modelingPick=kind=="sweep"||kind=="surface"?"profile":kind=="loft"?"sections":kind=="surface_sew"?"sources":"target";
        if(kind=="gear")modelingPick={};
        if(kind=="text")modelingPick="reference";
        if(editingModelingId.isEmpty()&&selected!=nullptr&&kind!="gear")
        {
            if(selected->type=="sketch")
            {if(kind=="sweep"||kind=="surface"){modelingSettings.getDynamicObject()->setProperty("profile",selectedId);modelingPick="path";}else if(kind=="loft"){modelingSettings.getDynamicObject()->setProperty("sections",juce::Array<juce::var>{selectedId});}else {modelingSettings.getDynamicObject()->setProperty("region",selectedId);}}
            else if(kind=="mill"&&isSolid(selectedId)){modelingSettings.getDynamicObject()->setProperty("target",selectedId);defaultMillFace(selectedId);modelingPick="region";}
            else if(kind=="text"&&isSolid(selectedId)){modelingSettings.getDynamicObject()->setProperty("target",selectedId);defaultMillFace(selectedId);modelingSettings.getDynamicObject()->setProperty("operation","emboss");}
            else if(djehuti::cad::isSurfaceType(kind)&&selected->type!="sketch")
            {if(kind=="surface_sew")modelingSettings.getDynamicObject()->setProperty("sources",juce::Array<juce::var>{selectedId});else if(kind!="surface")modelingSettings.getDynamicObject()->setProperty("target",selectedId);}
        }
        if(kind=="surface"&&phaseOneSurface(modelingSettings))modelingPick="surfaceSource";
        if(kind=="surface_hollow")modelingPick="target";
        if(kind=="loft")captureLoftSessionStart();
        if(selection!=nullptr)selection->setMode(kind=="surface"&&phaseOneSurface(modelingSettings)?djehuti::cad::CadSelection::Mode::edge:kind=="text"?djehuti::cad::CadSelection::Mode::face:djehuti::cad::CadSelection::Mode::body);
    }
    if(next==Task::gearPair)
    {
        const auto current=selected!=nullptr&&selected->type=="gear"?service->document().gearPairParameters(selectedId):juce::var();
        editingGearPairId=current.isObject()?selectedId:juce::String();
        gearPairSettings=current.isObject()?current:djehuti::cad::gear::pairDefaults();
        gearPairRevision=service->document().revision();
    }
    if(next==Task::replication)
    {
        replicationKind=kind;editingReplicationId=selected!=nullptr&&selected->type==kind?selectedId:juce::String();
        replicationSettings=editingReplicationId.isEmpty()?djehuti::cad::replicationDefaults(kind):juce::JSON::parse(juce::JSON::toString(selected->replication,false,17));
        replicationRevision=service->document().revision();replicationPick="sources";
        if(editingReplicationId.isEmpty()&&selected!=nullptr&&isSolid(selectedId))
        {
            replicationSettings.getDynamicObject()->setProperty("sources",juce::Array<juce::var>{selectedId});
            if(juce::StringArray{"hole","cut","subtract","union"}.contains(selected->type)){replicationSettings.getDynamicObject()->setProperty("operation","feature");}
        }
        if(selection!=nullptr)selection->setMode(djehuti::cad::CadSelection::Mode::body);
    }
    if(next==Task::lathe){editingLatheId=selected!=nullptr&&selected->lathe?selectedId:juce::String();latheSettings=editingLatheId.isEmpty()?djehuti::cad::CadRevolveParameters():selected->revolve;if(editingLatheId.isEmpty())latheSettings.axisType="worldZ";else if(latheSettings.axisType=="sketchU"||latheSettings.axisType=="sketchV"){const auto* source=service->document().findSketch(selected->sketchId);if(source&&!source->onFace()&&source->offset==0)latheSettings.axisType=latheSettings.axisType=="sketchU"?(source->plane=="YZ"?"worldY":"worldX"):(source->plane=="XY"?"worldY":"worldZ");}lathePreviewWanted=false;}
    commandMessage.clear(); validationMessage.clear();
    profileId.clear(); targetId.clear(); toolId.clear(); activeRole = 0; sketchPlane.clear();
    filletEdges.clear();
    if(next==Task::chamfer)
    {
        chamferSelectionRevision=service->document().revision();editingChamferId=selected!=nullptr&&selected->type=="chamfer"?selectedId:juce::String();chamferDistance=editingChamferId.isEmpty()?1.0:selected->width;
    }
    if(next==Task::fillet)
    {
        editingFilletId=selected!=nullptr&&selected->type=="fillet"?selectedId:juce::String();filletRadius=editingFilletId.isEmpty()?2.0:selected->radius;
    }
    if (next == Task::fillet || next == Task::chamfer)
    {
        if (selection != nullptr && selection->selected().valid())
        {
            const auto& picked = selection->selected();
            if (isSolid(picked.featureId))
                targetId = picked.featureId;
            if (picked.edge >= 0)
                filletEdges.push_back(picked.edge);
        }
        else if (isSolid(selectedId))
        {
            targetId = selectedId;
        }
        if (selection != nullptr)
            selection->setMode(djehuti::cad::CadSelection::Mode::edge);
    }
    if(next==Task::chamfer&&editingChamferId.isNotEmpty())
    {
        auto* a=new juce::DynamicObject();a->setProperty("action","get");a->setProperty("id",editingChamferId);const auto p=service->chamferCommand(a)["parameters"];
        targetId=p["target"].toString();filletEdges.clear();if(const auto* edges=p["edges"].getArray())for(const auto& edge:*edges)filletEdges.push_back((int)edge);
        showChamferSource();
    }
    if(next==Task::fillet&&editingFilletId.isNotEmpty())
    {
        targetId=selected->targetFeatureId.isNotEmpty()?selected->targetFeatureId:selected->firstOperand;
        filletEdges=service->document().filletEdgeIndices(editingFilletId);
        showFilletSource();
    }
    if((next==Task::fillet||next==Task::chamfer)&&selection!=nullptr&&!filletEdges.empty()&&targetId.isNotEmpty())
    {
        std::vector<djehuti::cad::CadPick> edgePicks;
        for(int edgeIdx:filletEdges)edgePicks.push_back(djehuti::cad::CadPick{targetId,targetId,-1,edgeIdx});
        selection->setChosenItemsQuietly(std::move(edgePicks));
        modelView.markDirty();
    }
    if(next==Task::hole)
    {
        editingHoleId=selected!=nullptr&&selected->type=="hole"?selectedId:juce::String();holeSettings=editingHoleId.isEmpty()?djehuti::cad::CadHoleParameters():selected->hole;
        holeSelectionRevision=service->document().revision();const auto picked=selection!=nullptr?selection->selected():djehuti::cad::CadPick();
        if(selection!=nullptr)selection->setMode(djehuti::cad::CadSelection::Mode::face);
        if(editingHoleId.isNotEmpty()){targetId=selected->targetFeatureId;showHoleSource();}
        else if(picked.valid()&&picked.face>=0)chooseHoleFace(picked);
    }
    if (next == Task::reference) editingReferenceId = kind == "new" ? juce::String() : (isReference(selectedId) ? selectedId : juce::String());
    if (next == Task::createSketch) { djehuti::cad::CadFaceInfo support; juce::String reason; if (selectedSupport(support, reason)) sketchPlane = "FACE"; }
    if (next == Task::extrude || next == Task::revolve || next == Task::cut || next==Task::lathe) { if (selected != nullptr && selected->type == "sketch") profileId = selectedId; else if(next==Task::lathe&&selected!=nullptr&&selected->lathe)profileId=selected->sketchId; }
    if (next == Task::boolean && isSolid(selectedId)) { targetId = selectedId; activeRole = 1; }
    instanceBodyId.clear(); jointParentId.clear(); jointChildId.clear();
    if (next == Task::newInstance && isSolid(selectedId)) instanceBodyId = selectedId;
    if (next == Task::newJoint) { activeRole = 1; if (isInstance(selectedId)) { jointChildId = selectedId; activeRole = 0; } }
    couplingJointA.clear(); couplingJointB.clear();
    if (next == Task::newCoupling) { activeRole = 0; if (isJoint(selectedId)) { couplingJointA = selectedId; activeRole = 1; } }
    syncTreeSelection(); updateHighlights(); updateToolbar();
    rebuildTaskPanel(false);
    if(next==Task::lathe)updateLatheView();
    if(next==Task::modeling)showModelingSources();
    if(next==Task::replication)showReplicationSources();
}

void CadWorkspacePanel::requestRebuild(bool keepValues) { pendingKeepValues = pendingKeepValues && keepValues; triggerAsyncUpdate(); }
void CadWorkspacePanel::handleAsyncUpdate() { const auto keep = pendingKeepValues; pendingKeepValues = true; rebuildTaskPanel(keep); }

juce::var CadWorkspacePanel::chamferArguments(const juce::String& action) const
{
    auto* args=new juce::DynamicObject();auto* params=new juce::DynamicObject();args->setProperty("action",action);
    params->setProperty("distance",form->number("chamferDistance"));
    if(task==Task::body)
    {args->setProperty("id",selectedId);}
    else
    {
        if(editingChamferId.isNotEmpty())args->setProperty("id",editingChamferId);
        params->setProperty("target",targetId);juce::Array<juce::var> edges;for(const int edge:filletEdges)edges.add(edge);params->setProperty("edges",edges);
    }
    args->setProperty("parameters",params);return args;
}

void CadWorkspacePanel::showChamferSource()
{
    if(editingChamferId.isEmpty()||targetId.isEmpty())return;
    const auto all=service->document().snapshot(true);auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingChamferId||m.featureId==targetId;});
    std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingChamferId||e.featureId==targetId;});
    for(const auto& m:all->meshes)if(m.featureId==targetId)view->meshes.push_back(m);
    for(const auto& e:all->edges)if(e.featureId==targetId)view->edges.push_back(e);
    view->revision|=(std::uint64_t(1)<<62);modelView.setSnapshot(view);chamferSourceActive=true;wakeFrames();
}

void CadWorkspacePanel::showFilletSource()
{
    if(editingFilletId.isEmpty()||targetId.isEmpty())return;
    const auto all=service->document().snapshot(true);auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingFilletId||m.featureId==targetId;});
    std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingFilletId||e.featureId==targetId;});
    for(const auto& m:all->meshes)if(m.featureId==targetId)view->meshes.push_back(m);
    for(const auto& e:all->edges)if(e.featureId==targetId)view->edges.push_back(e);
    view->revision|=(std::uint64_t(1)<<62);modelView.setSnapshot(view);chamferSourceActive=true;wakeFrames();
}

void CadWorkspacePanel::clearChamferPreview(bool keepSource)
{
    if(!chamferPreviewActive&&!chamferSourceActive)return;
    chamferPreviewActive=false;chamferSourceActive=false;holeSourceActive=false;modelView.setSnapshot(service->snapshot());
    if(keepSource&&task==Task::chamfer&&editingChamferId.isNotEmpty())showChamferSource();
    wakeFrames();
}

void CadWorkspacePanel::previewChamfer()
{
    const auto request=chamferArguments("preview");clearChamferPreview(false);juce::var details;juce::String error;
    const auto snapshot=service->document().chamferPreview(request,details,error);
    if(snapshot==nullptr){if(task==Task::chamfer)showChamferSource();showError(error);return;}
    modelView.setSnapshot(snapshot);chamferPreviewActive=true;wakeFrames();
    setMessage("Chamfer preview. Apply commits it; changing inputs or Cancel clears it.",0);validateTask();
}

void CadWorkspacePanel::showHoleSource()
{
    if(editingHoleId.isEmpty()||targetId.isEmpty())return;
    const auto all=service->document().snapshot(true);auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingHoleId||m.featureId==targetId;});
    std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingHoleId||e.featureId==targetId;});
    for(const auto& m:all->meshes)if(m.featureId==targetId)view->meshes.push_back(m);
    for(const auto& e:all->edges)if(e.featureId==targetId)view->edges.push_back(e);
    view->revision|=(std::uint64_t(1)<<62);modelView.setSnapshot(view);holeSourceActive=true;wakeFrames();
}

void CadWorkspacePanel::clearHoleSource()
{
    if(!holeSourceActive)return;holeSourceActive=false;modelView.setSnapshot(service->snapshot());wakeFrames();
}

void CadWorkspacePanel::chooseHoleFace(const djehuti::cad::CadPick& pick)
{
    djehuti::cad::CadFaceInfo face;juce::String error;
    if(!service->describeFace(pick.featureId,pick.face,face,error)){showError(error);return;}
    if(!face.planar||face.token.isEmpty()){showError("Drill Press needs a planar face with a persistent name.");return;}
    auto* a=new juce::DynamicObject();a->setProperty("action","face");a->setProperty("target",pick.featureId);a->setProperty("face",face.token);
    const auto info=service->holeCommand(a);if(!(bool)info["ok"]){showError(info["error"].toString());return;}
    auto p=holeSettings;
    if(form!=nullptr&&form->control("holeDiameter")!=nullptr)
    {
        auto values=readHoleForm(error);
        if(values.isObject()){values.getDynamicObject()->removeProperty("target");values.getDynamicObject()->setProperty("face",face.token);djehuti::cad::readHoleParameters(values,p,error);}
    }
    p.face=face.token;p.u=(double)info["centreUV"][0];p.v=(double)info["centreUV"][1];targetId=pick.featureId;
    auto refined=pick;if(snapPreferences->enabled&&snapPreferences->modes[6]&&refineFaceSnap(refined))
    {const auto frame=info["frame"];const auto origin=frame["origin"],u=frame["u"],v=frame["v"];p.u=0;p.v=0;for(int i=0;i<3;++i){p.u+=(refined.point[(size_t)i]-(double)origin[i])*(double)u[i];p.v+=(refined.point[(size_t)i]-(double)origin[i])*(double)v[i];}}
    holeSettings=p;
    if(editingHoleId.isNotEmpty())showHoleSource();rebuildTaskPanel(false);
}

void CadWorkspacePanel::clearModelingView()
{
    if(!modelingPreviewActive&&!modelingSourcesActive)return;modelingPreviewActive=false;modelingSourcesActive=false;modelView.setSnapshot(service->snapshot());wakeFrames();
}

void CadWorkspacePanel::showModelingSources()
{
    if(task!=Task::modeling)return;const auto ids=djehuti::cad::modelingDependencies(modelingSettings);const auto all=service->document().snapshot(true);auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    juce::StringArray oldRegions;if(modelingKind=="surface_split"&&editingModelingId.isNotEmpty())for(const auto& feature:service->document().features())if(feature.type=="surface_split_region"&&feature.modeling["parent"].toString()==editingModelingId)oldRegions.add(feature.id);
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingModelingId||ids.contains(m.featureId)||oldRegions.contains(m.featureId);});std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingModelingId||ids.contains(e.featureId)||oldRegions.contains(e.featureId);});
    for(const auto& m:all->meshes)if(ids.contains(m.featureId))view->meshes.push_back(m);for(const auto& e:all->edges)if(ids.contains(e.featureId))view->edges.push_back(e);if(djehuti::cad::isSurfaceType(modelingKind)){std::erase_if(view->sketchOutlines,[&](const auto& line){return ids.contains(line.featureId);});for(const auto& line:all->sketchOutlines)if(ids.contains(line.featureId))view->sketchOutlines.push_back(line);}
    if(djehuti::cad::isSurfaceType(modelingKind)){static std::uint64_t sourceSerial=0;view->revision=(std::uint64_t(1)<<62)|(std::uint64_t(1)<<60)|++sourceSerial;}else view->revision|=(std::uint64_t(1)<<62);
    modelView.setSnapshot(view);modelingSourcesActive=true;wakeFrames();
}

void CadWorkspacePanel::defaultMillFace(const juce::String& target)
{
    std::vector<djehuti::cad::CadFaceInfo> faces;juce::String error;if(!service->listFaces(target,faces,error))return;const djehuti::cad::CadFaceInfo* top=nullptr;
    for(const auto& face:faces)if(face.planar&&face.token.isNotEmpty()&&face.normal.Z()>.99&&(top==nullptr||face.centre.Z()>top->centre.Z()))top=&face;
    if(top!=nullptr){auto* r=new juce::DynamicObject();r->setProperty("type","face");r->setProperty("feature",target);r->setProperty("face",top->token);modelingSettings.getDynamicObject()->setProperty("reference",r);}
}

juce::var CadWorkspacePanel::readModelingForm(juce::String& error) const
{
    auto p=juce::JSON::parse(juce::JSON::toString(modelingSettings,false,17));if(form==nullptr)return p;
    const auto defaults=djehuti::cad::modelingDefaults(modelingKind);
    for(const auto& prop:defaults.getDynamicObject()->getProperties())
    {
        const auto key=prop.name.toString();if(form->control("adv_"+key)==nullptr)continue;
        if(prop.value.isBool())p.getDynamicObject()->setProperty(key,form->toggle("adv_"+key));
        else if(prop.value.isDouble()||prop.value.isInt()){if(!form->numberValid("adv_"+key)){error=key+" must be finite and numeric.";return {};}p.getDynamicObject()->setProperty(key,form->number("adv_"+key));}
    }
    if(modelingKind=="tslot_rail"&&form->control("advConstruction")!=nullptr)p.getDynamicObject()->setProperty("construction",form->choice("advConstruction")==1?"twoHalf":"onePiece");
    if(modelingKind=="tslot_rail"&&form->control("advMaterial")!=nullptr)
    {
        const auto index=form->choice("advMaterial");const auto& list=service->document().materialsData().materials;
        p.getDynamicObject()->setProperty("material",index>=1&&index<=(int)list.size()?list[(size_t)index-1].id:juce::String());
    }
    const auto choice=[&](const char* field,const char* parameter,const juce::StringArray& values){if(form->control(field)!=nullptr)p.getDynamicObject()->setProperty(parameter,values[juce::jlimit(0,values.size()-1,form->choice(field))]);};
    choice("advOperation","operation",{"new","add","subtract"});choice("advOrientation","orientation",{"transport","frenet","fixed"});choice("advTransition","transition",{"round","right","transformed"});choice("advAlignment","alignment",{"auto","manual"});choice("advStrategy","strategy",{"pocket","slot","profileCut"});choice("advCompensation","compensation",{"on","inside","outside"});
    if((modelingKind=="sweep"||modelingKind=="surface")&&form->control("advOrientation")!=nullptr&&form->choice("advOrientation")==2)
    {juce::Array<juce::var> b;for(const auto* component:{"X","Y","Z"}){if(!form->numberValid(juce::String("advBinormal")+component)){error="Binormal components must be numeric.";return {};}b.add(form->number(juce::String("advBinormal")+component));}p.getDynamicObject()->setProperty("binormal",b);}
    if(form->control("advPathReverse")!=nullptr)p["path"].getDynamicObject()->setProperty("reverse",form->toggle("advPathReverse"));
    if(modelingKind=="loft"||(modelingKind=="surface"&&p["method"].toString()=="loft"))
    {
        juce::Array<juce::var> offsets,reversals,seams;for(int i=0;i<p["sections"].size();++i)
        {const auto suffix=juce::String(i);if(!form->numberValid("loftOffset"+suffix)||!form->numberValid("loftSeam"+suffix)){error="Section offsets and seam angles must be numeric.";return {};}offsets.add(form->number("loftOffset"+suffix));reversals.add(form->toggle("loftReverse"+suffix));seams.add(form->number("loftSeam"+suffix));}
        p.getDynamicObject()->setProperty("offsets",offsets);p.getDynamicObject()->setProperty("reverseSections",reversals);p.getDynamicObject()->setProperty("seamAngles",seams);
    }
    if(modelingKind=="mill"&&form->control("advReference")!=nullptr)
    {
        const juce::StringArray types{"XY","XZ","YZ","custom","face"};const auto kind=types[form->choice("advReference")];auto r=juce::var(new juce::DynamicObject());r.getDynamicObject()->setProperty("type",kind);r.getDynamicObject()->setProperty("reverse",form->toggle("advReferenceReverse"));
        if(kind=="face")for(const auto* key:{"feature","face"})if(p["reference"].hasProperty(key))r.getDynamicObject()->setProperty(key,p["reference"][key]);
        if(kind=="custom")
        {juce::Array<juce::var> origin,normal;for(const auto* component:{"X","Y","Z"}){if(!form->numberValid(juce::String("advOrigin")+component)||!form->numberValid(juce::String("advNormal")+component)){error="Reference origin/normal must be numeric.";return {};}origin.add(form->number(juce::String("advOrigin")+component));normal.add(form->number(juce::String("advNormal")+component));}r.getDynamicObject()->setProperty("origin",origin);r.getDynamicObject()->setProperty("vector",normal);}
        p.getDynamicObject()->setProperty("reference",r);
    }
    if(modelingKind=="text"&&form->control("advTextContent")!=nullptr)readTextForm(p,error);
    if(djehuti::cad::isSurfaceType(modelingKind))readSurfaceForm(p,error);
    if(error.isEmpty())djehuti::cad::validateModeling(modelingKind,p,error);return p;
}

void CadWorkspacePanel::addModelingFields()
{
    if(modelingKind=="gear"){addGearFields();return;}
    if(djehuti::cad::din::isDinType(modelingKind)){addDinFields();return;}
    if(modelingKind=="text"){addTextFields();return;}
    if(djehuti::cad::tslot::isTSlotType(modelingKind)){addTSlotFields();return;}
    const auto p=modelingSettings;const auto beginPick=[this](const juce::String& role,djehuti::cad::CadSelection::Mode mode)
    {juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;clearModelingView();modelingPick=role;if(selection!=nullptr)selection->setMode(mode);showModelingSources();const bool sweepRole=modelingKind=="sweep"&&(role=="path"||role=="profile");const bool loftRole=modelingKind=="loft"&&role=="sections";if(loftRole)captureLoftSessionStart();if(sweepRole||loftRole){rebuildTaskPanel(false);showModelingSources();}setMessage(loftRole?juce::String("Selecting LOFT SECTIONS: select sketches in the viewport or model tree - Done to finish, Esc to cancel selection."):sweepRole?(role=="path"?"Selecting the PATH: select a sketch in the viewport or model tree (or click model edges) - Esc to cancel.":"Selecting the PROFILE: select a sketch in the viewport or model tree - Esc to cancel."):role=="path"?"Choose a path sketch in the tree, or click connected edges in a model view.":"Choose the "+role+" in the tree or model view.",0);};
    const auto slot=[&](const char* key,const char* label,const juce::String& id,const char* role)
    {const bool picking=modelingKind=="sweep"&&modelingPick==role&&(juce::String(role)=="profile"||juce::String(role)=="path");
        auto& button=form->addSlot(key,picking&&id.isNotEmpty()?juce::String(label)+" (replacing "+featureName(id)+")":juce::String(label),picking?juce::String(juce::String(role)=="path"?"Select a path sketch or edges":"Select a profile sketch")+" - Esc to cancel":id.isEmpty()?juce::String("Choose ")+label:featureName(id),accentColour,id.isEmpty()||picking,[beginPick,role]{beginPick(role,juce::String(role)=="path"?djehuti::cad::CadSelection::Mode::edge:djehuti::cad::CadSelection::Mode::body);},picking?"Selection mode is active: select a sketch in the viewport or model tree. Esc cancels without changing the reference.":"Choose the referenced source geometry.");
        if(picking){button.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff1f7fa8));button.setColour(juce::TextButton::textColourOffId,juce::Colours::white);}};
    const bool surface=djehuti::cad::isSurfaceType(modelingKind);const auto geometryKind=modelingKind=="surface"?p["method"].toString():modelingKind;
    if(surface){addSurfaceFields();if(geometryKind!="sweep"&&geometryKind!="loft")return;}
    if(!surface)slot("advTarget","Target body",p["target"].toString(),"target");
    if(!surface&&modelingKind!="mill")form->addChoice("advOperation","Operation",{"New body","Add to target","Subtract from target"},juce::StringArray{"new","add","subtract"}.indexOf(p["operation"].toString()),"Create a separate solid or apply the generated solid to the target.");
    if(geometryKind=="sweep")slot("advProfile","Profile sketch",p["profile"].toString(),"profile");
    if(geometryKind=="sweep"||modelingKind=="mill")
    {
        const auto path=p["path"];const auto pathId=path["sketch"].toString().isNotEmpty()?path["sketch"].toString():path["feature"].toString();slot("advPath","Path sketch / edges",pathId,"path");
        form->addNote({},path["edges"].size()>0?juce::String(path["edges"].size())+" persistent path edges":"A path sketch may contain lines, circles and Bezier curves.",1);
        form->addButton("advClearPath","Clear path",[this]{juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;modelingSettings.getDynamicObject()->setProperty("path",djehuti::cad::modelingDefaults(modelingKind)["path"]);rebuildTaskPanel(false);},"Replace the path selection.");
        form->addToggle("advPathReverse","Reverse path",(bool)path.getProperty("reverse",false),"Reverse connected segment traversal.");
    }
    if(geometryKind=="sweep")
    {
        form->addChoice("advOrientation","Orientation",{"Transport","Frenet","Fixed binormal"},juce::StringArray{"transport","frenet","fixed"}.indexOf(p["orientation"].toString()),"Transport uses a corrected frame; Frenet follows curvature; fixed uses a constant binormal.");
        form->addChoice("advTransition","Path corners",{"Round","Right corner","Transformed"},juce::StringArray{"round","right","transformed"}.indexOf(p["transition"].toString()),"Corner treatment where the path tangent changes.");
        form->addToggle("adv_alignProfile","Align profile to path",(bool)p["alignProfile"],"Map the sketch origin/plane to the starting point and tangent. Disable only for an already aligned profile.");
        form->addNumber("adv_rollDegrees","Initial roll",(double)p["rollDegrees"],"deg","Rotate the starting profile about the path tangent.",12);form->addNumber("adv_twistDegrees","Total twist",(double)p["twistDegrees"],"deg","Controlled twist is supported on straight paths in Transport mode.",12);
        for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber("advBinormal"+letter,"Binormal "+letter,(double)p["binormal"][i],{},"Fixed binormal direction; choose a valid direction for the entire path.",12);}
    }
    if(geometryKind=="loft")
    {
        {const bool picking=modelingPick=="sections";auto& sections=form->addSlot("advSections",picking?"Selecting loft section sketches":"Ordered sections",juce::String(p["sections"].size())+" selected"+(picking?" - Done to finish, Esc to cancel":""),accentColour,picking||p["sections"].size()<2,[beginPick]{beginPick("sections",djehuti::cad::CadSelection::Mode::body);},picking?"Selection mode is active: select sketches in the viewport or model tree in section order. Done accepts; Esc restores the list from before this session.":"Click sketches in the desired section order.");
            if(picking){sections.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff1f7fa8));sections.setColour(juce::TextButton::textColourOffId,juce::Colours::white);form->addButton("advSectionsDone","Done",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->finishLoftSelection();});},"Accept the current ordered sections and leave selection mode.");}}
        form->addToggle("adv_ruled","Ruled transitions",(bool)p["ruled"],"Use ruled segments; disable for smooth OCCT transitions.");form->addChoice("advAlignment","Correspondence",{"Automatic","Manual"},p["alignment"].toString()=="auto"?0:1,"Manual requires matching edge counts and honors per-section edge/seam choices.");
        for(int i=0;i<p["sections"].size();++i)
        {
            const auto suffix=juce::String(i);form->addHeader("Section "+juce::String(i+1)+": "+featureName(p["sections"][i].toString()));
            form->addButton("loftUp"+suffix,"Move section up",[this,i]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),i]{if(safe!=nullptr)safe->editLoftSection(i,-1);});},"Move this section earlier in the loft.");form->addButton("loftDown"+suffix,"Move section down",[this,i]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),i]{if(safe!=nullptr)safe->editLoftSection(i,1);});},"Move this section later in the loft.");form->addButton("loftRemove"+suffix,"Remove section",[this,i]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),i]{if(safe!=nullptr)safe->editLoftSection(i,0);});},"Remove this source section.");
            form->addNumber("loftOffset"+suffix,"Starting edge",p["offsets"].size()>i?(double)p["offsets"][i]:0,{},"Zero-based cyclic starting edge for polygon correspondence.",12);form->addToggle("loftReverse"+suffix,"Reverse section",p["reverseSections"].size()>i&&(bool)p["reverseSections"][i],"Reverse the section's wire traversal.");form->addNumber("loftSeam"+suffix,"Circular seam angle",p["seamAngles"].size()>i?(double)p["seamAngles"][i]:0,"deg","Nonzero seam angles require a circular section; use Manual to retain explicit correspondence.",12);
        }
    }
    if(modelingKind=="mill")
    {
        slot("advRegion","Pocket-region sketch",p["region"].toString(),"region");form->addChoice("advStrategy","Machining operation",{"Pocket","Slot","Profile cut"},juce::StringArray{"pocket","slot","profileCut"}.indexOf(p["strategy"].toString()),"Flat-ended cutter removal with a region or centreline path.");
        const auto r=p["reference"];form->addChoice("advReference","Entry reference",{"XY","XZ","YZ","custom","face"},juce::StringArray{"XY","XZ","YZ","custom","face"}.indexOf(r["type"].toString()),"The normal points outward toward the approaching cutter.");
        form->addButton("advReferencePick","Pick entry face...",[beginPick]{beginPick("reference",djehuti::cad::CadSelection::Mode::face);},"Choose an accessible named planar face.");form->addNote({},r["face"].toString(),1);
        const auto o=r.getProperty("origin",juce::Array<juce::var>{0,0,0}),n=r.getProperty("vector",juce::Array<juce::var>{0,0,1});for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber("advOrigin"+letter,"Plane origin "+letter,(double)o[i],"mm","Custom entry plane origin.",12);form->addNumber("advNormal"+letter,"Plane normal "+letter,(double)n[i],{},"Outward approach normal.",12);}
        form->addToggle("advReferenceReverse","Reverse approach",(bool)r.getProperty("reverse",false),"Reverse the normal and its local V direction.");form->addToggle("adv_alignToReference","Align sketch to reference",(bool)p["alignToReference"],"Map sketch-local coordinates to the reference U/V frame. Disable to retain world placement, which must be coplanar.");
        form->addNumber("adv_toolDiameter","Tool diameter",(double)p["toolDiameter"],"mm","Flat-ended axial cutter diameter; pocket corners retain this radius.",12);form->addNumber("adv_depth","Blind depth",(double)p["depth"],"mm","Depth measured inward from the entry plane.",12);form->addToggle("adv_throughAll","Through cut",(bool)p["throughAll"],"Recompute the full target extent in the inward direction.");form->addChoice("advCompensation","Profile cutter side",{"On path","Inside","Outside"},juce::StringArray{"on","inside","outside"}.indexOf(p["compensation"].toString()),"Closed profile only; select which side retains the intended boundary.");
    }
    form->addButton("modelingPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewModeling();});},"Evaluate and display an isolated draft without live document or Undo changes.");form->addButton("modelingClearPreview","Clear preview",[this]{clearModelingView();showModelingSources();validateTask();},"Restore the source geometry for picking.");
}

juce::String CadWorkspacePanel::gearDerivedText(const juce::var& p) const
{
    djehuti::cad::gear::Spur s;juce::String error;if(!djehuti::cad::gear::spur(p,s,error))return error;
    const auto n=[](double v){return juce::String(v,3).trimCharactersAtEnd("0").trimCharactersAtEnd(".");};
    juce::String text="Pitch dia "+n(2*s.pitchRadius)+" mm | tip "+n(2*s.tipRadius)+" | root "+n(2*s.rootRadius)+" | base "+n(2*s.baseRadius)
                     +"\nCircular pitch "+n(juce::MathConstants<double>::pi*s.module)+" mm | tooth "+n(s.toothThickness)+" | tip land "+n(s.tipLand)+" | root fillet "+n(s.rootFillet);
    if(!s.warnings.isEmpty())text<<"\n"<<s.warnings[0];
    return text;
}

// Parametric DIN-rail fields. The same feature definitions are edited by the cad_din tool; applying creates or updates them
// through the shared modeling command (a new module bottom also creates its clip and friction screw).
void CadWorkspacePanel::addDinFields()
{
    const auto p = modelingSettings;
    const auto number = [&](const char* key, const char* caption, double value, const char* unit, const char* tip) { form->addNumber(juce::String("adv_") + key, caption, value, unit, tip, 3); };
    if (modelingKind == "din_rail")
    {
        number("lengthMm", "Rail length", (double) p["lengthMm"], "mm", "Length of the TS35 x 7.5 rail, 10 to 6000 mm. The cross-section never changes with length.");
        form->addNote("dinNote", "Rail axis on y = 0, flange plane z = 0. Width 35, height 7.5 and 1.0 mm sheet are documented; wall spacing and flange shape are provisional.", 3);
        return;
    }
    number("lengthMm", "Length (along the rail)", (double) p["lengthMm"], "mm", "28 to 1000 mm.");
    number("widthMm", "Width (across the rail)", (double) p["widthMm"], "mm", "60 to 1000 mm. The alignment edge is y = 0.");
    number("thicknessMm", "Bottom thickness", (double) p["thicknessMm"], "mm", "3 to 30 mm.");
    if (editingModelingId.isEmpty())
    {
        number("xMm", "Position along the rail", 0.0, "mm", "Where the module's alignment corner sits on the rail. The module is placed on the first rail in the document.");
        number("screwAdvanceMm", "Friction screw advance", 0.0, "mm", "0 to 0.9 mm; about 0.7 mm touches the rail flange.");
    }
    form->addNote("dinNote", "The hook, spring clip, release lug and screw block keep fixed positions from the alignment corner, so they never change with these dimensions. Tabs are edited with the cad_din tool.", 3);
}

// Lettering fields (CadText.h). The same feature definition is edited by the cad_text tool; Preview shows an isolated draft.
void CadWorkspacePanel::addTextFields()
{
    const auto p = modelingSettings;
    const auto number = [&](const char* key, const char* caption, double value, const char* unit, const char* tip) { form->addNumber(juce::String("adv_") + key, caption, value, unit, tip, 3); };
    form->addMultiline("advTextContent", "Text", p["text"].toString(), "The lettering. Press Return for a new line. Uppercase, lowercase, digits and punctuation are supported.");
    form->addChoice("advTextFont", "Font", { "Sans-serif", "Condensed", "Monospaced", "Stencil" }, juce::StringArray { "sans", "condensed", "monospaced", "stencil" }.indexOf(p["font"].toString()), "Stencil keeps the inside of letters such as O, A and B attached to the letter by bridges, so they can be cut out.");
    number("heightMm", "Text height", (double) p["heightMm"], "mm", "Height of the capital letters.");
    number("spacingPercent", "Character spacing", (double) p["spacingPercent"], "%", "Extra space between characters, as a percentage of the text height. Negative values tighten.");
    number("lineSpacingPercent", "Line spacing", (double) p["lineSpacingPercent"], "%", "Distance between baselines of multiple lines, as a percentage of the text height.");
    form->addChoice("advTextAlign", "Alignment", { "Left", "Center", "Right" }, juce::StringArray { "left", "center", "right" }.indexOf(p["align"].toString()), "Alignment about the text anchor point.");
    form->addChoice("advTextOperation", "Operation", { "Extruded text (new solid)", "Raised / embossed", "Engraved", "Recessed with inlay solid" }, juce::StringArray { "extrude", "emboss", "engrave", "inlay" }.indexOf(p["operation"].toString()), "Extruded text is a standalone solid. Raised adds to the body; engraved cuts into it. Recessed cuts the body and also makes a separate matching letter solid you can give another material or colour.");
    number("depthMm", "Height / depth", (double) p["depthMm"], "mm", "Thickness of extruded text, raised height, engraving depth or recess depth.");
    number("clearanceMm", "Fit clearance", (double) p["clearanceMm"], "mm", "Inlay only: the inlay letters are made this much smaller on every side than the recess.");
    const auto reference = p["reference"];
    form->addChoice("advTextPlane", "Placed on", { "XY plane", "XZ plane", "YZ plane", "Planar face" }, juce::StringArray { "XY", "XZ", "YZ", "face" }.indexOf(reference["type"].toString()), "The plane the lettering lies on; it reads correctly viewed from the plane's outward side.");
    form->addButton("advTextPick", "Pick planar face...", [this]
    {
        juce::String ignored; const auto current = readModelingForm(ignored); if (current.isObject()) modelingSettings = current;
        clearModelingView(); modelingPick = "reference"; if (selection != nullptr) selection->setMode(djehuti::cad::CadSelection::Mode::face); showModelingSources();
        setMessage("Click a planar face of the model to place the text on.", 0);
    }, "Choose a persistently named planar face; the text follows it if the model changes.");
    form->addNote("advTextFace", reference["face"].toString().isNotEmpty() ? "Face: " + featureName(reference["feature"].toString()) + " / " + reference["face"].toString() : juce::String("No face chosen yet."), 2);
    form->addSlot("advTextTarget", "Body", p["target"].toString().isEmpty() ? juce::String("Choose body") : featureName(p["target"].toString()), accentColour, p["target"].toString().isEmpty(), [this]
    {
        juce::String ignored; const auto current = readModelingForm(ignored); if (current.isObject()) modelingSettings = current;
        clearModelingView(); modelingPick = "target"; if (selection != nullptr) selection->setMode(djehuti::cad::CadSelection::Mode::body); showModelingSources();
        setMessage("Choose the body to raise, engrave or inlay the lettering on.", 0);
    }, "The body the lettering is added to or cut from.");
    number("uMm", "Position across", (double) p["uMm"], "mm", "Anchor offset along the text direction, from the face centre or plane origin.");
    number("vMm", "Position up", (double) p["vMm"], "mm", "Anchor offset perpendicular to the text direction.");
    number("rotationDegrees", "Rotation", (double) p["rotationDegrees"], "deg", "Rotation about the plane normal.");
    form->addToggle("advTextReverse", "Flip to the other side", (bool) reference.getProperty("reverse", false), "Place the text on the opposite side of the plane.");
    form->addNote("advTextNote", "The text is a real, editable solid feature: change any value later and it regenerates. Inlay creates a second, separate lettering solid.", 3);
    form->addButton("modelingPreview", "Preview", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->previewModeling(); }); }, "Evaluate and display an isolated draft without live document or Undo changes.");
    form->addButton("modelingClearPreview", "Clear preview", [this] { clearModelingView(); showModelingSources(); validateTask(); }, "Restore the source geometry for picking.");
}

void CadWorkspacePanel::readTextForm(juce::var& p, juce::String& error) const
{
    juce::ignoreUnused(error);
    auto* o = p.getDynamicObject();
    const auto pick = [&](const char* field, const juce::StringArray& values) { return values[juce::jlimit(0, values.size() - 1, form->choice(field))]; };
    if (auto* editor = dynamic_cast<juce::TextEditor*>(form->control("advTextContent"))) o->setProperty("text", editor->getText());
    o->setProperty("font", pick("advTextFont", { "sans", "condensed", "monospaced", "stencil" }));
    o->setProperty("align", pick("advTextAlign", { "left", "center", "right" }));
    const auto operation = pick("advTextOperation", { "extrude", "emboss", "engrave", "inlay" });
    o->setProperty("operation", operation);
    auto reference = juce::var(new juce::DynamicObject());
    const auto plane = pick("advTextPlane", { "XY", "XZ", "YZ", "face" });
    reference.getDynamicObject()->setProperty("type", plane);
    reference.getDynamicObject()->setProperty("reverse", form->toggle("advTextReverse"));
    reference.getDynamicObject()->setProperty("feature", plane == "face" ? p["reference"]["feature"].toString() : juce::String());
    reference.getDynamicObject()->setProperty("face", plane == "face" ? p["reference"]["face"].toString() : juce::String());
    o->setProperty("reference", reference);
    auto target = p["target"].toString();
    if (operation == "extrude") target = {};
    else if (target.isEmpty() && plane == "face") target = p["reference"]["feature"].toString();
    o->setProperty("target", target);
}

// Parametric T-slot rail fields: the same feature definition the cad_tslot tool edits.
void CadWorkspacePanel::addTSlotFields()
{
    const auto p = modelingSettings;
    const auto number = [&](const char* key, const char* caption, double value, const char* unit, const char* tip, int decimals) { form->addNumber(juce::String("adv_") + key, caption, value, unit, tip, decimals); };
    number("widthMm", "Rail width", (double) p["widthMm"], "mm", "Overall cross-section width (along Y), 10 to 200 mm.", 2);
    number("heightMm", "Rail height", (double) p["heightMm"], "mm", "Overall cross-section height (along Z), 10 to 200 mm.", 2);
    number("lengthMm", "Rail length", (double) p["lengthMm"], "mm", "Rail length along X, 10 to 3000 mm.", 2);
    number("slotsTop", "Top slots", (double) p["slotsTop"], "", "T-slots on the top (+Z) face, 0 to 8 depending on the width.", 0);
    number("slotsBottom", "Bottom slots", (double) p["slotsBottom"], "", "T-slots on the bottom (-Z) face.", 0);
    number("slotsLeft", "Left slots", (double) p["slotsLeft"], "", "T-slots on the left (-Y) face, depending on the height.", 0);
    number("slotsRight", "Right slots", (double) p["slotsRight"], "", "T-slots on the right (+Y) face.", 0);
    number("slotOpeningMm", "Slot opening", (double) p["slotOpeningMm"], "mm", "Width of the slot mouth.", 2);
    number("slotLipMm", "Slot lip thickness", (double) p["slotLipMm"], "mm", "Thickness of the lips that retain the T-nut.", 2);
    number("slotHeadWidthMm", "Slot head width", (double) p["slotHeadWidthMm"], "mm", "Width of the cavity behind the lips.", 2);
    number("slotHeadStraightMm", "Slot head straight depth", (double) p["slotHeadStraightMm"], "mm", "Depth of the cavity's straight walls before the 45 degree walls begin.", 2);
    number("slotDepthMm", "Slot depth", (double) p["slotDepthMm"], "mm", "Depth from the face to the slot floor.", 2);
    form->addChoice("advConstruction", "Construction", { "One piece", "Two halves (printed flat)" }, p["construction"].toString() == "twoHalf" ? 1 : 0, "Two halves splits the rail on its mid plane for flat printing; it needs slots on the top and bottom faces only.");
    number("printableLengthMm", "Printable section length", (double) p["printableLengthMm"], "mm", "Longest printed piece (two-halves construction).", 2);
    number("overlapMm", "Joint overlap", (double) p["overlapMm"], "mm", "How far the joints of the two halves are staggered.", 2);
    number("snapPinSpacingMm", "Snap pin spacing", (double) p["snapPinSpacingMm"], "mm", "Distance between snap arms along an overlap.", 2);
    number("snapArmLengthMm", "Snap arm length", (double) p["snapArmLengthMm"], "mm", "Length of each flexing arm; longer arms flex with less strain.", 2);
    number("snapArmWidthMm", "Snap arm width", (double) p["snapArmWidthMm"], "mm", "Thickness of the arm in its bending direction.", 2);
    number("snapSlitMm", "Snap slit width", (double) p["snapSlitMm"], "mm", "Gap each side of the arm.", 2);
    number("snapHookHeightMm", "Snap hook height", (double) p["snapHookHeightMm"], "mm", "Height of the hook (neck plus barb).", 2);
    number("snapLipMm", "Snap lip", (double) p["snapLipMm"], "mm", "How far the barb sticks out; sets the arm deflection.", 2);
    number("snapHookLengthMm", "Snap hook length", (double) p["snapHookLengthMm"], "mm", "Hook length along the rail.", 2);
    number("assemblyClearanceMm", "Assembly clearance", (double) p["assemblyClearanceMm"], "mm", "Fit allowance between hooks and sockets.", 2);
    number("snapEndMarginMm", "Snap end margin", (double) p["snapEndMarginMm"], "mm", "Least distance from a snap arm to a piece end.", 2);
    juce::StringArray names { "(no material)" }; int selected = 0, index = 1;
    for (const auto& m : service->document().materialsData().materials) { names.add(m.name); if (m.id == p["material"].toString()) selected = index; ++index; }
    form->addChoice("advMaterial", "Material", names, selected, "Document material assigned to the rail. Create or import materials first (Materials manager).");
    form->addNote("tslotNote", "Original profile design, not a manufacturer's. Every cavity keeps at least 1.6 mm of material; the form refuses counts or sizes that do not fit. Strength is not validated.", 3);
}

void CadWorkspacePanel::addGearFields()
{
    const auto p=modelingSettings;
    form->addHeader("Involute spur gear");
    form->addNote({},"External involute spur gear. Bevel and worm gears are later stages.",1);
    form->addNumber("adv_teeth","Teeth",(double)p["teeth"],{},"Number of teeth, a whole number from 5 to 400.",0);
    form->addNumber("adv_module","Module",(double)p["module"],"mm","Pitch diameter divided by the tooth count. Mating gears share the module.");
    form->addNumber("adv_pressureAngleDegrees","Pressure angle",(double)p["pressureAngleDegrees"],"deg","Usually 20 degrees. Mating gears share the pressure angle.");
    form->addNumber("adv_faceWidth","Face width",(double)p["faceWidth"],"mm","Axial tooth length, along +Z from the gear origin.");
    form->addNumber("adv_boreDiameter","Bore diameter",(double)p["boreDiameter"],"mm","Shaft bore; 0 makes a solid gear.");
    form->addHeader("Tooth form");
    form->addNumber("adv_backlash","Backlash allowance",(double)p["backlash"],"mm","Circular thinning of each tooth at the pitch circle. A pair's backlash is the sum of both gears.");
    form->addNumber("adv_profileShift","Profile shift (x)",(double)p["profileShift"],{},"Moves the tooth outward (positive) or inward, in modules. Positive shift avoids undercut on small pinions.");
    form->addNumber("adv_addendumCoefficient","Addendum coefficient",(double)p["addendumCoefficient"],{},"Tip height above the pitch circle in modules (standard 1).");
    form->addNumber("adv_dedendumCoefficient","Dedendum coefficient",(double)p["dedendumCoefficient"],{},"Root depth below the pitch circle in modules (standard 1.25).");
    form->addNumber("adv_rootFilletCoefficient","Root fillet coefficient",(double)p["rootFilletCoefficient"],{},"Root fillet radius in modules, at most dedendum minus addendum.");
    form->addNote("gearDerived",gearDerivedText(p),4);
    const auto mate=p["pair"]["mate"].toString();
    if(editingModelingId.isNotEmpty()&&mate.isNotEmpty())
        form->addNote({},"Paired with "+featureName(mate)+". Changing teeth, module, pressure angle or profile shift here breaks the pair; use Edit Gear Pair to keep both gears compatible.",3);
    form->addButton("modelingPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewModeling();});},"Evaluate and display an isolated draft without live document or Undo changes.");
    form->addButton("modelingClearPreview","Clear preview",[this]{clearModelingView();validateTask();},"Restore the model view.");
}

void CadWorkspacePanel::addGearPairFields()
{
    const auto p=gearPairSettings;const bool editing=editingGearPairId.isNotEmpty();
    form->addHeader("Shared tooth system");
    form->addNumber("gpModule","Module",(double)p["module"],"mm","Shared by both gears.");
    form->addNumber("gpPressure","Pressure angle",(double)p["pressureAngleDegrees"],"deg","Shared by both gears; usually 20 degrees.");
    form->addNumber("gpFaceWidth","Face width",(double)p["faceWidth"],"mm","Axial tooth length of both gears.");
    form->addNumber("gpBacklash","Total backlash",(double)p["backlash"],"mm","Total circular backlash; half is applied to each gear.");
    form->addNumber("gpAddendum","Addendum coefficient",(double)p["addendumCoefficient"],{},"Tip height in modules (standard 1).");
    form->addNumber("gpDedendum","Dedendum coefficient",(double)p["dedendumCoefficient"],{},"Root depth in modules (standard 1.25).");
    form->addNumber("gpFillet","Root fillet coefficient",(double)p["rootFilletCoefficient"],{},"Root fillet radius in modules.");
    for(const auto* key:{"gearA","gearB"})
    {
        const bool a=juce::String(key)=="gearA";const auto g=p[key];const juce::String suffix=a?"A":"B";
        form->addHeader(a?"Gear A (driver)":"Gear B (driven)");
        form->addNumber("gpTeeth"+suffix,"Teeth",(double)g["teeth"],{},"Whole number from 5 to 400.",0);
        form->addNumber("gpShift"+suffix,"Profile shift (x)",(double)g["profileShift"],{},"Profile shift coefficient; the centre distance follows the combined shift.");
        form->addNumber("gpBore"+suffix,"Bore diameter",(double)g["boreDiameter"],"mm","Shaft bore; 0 makes a solid gear.");
    }
    form->addHeader("Placement");
    const auto origin=p["origin"];
    for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber("gpOrigin"+letter,"Gear A axis "+letter,(double)origin[i],"mm","Position of gear A's axis; both shafts are parallel to Z.");}
    form->addNumber("gpLine","Line of centres",(double)p["lineOfCentersDegrees"],"deg","Direction from gear A to gear B in the XY plane.");
    form->addToggle("gpMechanism",editing?"Create missing joints and coupling":"Create joints and gear coupling",p["mechanism"].toString()=="create","Adds an assembly instance and a world revolute joint per gear (A driver, B dependent) and a gear coupling with ratio -teethA/teethB.");
    form->addNote("gearPairDerived",{},4);
    form->addButton("gearPairPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewGearPair();});},"Evaluate both gears on an isolated draft without changing the document.");
    form->addButton("gearPairClearPreview","Clear preview",[this]{clearGearPairView();validateTask();},"Restore the model view.");
}

juce::var CadWorkspacePanel::readGearPairForm(juce::String& error) const
{
    auto r=juce::JSON::parse(juce::JSON::toString(gearPairSettings,false,17));
    if(!r.isObject())r=djehuti::cad::gear::pairDefaults();
    if(form==nullptr)return r;
    const auto read=[&](const juce::String& field,const juce::String& label,double& value){if(!form->numberValid(field)){if(error.isEmpty())error=label+" must be a number.";return false;}value=form->number(field);return true;};
    const std::pair<const char*,const char*> shared[]{{"gpModule","module"},{"gpPressure","pressureAngleDegrees"},{"gpFaceWidth","faceWidth"},{"gpBacklash","backlash"},{"gpAddendum","addendumCoefficient"},{"gpDedendum","dedendumCoefficient"},{"gpFillet","rootFilletCoefficient"}};
    for(const auto& [field,key]:shared){double v=0;if(read(field,key,v))r.getDynamicObject()->setProperty(key,v);}
    for(const auto* key:{"gearA","gearB"})
    {
        const juce::String suffix=juce::String(key)=="gearA"?"A":"B";auto g=r[key];if(!g.isObject()){g=juce::var(new juce::DynamicObject());r.getDynamicObject()->setProperty(key,g);}
        double v=0;if(read("gpTeeth"+suffix,"Gear "+suffix+" teeth",v))g.getDynamicObject()->setProperty("teeth",v);
        if(read("gpShift"+suffix,"Gear "+suffix+" profile shift",v))g.getDynamicObject()->setProperty("profileShift",v);
        if(read("gpBore"+suffix,"Gear "+suffix+" bore",v))g.getDynamicObject()->setProperty("boreDiameter",v);
    }
    juce::Array<juce::var> origin;for(const auto* letter:{"X","Y","Z"}){double v=0;read(juce::String("gpOrigin")+letter,"Origin",v);origin.add(v);}
    r.getDynamicObject()->setProperty("origin",origin);
    double line=0;if(read("gpLine","Line of centres",line))r.getDynamicObject()->setProperty("lineOfCentersDegrees",line);
    const bool mechanism=form->toggle("gpMechanism");
    r.getDynamicObject()->setProperty("mechanism",mechanism?"create":editingGearPairId.isNotEmpty()?"keep":"none");
    if(error.isEmpty()){djehuti::cad::gear::PairPlan plan;djehuti::cad::gear::planPair(r,plan,error);}
    return r;
}

void CadWorkspacePanel::previewGearPair()
{
    juce::String error;const auto p=readGearPairForm(error);if(error.isNotEmpty()){showError(error);return;}
    auto* a=new juce::DynamicObject();a->setProperty("id",editingGearPairId);a->setProperty("parameters",p);juce::var details;
    const auto view=service->document().gearPairPreview(juce::var(a),details,error);if(view==nullptr){showError(error);return;}
    modelView.setSnapshot(view);gearPairPreviewActive=true;wakeFrames();
    setMessage("Preview: centre distance "+juce::String((double)details["plan"]["centreDistance"],4)+" mm. Apply commits; Cancel restores the model.",0);
}

void CadWorkspacePanel::clearGearPairView()
{
    if(!gearPairPreviewActive)return;gearPairPreviewActive=false;modelView.setSnapshot(service->snapshot());wakeFrames();
}

void CadWorkspacePanel::readSurfaceForm(juce::var& p,juce::String& error) const
{
    const auto choice=[&](const char* field,const char* key,const juce::StringArray& values)
    {if(form->control(field)!=nullptr)p.getDynamicObject()->setProperty(key,values[juce::jlimit(0,values.size()-1,form->choice(field))]);};
    choice("surfMethod","method",{"planar","extrude","revolve","ruled","sweep","loft"});choice("surfDirection","direction",{"positive","negative","symmetric"});
    const auto vector=[&](const juce::String& prefix,const char* key)
    {
        if(form->control(prefix+"X")==nullptr)return;juce::Array<juce::var> values;
        for(const auto* letter:{"X","Y","Z"}){if(!form->numberValid(prefix+letter)){error="Surface coordinates and vectors must be finite numbers.";return;}values.add(form->number(prefix+letter));}
        p.getDynamicObject()->setProperty(key,values);
    };
    if(modelingKind=="surface")
    {
        for(const auto* key:{"source","secondSource"})
        {
            const auto field=juce::String(key)=="source"?"surfSourceReverse":"surfSecondReverse";if(form->control(field)){auto ref=surfaceUiSource(p,juce::String(key)=="secondSource");ref.getDynamicObject()->setProperty("reverse",form->toggle(field));p.getDynamicObject()->setProperty(key,ref);}
        }
        vector("surfExtrude","direction");
        if(form->control("surfAxis")!=nullptr)
        {
            auto axis=juce::var(new juce::DynamicObject());const juce::StringArray types{"sketchU","sketchV","worldX","worldY","worldZ","custom","sketchLine"};axis.getDynamicObject()->setProperty("type",types[form->choice("surfAxis")]);
            for(const auto* key:{"sketch","entity"})if(p["axis"].hasProperty(key))axis.getDynamicObject()->setProperty(key,p["axis"][key]);
            for(const auto* key:{"origin","direction"}){juce::Array<juce::var> values;for(const auto* letter:{"X","Y","Z"}){const auto field=juce::String("surfAxis")+key+letter;if(!form->numberValid(field)){error="Axis origin and direction must be numeric.";return;}values.add(form->number(field));}axis.getDynamicObject()->setProperty(key,values);}p.getDynamicObject()->setProperty("axis",axis);
        }
    }
    if(modelingKind=="surface_trim")vector("surfSeed","seed");
    if(modelingKind=="surface_extend")
    {juce::Array<juce::var> sides;for(int i=0;i<4;++i)sides.add(form->toggle("surfSide"+juce::String(i)));p.getDynamicObject()->setProperty("sides",sides);}
}

void CadWorkspacePanel::addSurfaceFields()
{
    const auto p=modelingSettings;const auto begin=[this](const juce::String& role,djehuti::cad::CadSelection::Mode mode)
    {juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;clearModelingView();modelingPick=role;if(selection!=nullptr)selection->setMode(mode);showModelingSources();setMessage(role=="seed"?"Click inside the trim region, then choose Keep/Remove and Preview.":"Choose the "+role+" in the tree or model view.",0);};
    const auto slot=[&](const char* key,const char* label,const juce::String& text,const char* role,djehuti::cad::CadSelection::Mode mode=djehuti::cad::CadSelection::Mode::body)
    {form->addSlot(key,label,text.isEmpty()?juce::String("Choose ")+label:text,accentColour,text.isEmpty(),[begin,role,mode]{begin(role,mode);},"Choose a managed source or a named face. Tree selection chooses the entire feature.");};
    const auto number=[&](const char* key,const char* caption,const char* unit,const char* tip){form->addNumber(juce::String("adv_")+key,caption,(double)p[key],unit,tip,12);};
    const auto vector=[&](const char* prefix,const char* label,const juce::var& value,const char* unit)
    {for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber(juce::String(prefix)+letter,juce::String(label)+" "+letter,(double)value[i],unit,"World coordinates; vectors are normalized by the geometry command.",12);}};
    if(modelingKind=="surface")
    {
        auto& method=form->addChoice("surfMethod","Surface method",{"Planar Surface","Extruded Surface","Revolved Surface","Ruled Surface","Swept surface","Lofted surface"},juce::StringArray{"planar","extrude","revolve","ruled","sweep","loft"}.indexOf(p["method"].toString()),"Create a face or open shell; caps and solid conversion are separate operations.");
        method.onChange=[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe==nullptr)return;juce::String ignored;auto values=safe->readModelingForm(ignored);if(values.isObject())safe->modelingSettings=values;if(phaseOneSurface(safe->modelingSettings))safe->modelingPick="surfaceSource";safe->clearModelingView();safe->rebuildTaskPanel(false);safe->showModelingSources();if(safe->surfacePreviewWanted){safe->surfacePreviewDue=juce::Time::getMillisecondCounterHiRes()+250;safe->wakeFrames();}});};
        form->addToggle("adv_flipNormals","Flip surface normals",(bool)p["flipNormals"],"Reverse the source-oriented surface normals. Positive and negative thickening follow these normals.");
        const auto kind=p["method"].toString();
        if(phaseOneSurface(p))
        {
            const auto sourceRow=[&](bool second)
            {
                const auto ref=surfaceUiSource(p,second);const auto id=ref["sketch"].toString().isNotEmpty()?ref["sketch"].toString():ref["feature"].toString();const auto ids=ref[ref["sketch"].toString().isNotEmpty()?"entities":"edges"];
                slot(second?"surfSecondSource":"advProfile",second?"Second curve / wire":"Source curve / wire",id.isEmpty()?juce::String():featureName(id)+(ids.size()>0?" ("+juce::String(ids.size())+" selected)":" (all profile curves)"),second?"surfaceSecond":"surfaceSource",djehuti::cad::CadSelection::Mode::edge);
                form->addToggle(second?"surfSecondReverse":"surfSourceReverse",second?"Reverse second curve":"Reverse source curve",(bool)ref.getProperty("reverse",false),"Reverse curve traversal/correspondence without changing the source geometry.");
                if(id.isNotEmpty())form->addButton(second?"surfClearSecond":"surfClearSource",second?"Replace second curve...":"Replace source...",[this,second,begin]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),second,begin]{if(!safe)return;juce::String ignored;auto values=safe->readModelingForm(ignored);if(values.isObject())safe->modelingSettings=values;safe->modelingSettings.getDynamicObject()->setProperty(second?"secondSource":"source",juce::var(new juce::DynamicObject()));if(!second){safe->modelingSettings.getDynamicObject()->setProperty("profile","");safe->modelingSettings.getDynamicObject()->setProperty("profileEntities",juce::Array<juce::var>());}safe->clearModelingView();safe->rebuildTaskPanel(false);begin(second?"surfaceSecond":"surfaceSource",djehuti::cad::CadSelection::Mode::edge);});},"Clear the current reference, then select another sketch or connected edge chain.");
            };
            sourceRow(false);if(kind=="ruled"){sourceRow(true);form->addNote({},"Select two open curves or two closed wires with matching segment counts. Reverse either curve to change correspondence; Preview checks compatibility.",3);}
            form->addNote({},kind=="planar"?"Choose a whole sketch or its closed contour entities in the tree; model edges can define a closed planar wire.":"Choose a sketch, individual sketch entities in the tree, or connected model edges. Click additional entities/edges to toggle them. Construction curves are excluded.",3);
        }
        if(kind=="extrude"){number("distance","Signed distance","mm","Distance along the normalized world direction; the profile may be open or closed.");vector("surfExtrude","Direction",p["direction"],"");form->addButton("surfSketchNormal","Use source sketch normal",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(!safe)return;juce::String error;auto values=safe->readModelingForm(error);const auto ref=surfaceUiSource(values);djehuti::cad::CadSketchFrame frame;if(!safe->service->document().sketchFrame(ref["sketch"].toString(),frame)){safe->showError("Select a sketch source before using its normal.");return;}values.getDynamicObject()->setProperty("direction",juce::Array<juce::var>{frame.normal.X(),frame.normal.Y(),frame.normal.Z()});safe->modelingSettings=values;safe->clearModelingView();safe->rebuildTaskPanel(false);});},"Set extrusion direction to the resolved source sketch normal.");}
        if(kind=="revolve")
        {
            const auto axis=p["axis"];const auto axisDefaults=djehuti::cad::revolveParametersToJson(djehuti::cad::CadRevolveParameters())["axis"];form->addChoice("surfAxis","Axis",{"Sketch U","Sketch V","World X","World Y","World Z","Custom","Selected sketch line"},juce::StringArray{"sketchU","sketchV","worldX","worldY","worldZ","custom","sketchLine"}.indexOf(axis["type"].toString()),"The axis must lie in the sketch plane.");
            for(const auto* key:{"origin","direction"}){const auto values=axis[key].isArray()&&axis[key].size()==3?axis[key]:axisDefaults[key];for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber(juce::String("surfAxis")+key+letter,juce::String("Axis ")+key+" "+letter,(double)values[i],juce::String(key)=="origin"?"mm":"","Used by Custom axis.",12);}}
            slot("surfAxisLine","Axis line",axis["entity"].toString(),"surfaceAxis",djehuti::cad::CadSelection::Mode::edge);
            number("angleDegrees","Revolution angle","deg","Partial or full revolution, greater than zero and at most 360 degrees.");form->addToggle("adv_reverse","Reverse revolution",(bool)p["reverse"],"Reverse the axis direction.");
        }
        if(kind=="sweep"||kind=="loft")return; // The shared solid-tool form supplies the identical path/section controls.
    }
    else if(modelingKind=="surface_sew")
    {
        slot("surfSources","Surfaces / faces",juce::String(p["sources"].size())+" selected","sources",djehuti::cad::CadSelection::Mode::face);
        for(int i=0;i<p["sources"].size();++i)
        {
            const auto ref=p["sources"][i];const auto id=ref.isObject()?ref["feature"].toString():ref.toString();form->addNote({},featureName(id)+(ref.isObject()?" — "+ref["face"].toString():juce::String()),2);
            form->addButton("surfRemove"+juce::String(i),"Remove source",[this,i]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),i]{if(safe==nullptr)return;juce::String ignored;auto values=safe->readModelingForm(ignored);if(!values.isObject())return;values["sources"].getArray()->remove(i);safe->modelingSettings=values;safe->clearModelingView();safe->rebuildTaskPanel(false);safe->showModelingSources();});},"Remove this reference from the sewing operation.");
        }
        number("tolerance","Sew tolerance","mm","Engineering tolerance: 0.0000001 to 0.1 mm. Sewing preserves an open shell and never automatically solidifies it.");
    }
    else
    {
        const auto id=p["target"].toString();slot("advTarget",modelingKind=="surface_hollow"?"Solid body":"Surface / shell",id.isEmpty()?juce::String():featureName(id)+(p["face"].toString().isEmpty()?juce::String():" — "+p["face"].toString()),"target",modelingKind=="surface_solidify"||modelingKind=="surface_hollow"?djehuti::cad::CadSelection::Mode::body:djehuti::cad::CadSelection::Mode::face);
        if(modelingKind=="surface_trim"||modelingKind=="surface_split")
        {
            const auto tool=p["tool"];slot("surfTool","Cutting curves / surface",tool["sketch"].toString().isNotEmpty()?featureName(tool["sketch"].toString()):tool["feature"].toString().isNotEmpty()?featureName(tool["feature"].toString()):juce::String(),"tool",djehuti::cad::CadSelection::Mode::edge);
            form->addButton("surfToolFace","Pick intersecting face...",[begin]{begin("tool",djehuti::cad::CadSelection::Mode::face);},"Select a named face that crosses the source surface.");
            form->addNote({},"Choose a sketch or its individual curves in the tree, connected model edges in the viewport, or an intersecting surface. Preview shows the resulting regions.",3);
            if(modelingKind=="surface_trim")
            {form->addButton("surfPickRegion","Pick trim region...",[begin]{begin("seed",djehuti::cad::CadSelection::Mode::face);},"Click the region interior; the exact surface point is stored in world coordinates.");
             vector("surfSeed","Region point",p["seed"],"mm");form->addToggle("adv_keep","Keep selected region",(bool)p["keep"],"Enabled keeps the region containing the point; disabled removes it.");}
            else form->addNote({},"Apply creates a hidden Split operation and independently selectable region features. Edit the operation to change the cutter.",3);
        }
        if(modelingKind=="surface_extend")
        {
            slot("surfBoundary","Boundary edge",p["boundary"].toString(),"boundary",djehuti::cad::CadSelection::Mode::edge);
            slot("surfToward","Toward curve / edge",p["toward"]["sketch"].toString().isNotEmpty()?featureName(p["toward"]["sketch"].toString()):p["toward"]["feature"].toString().isNotEmpty()?featureName(p["toward"]["feature"].toString()):juce::String(),"toward",djehuti::cad::CadSelection::Mode::edge);
            number("distance","Extension distance","mm","Extend the picked boundary on its natural surface. A selected target curve/edge determines the distance when valid.");
            for(int i=0;i<4;++i)form->addToggle("surfSide"+juce::String(i),juce::StringArray{"U minimum","U maximum","V minimum","V maximum"}[i],(bool)p["sides"][i],"Extend this surface-parameter boundary by the specified distance.");
            form->addNote({},"A picked boundary overrides U/V switches. Without a picked edge, the U/V switches preserve the earlier workflow. Trimmed or nonrectangular boundaries are unsupported.",3);
        }
        if(modelingKind=="surface_thicken")
        {number("thickness","Thickness","mm","Positive magnitude, measured along oriented surface normals. Invalid/self-intersecting offsets fail atomically.");form->addChoice("surfDirection","Thickness direction",{"Positive normal","Negative normal","Symmetric"},juce::StringArray{"positive","negative","symmetric"}.indexOf(p["direction"].toString()),"Symmetric places half the thickness on each side.");}
        if(modelingKind=="surface_offset")number("distance","Signed offset","mm","Positive or negative distance along the oriented source face normal. The result remains a surface.");
        if(modelingKind=="surface_hollow")
        {
            number("thickness","Wall thickness","mm","Hollow inward from the existing exterior surface.");
            slot("surfRemoveFaces","Faces to remove",juce::String(p["removeFaces"].size())+" selected","removeFaces",djehuti::cad::CadSelection::Mode::face);
            for(int i=0;i<p["removeFaces"].size();++i)
            {form->addNote({},p["removeFaces"][i].toString(),2);form->addButton("surfRemoveFace"+juce::String(i),"Keep this face",[this,i]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),i]{if(!safe)return;juce::String ignored;auto values=safe->readModelingForm(ignored);if(!values.isObject())return;values["removeFaces"].getArray()->remove(i);safe->modelingSettings=values;safe->clearModelingView();safe->rebuildTaskPanel(false);});},"Remove this face from the openings list.");}
            form->addNote({},"Leave the list empty for a sealed cavity. Click selected faces again to toggle openings.",3);
        }
    }
    form->addButton("modelingPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewModeling();});},"Show an isolated surface/solid draft using the shared command.");
    form->addButton("modelingClearPreview","Clear preview",[this]{surfacePreviewWanted=false;surfacePreviewDue=0;clearModelingView();showModelingSources();validateTask();},"Restore the live model for source selection.");
}

bool CadWorkspacePanel::pickSurface(const djehuti::cad::CadPick& pick)
{
    if(modelingKind=="surface"&&phaseOneSurface(modelingSettings))return pickSurfaceCurve(pick);
    if(modelingPick!="target"&&modelingPick!="sources"&&modelingPick!="tool"&&modelingPick!="seed"&&modelingPick!="boundary"&&modelingPick!="toward"&&modelingPick!="removeFaces")return false;
    juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;auto* o=modelingSettings.getDynamicObject();
    const auto* f=service->document().find(pick.featureId);if(f==nullptr)return true;
    djehuti::cad::CadFaceInfo info;juce::String error;const bool face=pick.face>=0&&service->document().describeFace(pick.featureId,pick.face,info,error)&&info.token.isNotEmpty();
    if(modelingPick=="removeFaces")
    {
        if(pick.featureId!=modelingSettings["target"].toString()||!face){showError("Pick a persistently named face on the chosen solid.");return true;}
        auto selected=modelingSettings["removeFaces"];bool found=false;for(int i=0;i<selected.size();++i)if(selected[i].toString()==info.token){selected.getArray()->remove(i);found=true;break;}if(!found)selected.append(info.token);o->setProperty("removeFaces",selected);
    }
    else if(modelingPick=="seed")
    {
        if(pick.featureId!=modelingSettings["target"].toString()||!face||!pick.hasPoint){showError("Click a point on the target surface in a model view, or enter its world coordinates.");return true;}
        int i=0;TopoDS_Face target;for(TopExp_Explorer e(f->shape,TopAbs_FACE);e.More();e.Next(),++i)if(i==pick.face)target=TopoDS::Face(e.Current());
        BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(gp_Pnt(pick.point[0],pick.point[1],pick.point[2])).Vertex(),target);distance.Perform();
        if(!distance.IsDone()||distance.NbSolution()<1){showError("The picked region point could not be projected onto the surface.");return true;}const auto point=distance.PointOnShape2(1);o->setProperty("seed",juce::Array<juce::var>{point.X(),point.Y(),point.Z()});
    }
    else if(modelingPick=="boundary")
    {
        if(pick.featureId!=modelingSettings["target"].toString()||pick.edge<0){showError("Pick a boundary edge on the target surface.");return true;}
        auto* request=new juce::DynamicObject();request->setProperty("action","edges");request->setProperty("target",f->id);const auto edges=service->chamferCommand(request);
        if(!(bool)edges["ok"]||pick.edge>=edges["edges"].size()){showError("The boundary edge has no persistent reference.");return true;}
        o->setProperty("boundary",edges["edges"][pick.edge]["reference"]);
    }
    else if(modelingPick=="tool"||modelingPick=="toward")
    {
        auto tool=juce::var(new juce::DynamicObject());
        if(f->type=="sketch")tool.getDynamicObject()->setProperty("sketch",f->id);
        else
        {
            tool.getDynamicObject()->setProperty("feature",f->id);
            if(pick.edge>=0)
            {
                auto* request=new juce::DynamicObject();request->setProperty("action","edges");request->setProperty("target",f->id);const auto edges=service->chamferCommand(request);
                if(!(bool)edges["ok"]||pick.edge>=edges["edges"].size()){showError("The cutting edge has no persistent reference.");return true;}
                auto prior=modelingSettings[modelingPick.toRawUTF8()];auto selected=prior["feature"].toString()==f->id&&prior["edges"].isArray()?prior["edges"]:juce::var(juce::Array<juce::var>());
                const auto token=edges["edges"][pick.edge]["reference"];bool removed=false;for(int i=0;i<selected.size();++i)if(selected[i]==token){selected.getArray()->remove(i);removed=true;break;}if(!removed)selected.append(token);
                tool.getDynamicObject()->setProperty("edges",selected);
            }
            else if(face&&modelingPick=="tool")tool.getDynamicObject()->setProperty("face",info.token);
            else if(modelingPick=="toward"){showError("Pick a model edge or a sketch curve as the extension target.");return true;}
        }
        o->setProperty(modelingPick,tool);
    }
    else
    {
        if(f->type=="sketch"||(!face&&!TopExp_Explorer(f->shape,TopAbs_FACE).More())){showError("Choose a surface, shell or named face.");return true;}
        if(modelingKind=="surface_hollow"&&f->shape.ShapeType()!=TopAbs_SOLID){showError("Choose one closed solid body to hollow.");return true;}
        if(modelingPick=="sources")
        {
            juce::var ref=f->id;if(face){auto* value=new juce::DynamicObject();value->setProperty("feature",f->id);value->setProperty("face",info.token);ref=value;}
            auto list=modelingSettings["sources"];for(const auto& value:*list.getArray())if(juce::JSON::toString(value,true)==juce::JSON::toString(ref,true))return true;list.append(ref);o->setProperty("sources",list);
        }
        else {if(modelingKind=="surface_hollow"&&modelingSettings["target"].toString()!=f->id)o->setProperty("removeFaces",juce::Array<juce::var>());o->setProperty("target",f->id);if(modelingSettings.hasProperty("face"))o->setProperty("face",face?info.token:juce::String());}
    }
    clearModelingView();rebuildTaskPanel(false);showModelingSources();if(surfacePreviewWanted){surfacePreviewDue=juce::Time::getMillisecondCounterHiRes()+250;wakeFrames();}return true;
}

void CadWorkspacePanel::captureLoftSessionStart()
{
    auto* snapshot=new juce::DynamicObject();for(const auto* key:{"sections","offsets","reverseSections","seamAngles"}){auto values=modelingSettings[key];snapshot->setProperty(key,values.isArray()?juce::var(*values.getArray()):juce::var(juce::Array<juce::var>()));}loftSessionStart=juce::var(snapshot);
}

void CadWorkspacePanel::finishLoftSelection()
{
    if(modelingKind!="loft"||modelingPick!="sections")return;juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;modelingPick={};clearModelingView();rebuildTaskPanel(false);showModelingSources();setMessage(juce::String(modelingSettings["sections"].size())+" loft section"+(modelingSettings["sections"].size()==1?"":"s")+" selected. Press Ordered sections to add more.",0);
}

void CadWorkspacePanel::editLoftSection(int index,int action)
{
    juce::String ignored;auto p=readModelingForm(ignored);if(!p.isObject()||index<0||index>=p["sections"].size())return;const int next=index+action;if(action!=0&&(next<0||next>=p["sections"].size()))return;
    for(const auto* key:{"sections","offsets","reverseSections","seamAngles"})if(auto* values=p[key].getArray()){if(action==0)values->remove(index);else values->swap(index,next);}modelingSettings=p;clearModelingView();rebuildTaskPanel(false);showModelingSources();
}

void CadWorkspacePanel::pickModeling(const djehuti::cad::CadPick& pick)
{
    if(modelingKind=="gear"||!pick.valid()||pick.featureId==editingModelingId)return;if(modelingKind=="sweep"&&modelingPick!="profile"&&modelingPick!="path")return;if(modelingKind=="loft"&&modelingPick!="sections")return;if(djehuti::cad::isSurfaceType(modelingKind)&&pickSurface(pick))return;juce::String ignored;const auto current=readModelingForm(ignored);if(current.isObject())modelingSettings=current;auto* o=modelingSettings.getDynamicObject();const auto* sketch=service->document().findSketch(pick.featureId);
    if(modelingPick=="profile"||modelingPick=="region"||modelingPick=="sections")
    {
        if(sketch==nullptr){showError("Choose a sketch in the feature tree.");return;}
        if(modelingPick=="sections"){auto list=modelingSettings["sections"];for(const auto& id:*list.getArray())if(id.toString()==pick.featureId)return;list.append(pick.featureId);o->setProperty("sections",list);for(const auto* key:{"offsets","reverseSections","seamAngles"}){auto values=modelingSettings[key];values.append(juce::String(key)=="reverseSections"?juce::var(false):juce::var(0));o->setProperty(key,values);}}
        else o->setProperty(modelingPick,pick.featureId);
    }
    else if(modelingPick=="target")
    {if(!isSolid(pick.featureId)){showError("Choose an existing solid target.");return;}o->setProperty("target",pick.featureId);if(modelingKind=="mill")defaultMillFace(pick.featureId);}
    else if(modelingPick=="reference")
    {djehuti::cad::CadFaceInfo face;juce::String error;if(pick.face<0||!service->document().describeFace(pick.featureId,pick.face,face,error)||!face.planar||face.token.isEmpty()){showError("Choose a persistently named planar entry face.");return;}auto* r=new juce::DynamicObject();r->setProperty("type","face");r->setProperty("feature",pick.featureId);r->setProperty("face",face.token);o->setProperty("reference",r);if(modelingSettings["target"].toString().isEmpty())o->setProperty("target",pick.featureId);}
    else if(modelingPick=="path")
    {
        if(sketch!=nullptr){auto* path=new juce::DynamicObject();path->setProperty("sketch",pick.featureId);path->setProperty("reverse",false);o->setProperty("path",path);}
        else if(pick.edge>=0)
        {auto* args=new juce::DynamicObject();args->setProperty("action","edges");args->setProperty("target",pick.featureId);const auto list=service->chamferCommand(args);if(!(bool)list["ok"]||pick.edge>=list["edges"].size())return;auto path=modelingSettings["path"];if(path["feature"].toString()!=pick.featureId){path=juce::var(new juce::DynamicObject());path.getDynamicObject()->setProperty("feature",pick.featureId);path.getDynamicObject()->setProperty("edges",juce::Array<juce::var>());path.getDynamicObject()->setProperty("reverse",false);}auto edges=path["edges"];const auto token=list["edges"][pick.edge]["reference"];bool present=false;for(const auto& v:*edges.getArray())if(v==token)present=true;if(!present)edges.append(token);path.getDynamicObject()->setProperty("edges",edges);o->setProperty("path",path);}
        else {showError("Choose a path sketch or a model edge.");return;}
    }
    const bool sweepDone=modelingKind=="sweep"&&sketch!=nullptr&&(modelingPick=="profile"||modelingPick=="path");const auto doneRole=modelingPick;if(sweepDone)modelingPick={}; // A chosen sketch ends selection mode.
    clearModelingView();rebuildTaskPanel(false);showModelingSources();if(sweepDone)setMessage(juce::String(doneRole=="path"?"Path":"Profile")+" set to "+featureName(pick.featureId)+". Press the "+(doneRole=="path"?"Path":"Profile")+" button to change it.",0);
}

void CadWorkspacePanel::previewModeling()
{
    if((modelingKind=="surface"&&phaseOneSurface(modelingSettings))||juce::StringArray{"surface_trim","surface_extend","surface_split"}.contains(modelingKind)){surfacePreviewWanted=true;surfacePreviewDue=0;}
    juce::String error;const auto p=readModelingForm(error);if(error.isNotEmpty()){showError(error);return;}auto* args=new juce::DynamicObject();args->setProperty("action","preview");args->setProperty("id",editingModelingId);args->setProperty("parameters",p);juce::var details;const auto view=service->document().modelingPreview(modelingKind,args,details,error);if(view==nullptr){showError(error);return;}modelView.setSnapshot(view);modelingPreviewActive=true;wakeFrames();
    const auto topology=details["topology"];
    const auto message=modelingKind=="surface_sew"?"Preview: "+topology["shellState"].toString()+" shell, "+topology["faces"].toString()+" faces, "+topology["unmatchedEdges"].toString()+" open edges ("+juce::String((double)topology["openBoundaryLength_mm"],3)+" mm). Apply commits; Cancel restores the model."
        :modelingKind=="surface_solidify"||modelingKind=="surface_hollow"||modelingKind=="surface_thicken"?"Preview: solid volume "+juce::String((double)topology["volume_mm3"],3)+" mm^3. Apply commits; Cancel restores the model."
        :djehuti::cad::isSurfaceType(modelingKind)?"Preview: "+topology["faces"].toString()+" faces, "+topology["unmatchedEdges"].toString()+" unmatched boundaries. Apply commits; Cancel restores the model."
        :juce::String("Preview. Apply commits; changing inputs or Cancel restores the model.");
    setMessage(message,0);
}

void CadWorkspacePanel::clearReplicationView()
{
    if(!replicationPreviewActive&&!replicationSourcesActive)return;
    replicationPreviewActive=false;replicationSourcesActive=false;modelView.setSnapshot(service->snapshot());wakeFrames();
}

void CadWorkspacePanel::showReplicationSources()
{
    if(task!=Task::replication)return;
    const auto ids=djehuti::cad::replicationDependencies(replicationSettings);
    const auto all=service->document().snapshot(true);auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingReplicationId||ids.contains(m.featureId);});
    std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingReplicationId||ids.contains(e.featureId);});
    for(const auto& m:all->meshes)if(ids.contains(m.featureId))view->meshes.push_back(m);
    for(const auto& e:all->edges)if(ids.contains(e.featureId))view->edges.push_back(e);
    view->revision|=(std::uint64_t(1)<<62);modelView.setSnapshot(view);replicationSourcesActive=true;wakeFrames();
}

juce::var CadWorkspacePanel::readReplicationForm(juce::String& error) const
{
    auto p=juce::JSON::parse(juce::JSON::toString(replicationSettings,false,17));if(form==nullptr||form->control("repOperation")==nullptr)return p;
    const juce::StringArray modes{"bodies","feature","add","remove"};const int index=form->choice("repOperation");
    p.getDynamicObject()->setProperty("operation",modes[juce::jlimit(0,3,index)]);p.getDynamicObject()->setProperty("includeSource",form->toggle("repInclude"));
    const auto defaults=djehuti::cad::replicationDefaults(replicationKind);
    for(const auto& prop:defaults.getDynamicObject()->getProperties())
    {
        const auto key=prop.name.toString();if(form->control("rep_"+key)==nullptr)continue;
        if(prop.value.isBool())p.getDynamicObject()->setProperty(key,form->toggle("rep_"+key));
        else if(prop.value.isInt()||prop.value.isDouble())
        {if(!form->numberValid("rep_"+key)){error=key+" must be numeric.";return {};}p.getDynamicObject()->setProperty(key,form->number("rep_"+key));}
    }
    for(const auto& key:juce::StringArray{"plane","direction1","direction2","axis"})if(form->control(key+"Type")!=nullptr)
    {
        const juce::StringArray kinds=key=="plane"?juce::StringArray{"XY","XZ","YZ","custom","face"}:juce::StringArray{"X","Y","Z","custom","edge","face"};
        const auto kind=kinds[form->choice(key+"Type")];auto old=p.getProperty(key,juce::var());auto r=juce::var(new juce::DynamicObject());r.getDynamicObject()->setProperty("type",kind);
        if(kind=="custom")
        {
            juce::Array<juce::var> origin,vector;
            for(const auto* component:{"X","Y","Z"})
            {if(!form->numberValid(key+"O"+component)||!form->numberValid(key+"D"+component)){error="Reference coordinates must be finite numbers.";return {};}origin.add(form->number(key+"O"+component));vector.add(form->number(key+"D"+component));}
            r.getDynamicObject()->setProperty("origin",origin);r.getDynamicObject()->setProperty("vector",vector);
        }
        if(kind=="edge"||kind=="face")for(const auto* field:{"feature","face","reference"})if(old.hasProperty(field))r.getDynamicObject()->setProperty(field,old[field]);
        p.getDynamicObject()->setProperty(key,r);
    }
    djehuti::cad::validateReplication(replicationKind,p,error);return p;
}

void CadWorkspacePanel::addReplicationFields()
{
    const auto p=replicationSettings;
    const auto beginPick=[this](const juce::String& role,djehuti::cad::CadSelection::Mode mode)
    {
        juce::String ignored;const auto current=readReplicationForm(ignored);if(current.isObject())replicationSettings=current;
        clearReplicationView();replicationPick=role;if(selection!=nullptr)selection->setMode(mode);showReplicationSources();
        setMessage(role=="sources"?"Click source bodies in the tree or view to add them.":"Pick the "+role+" reference in the view.",0);
    };
    juce::StringArray names;if(const auto* sources=p["sources"].getArray())for(const auto& id:*sources)names.add(featureName(id.toString()));
    form->addSlot("repSources","Sources",names.isEmpty()?"Pick source bodies":names.joinIntoString(", "),accentColour,names.isEmpty(),[beginPick]{beginPick("sources",djehuti::cad::CadSelection::Mode::body);},"Click to pick and add source bodies.");
    form->addButton("repClearSources","Clear sources",[this]{juce::String ignored;const auto current=readReplicationForm(ignored);if(current.isObject())replicationSettings=current;replicationSettings.getDynamicObject()->setProperty("sources",juce::Array<juce::var>());replicationPick="sources";rebuildTaskPanel(false);},"Replace the source selection.");
    const juce::StringArray modes{"bodies","feature","add","remove"};form->addChoice("repOperation","Operation",{"Bodies","Modeling feature","Add solids to target","Cut solids from target"},modes.indexOf(p["operation"].toString()),"Feature repeats Hole, Cut, Subtract or Union on its base target; add/remove uses source solids as tools.");
    form->addSlot("repTarget","Target",p["target"].toString().isEmpty()?"Pick target (feature mode defaults to base)":featureName(p["target"].toString()),targetColour,false,[beginPick]{beginPick("target",djehuti::cad::CadSelection::Mode::body);},"Choose the target for feature, add or cut mode.");
    form->addButton("repAutoTarget","Follow source target",[this]{juce::String ignored;const auto current=readReplicationForm(ignored);if(current.isObject())replicationSettings=current;replicationSettings.getDynamicObject()->setProperty("target","");rebuildTaskPanel(false);},"In Modeling feature mode, follow the source operation's target, including later target changes.");
    form->addToggle("repInclude",replicationKind=="mirror"?"Retain original":"Include source position",(bool)p["includeSource"],"Position zero counts toward the requested count. Disabling it excludes that position.");
    const auto defaults=djehuti::cad::replicationDefaults(replicationKind);
    for(const auto& key:juce::StringArray{"plane","direction1","direction2","axis"})if(defaults.hasProperty(key))
    {
        form->addHeader(key=="plane"?"Mirror plane":key=="axis"?"Rotation axis":key=="direction1"?"First direction":"Second direction");
        const auto r=p.getProperty(key,juce::var());const juce::StringArray kinds=key=="plane"?juce::StringArray{"XY","XZ","YZ","custom","face"}:juce::StringArray{"X","Y","Z","custom","edge","face"};
        form->addChoice(key+"Type","Reference",kinds,kinds.indexOf(r["type"].toString()),"Principal datum, numeric custom reference, or a picked persistent reference.");
        form->addButton(key+"Pick","Pick face / edge...",[this,key,beginPick]{const int selected=form->choice(key+"Type");const bool edge=key!="plane"&&selected==4;beginPick(key,edge?djehuti::cad::CadSelection::Mode::edge:djehuti::cad::CadSelection::Mode::face);},"Choose face or edge in Reference first, then pick it in the view.");
        form->addNote(key+"Picked",r["face"].toString().isNotEmpty()?r["face"].toString():r["reference"].toString().isNotEmpty()?featureName(r["feature"].toString())+" edge":"No picked reference",1);
        const auto o=r.getProperty("origin",juce::Array<juce::var>{0,0,0}),d=r.getProperty("vector",juce::Array<juce::var>{0,0,1});
        for(int i=0;i<3;++i){const auto letter=juce::String::charToString("XYZ"[i]);form->addNumber(key+"O"+letter,"Origin "+letter,(double)o[i],"mm","Custom plane/axis origin in world coordinates.",12);form->addNumber(key+"D"+letter,"Vector "+letter,(double)d[i],{},"Custom plane normal or direction; any nonzero length.",12);}
    }
    for(const auto& field:std::vector<std::pair<juce::String,juce::String>>{{"count1","First count"},{"count2","Second count"},{"spacing1","First spacing"},{"spacing2","Second spacing"},{"count","Instance count"},{"angleDegrees","Total angle"}})
    {const auto& key=field.first;if(defaults.hasProperty(key))form->addNumber("rep_"+key,field.second,(double)p.getProperty(key,juce::var()),key.startsWith("spacing")?"mm":key=="angleDegrees"?"deg":"","Counts include position zero; spacing is per step. Full circles omit a duplicated endpoint.",12);}
    for(const auto& field:std::vector<std::pair<juce::String,juce::String>>{{"reverse1","Reverse first direction"},{"reverse2","Reverse second direction"},{"reverse","Reverse rotation"}})
    {const auto& key=field.first;if(defaults.hasProperty(key))form->addToggle("rep_"+key,field.second,(bool)p.getProperty(key,juce::var()),"Reverse this distribution direction.");}
    form->addButton("repPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewReplication();});},"Validate and preview without changing the live document or Undo history.");
    form->addButton("repClearPreview","Clear preview",[this]{clearReplicationView();showReplicationSources();validateTask();},"Restore sources for picking.");
}

void CadWorkspacePanel::pickReplication(const djehuti::cad::CadPick& pick)
{
    if(!pick.valid()||pick.featureId==editingReplicationId)return;
    juce::String ignored;const auto current=readReplicationForm(ignored);if(current.isObject())replicationSettings=current;auto* o=replicationSettings.getDynamicObject();
    if(replicationPick=="sources")
    {if(!isSolid(pick.featureId)){showError("Choose a solid source.");return;}auto sources=replicationSettings["sources"];bool present=false;for(const auto& id:*sources.getArray())if(id.toString()==pick.featureId)present=true;if(!present)sources.append(pick.featureId);o->setProperty("sources",sources);}
    else if(replicationPick=="target"){if(!isSolid(pick.featureId)){showError("Choose a solid target.");return;}o->setProperty("target",pick.featureId);}
    else
    {
        auto r=juce::var(new juce::DynamicObject());r.getDynamicObject()->setProperty("feature",pick.featureId);
        if(pick.face>=0)
        {djehuti::cad::CadFaceInfo f;juce::String error;if(!service->document().describeFace(pick.featureId,pick.face,f,error)||!f.planar||f.token.isEmpty()){showError("Choose a persistently named planar face.");return;}r.getDynamicObject()->setProperty("type","face");r.getDynamicObject()->setProperty("face",f.token);}
        else if(pick.edge>=0&&replicationPick!="plane")
        {auto* a=new juce::DynamicObject();a->setProperty("action","edges");a->setProperty("target",pick.featureId);const auto list=service->chamferCommand(a);if(!(bool)list["ok"]||pick.edge>=list["edges"].size())return;r.getDynamicObject()->setProperty("type","edge");r.getDynamicObject()->setProperty("reference",list["edges"][pick.edge]["reference"]);}
        else return;o->setProperty(replicationPick,r);
    }
    clearReplicationView();rebuildTaskPanel(false);showReplicationSources();
}

void CadWorkspacePanel::previewReplication()
{
    juce::String error;const auto p=readReplicationForm(error);if(error.isNotEmpty()){showError(error);return;}
    auto* a=new juce::DynamicObject();a->setProperty("action","preview");a->setProperty("id",editingReplicationId);a->setProperty("parameters",p);juce::var details;
    const auto view=service->document().replicationPreview(replicationKind,a,details,error);if(view==nullptr){showError(error);return;}
    modelView.setSnapshot(view);replicationPreviewActive=true;wakeFrames();setMessage(djehuti::cad::isSurfaceType(modelingKind)?"Preview: "+details["topology"]["faces"].toString()+" faces, "+details["topology"]["unmatchedEdges"].toString()+" unmatched boundaries. Apply commits; Cancel restores the model.":"Preview. Apply commits; changing inputs or Cancel restores the model.",0);
}

void CadWorkspacePanel::addHoleFields(const djehuti::cad::CadHoleParameters& p,const juce::String& target)
{
    form->addNote({},target.isEmpty()?"Choose a planar entry face in Face mode.":"Entry face on "+featureName(target)+". Position is measured in the face U/V frame; drilling goes into the body.",3);
    form->addNumber("holeU","Position U",p.u,"mm","Coordinate along the support face's local U direction.",12);
    form->addNumber("holeV","Position V",p.v,"mm","Coordinate along the support face's local V direction.",12);
    const juce::StringArray styles{"plain","counterbore","countersink"};form->addChoice("holeStyle","Hole type",{"Plain","Counterbore","Countersink"},styles.indexOf(p.style),"Plain hole, cylindrical counterbore, or conical countersink.");
    form->addNumber("holeDiameter","Diameter",p.diameter,"mm","Shaft diameter.",12);
    form->addToggle("holeThroughAll","Through all",p.throughAll,"Follow the target's full extent in the drilling direction after parameter edits.");
    form->addNumber("holeDepth","Blind depth",p.depth,"mm","Finite flat-bottom depth measured from the entry face.",12);
    form->addNumber("holeHeadDiameter","Head diameter",p.headDiameter,"mm","Counterbore or countersink entry diameter; larger than the shaft.",12);
    form->addNumber("holeHeadDepth","Counterbore depth",p.headDepth,"mm","Depth of the larger cylindrical recess.",12);
    form->addNumber("holeAngle","Included angle",p.countersinkAngleDegrees,"deg","Countersink included angle, greater than 0 and less than 180 degrees.",12);
    form->addNote({},"The centre must lie in face material. Use U/V to move away from edges or existing openings. Blind holes have a flat bottom; countersink depth follows its diameters and angle.",4);
}

juce::var CadWorkspacePanel::readHoleForm(juce::String& error) const
{
    const auto* feature=service->document().find(selectedId);const bool body=task==Task::body&&feature!=nullptr&&feature->type=="hole";
    auto p=body?feature->hole:holeSettings;
    const juce::StringArray styles{"plain","counterbore","countersink"};const int style=form->choice("holeStyle");
    if(!juce::isPositiveAndBelow(style,styles.size())){error="Choose a hole type.";return {};}
    p.style=styles[style];p.throughAll=form->toggle("holeThroughAll");
    for(const auto& item:std::vector<std::pair<const char*,double*>>{{"holeU",&p.u},{"holeV",&p.v},{"holeDiameter",&p.diameter},{"holeDepth",&p.depth},{"holeHeadDiameter",&p.headDiameter},{"holeHeadDepth",&p.headDepth},{"holeAngle",&p.countersinkAngleDegrees}})
    {
        if(form->rowVisible(item.first)&&!form->numberValid(item.first)){error="Hole coordinates and dimensions must be finite numbers.";return {};}
        if(form->numberValid(item.first))*item.second=form->number(item.first);
    }
    auto result=djehuti::cad::holeParametersToJson(p);result.getDynamicObject()->setProperty("target",body?feature->targetFeatureId:targetId);return result;
}

void CadWorkspacePanel::clearLatheView()
{
    if(!latheViewActive)return;latheViewActive=false;lathePreviewWanted=false;modelView.setSnapshot(service->snapshot());wakeFrames();
}

void CadWorkspacePanel::chooseLatheProfile(const juce::String& sketch,const juce::String& entity)
{
    if(service->document().findSketch(sketch)==nullptr)return;
    juce::String ignored;const auto draft=readLatheForm(ignored);if(draft.isObject())djehuti::cad::readRevolveParameters(draft,latheSettings,ignored);
    if(profileId!=sketch){profileId=sketch;latheSettings.entities.clear();}
    const auto contours=service->document().latheContours(sketch);
    if(entity.isNotEmpty())
    {
        int found=-1,matches=0;for(int i=0;i<contours.size();++i)for(const auto& id:*contours[i]["entities"].getArray())if(id.toString()==entity){found=i;++matches;break;}
        if(matches>0)latheSettings.entities.clear();if(matches==1)for(const auto& member:*contours[found]["entities"].getArray())latheSettings.entities.add(member.toString());
    }
    rebuildTaskPanel(false);updateLatheView();
}

void CadWorkspacePanel::pickLatheProfile(const djehuti::cad::CadPick& pick)
{
    const auto* sketch=service->document().findSketch(pick.featureId);if(sketch==nullptr)return;juce::String nearest;
    if(pick.hasPoint)
    {
        djehuti::cad::CadSketchFrame frame;if(service->document().sketchFrame(sketch->id,frame))
        {
            const gp_Vec d(frame.origin,gp_Pnt(pick.point[0],pick.point[1],pick.point[2]));const auto u=d.Dot(gp_Vec(frame.u)),v=d.Dot(gp_Vec(frame.v));double best=1e100;
            for(const auto& e:sketch->entities)
            {
                double distance=1e100;
                if(e.type=="circle")distance=std::abs(std::hypot(u-e.x1,v-e.y1)-e.radius);
                else
                {
                    auto x=e.x1,y=e.y1;const int steps=e.type=="bezier"?64:1;
                    for(int i=1;i<=steps;++i){const auto t=(double)i/steps,a=1-t;const auto nx=e.type=="bezier"?a*a*a*e.x1+3*a*a*t*e.cx1+3*a*t*t*e.cx2+t*t*t*e.x2:e.x2,ny=e.type=="bezier"?a*a*a*e.y1+3*a*a*t*e.cy1+3*a*t*t*e.cy2+t*t*t*e.y2:e.y2;const auto dx=nx-x,dy=ny-y,den=dx*dx+dy*dy,q=den>0?juce::jlimit(0.0,1.0,((u-x)*dx+(v-y)*dy)/den):0;distance=std::min(distance,std::hypot(u-x-q*dx,v-y-q*dy));x=nx;y=ny;}
                }
                if(distance<best){best=distance;nearest=e.id;}
            }
        }
    }
    chooseLatheProfile(sketch->id,nearest);
}

void CadWorkspacePanel::addLatheFields()
{
    juce::StringArray names;latheSketchIds.clear();for(const auto& f:service->document().features())if(f.type=="sketch"){latheSketchIds.add(f.id);names.add(f.name+" ["+f.id+"]");}
    auto& profile=form->addChoice("latheProfile","Sketch",names,latheSketchIds.indexOf(profileId),"Choose an existing sketch, or pick its contour in the model tree or viewport.");
    profile.onChange=[this]{const auto i=form->choice("latheProfile");if(juce::isPositiveAndBelow(i,latheSketchIds.size())){const auto id=latheSketchIds[i];postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),id]{if(safe!=nullptr)safe->chooseLatheProfile(id);});}};
    latheContourChoices=service->document().latheContours(profileId);juce::StringArray labels;int selected=-1;
    for(int i=0;i<latheContourChoices.size();++i)
    {
        const auto c=latheContourChoices[i];labels.add(c["label"].toString());juce::StringArray ids;for(const auto& id:*c["entities"].getArray())ids.add(id.toString());
        auto stored=latheSettings.entities;stored.sort(false);if(stored==ids)selected=i;
    }
    if(selected<0&&latheContourChoices.size()==1)selected=0;
    auto& contour=form->addChoice("latheContour","Closed contour",labels,selected,"Only the selected contour is revolved; other sketch entities remain unchanged.");
    contour.onChange=[this]{if(form!=nullptr){juce::String e;const auto p=readLatheForm(e);if(p.isObject())djehuti::cad::readRevolveParameters(p,latheSettings,e);validateTask();updateLatheView();}};
    auto& axis=form->addChoice("latheAxis","Rotation axis",{"X-axis","Y-axis","Z-axis","Sketch line"},juce::StringArray{"worldX","worldY","worldZ","sketchLine"}.indexOf(latheSettings.axisType),"World axes pass through the document origin; a line axis follows its referenced sketch geometry.");
    juce::StringArray lines;latheAxisSketchIds.clear();latheAxisEntityIds.clear();int chosen=-1;
    for(const auto& f:service->document().features())if(const auto* sketch=service->document().findSketch(f.id))for(const auto& e:sketch->entities)if(e.type=="line")
    {if(f.id==latheSettings.axisSketch&&e.id==latheSettings.axisEntity)chosen=lines.size();lines.add(f.name+" / "+e.id);latheAxisSketchIds.add(f.id);latheAxisEntityIds.add(e.id);}
    auto& line=form->addChoice("latheAxisLine","Axis line",lines,chosen,"A nonzero straight sketch/construction line, coplanar with the profile.");
    const auto changed=[this]{if(form==nullptr)return;form->setRowVisible("latheAxisLine",form->choice("latheAxis")==3);validateTask();updateLatheView();resized();};axis.onChange=changed;line.onChange=changed;
    form->setRowVisible("latheAxisLine",latheSettings.axisType=="sketchLine");
    form->addNumber("latheAngle","Angle",latheSettings.angleDegrees,"deg","Greater than 0, up to 360 degrees. A partial turn includes its end faces.",12);
    form->addToggle("latheReverse","Reverse rotation",latheSettings.reverse,"Reverse the right-hand rotation about the selected axis.");
    form->addButton("lathePreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr){safe->lathePreviewWanted=true;safe->updateLatheView();}});},"Evaluate the shared command in an isolated document. Axis/angle changes update an active preview.");
    form->addButton("latheClearPreview","Clear preview",[this]{lathePreviewWanted=false;updateLatheView();},"Show the source sketch and axis without the candidate solid.");
    form->addNote("latheAxisStatus","The displayed axis is in document coordinates. The source sketch remains editable.",2);
    if(editingLatheId.isNotEmpty())form->addButton("latheSketch","Edit source sketch",[this,sketch=profileId]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),sketch]{if(safe!=nullptr){safe->clearLatheView();safe->enterSketch(sketch);}});},"Edit the authoritative source profile; the lathe regenerates through its dependencies.");
}

juce::var CadWorkspacePanel::readLatheForm(juce::String& error) const
{
    if(form==nullptr||profileId.isEmpty()){error="Select an existing sketch profile.";return {};}
    auto p=latheSettings;const auto contour=form->choice("latheContour");
    if(!juce::isPositiveAndBelow(contour,latheContourChoices.size())){error="Select one closed contour in the sketch.";return {};}
    p.entities.clear();for(const auto& id:*latheContourChoices[contour]["entities"].getArray())p.entities.add(id.toString());
    if(!form->numberValid("latheAngle")||form->number("latheAngle")<=0||form->number("latheAngle")>360){error="Lathe angle must be greater than 0 and no greater than 360 degrees.";return {};}
    p.angleDegrees=form->number("latheAngle");p.reverse=form->toggle("latheReverse");
    const auto axis=form->choice("latheAxis");if(!juce::isPositiveAndBelow(axis,4)){error="Choose a document axis or sketch line.";return {};}
    p.axisType=juce::StringArray{"worldX","worldY","worldZ","sketchLine"}[axis];
    if(axis==3){const auto i=form->choice("latheAxisLine");if(!juce::isPositiveAndBelow(i,latheAxisEntityIds.size())){error="Choose a straight sketch line as the axis.";return {};}p.axisSketch=latheAxisSketchIds[i];p.axisEntity=latheAxisEntityIds[i];}
    gp_Pnt origin;gp_Dir direction;if(!service->document().revolveAxis(profileId,p,origin,direction,error))return {};
    auto result=djehuti::cad::revolveParametersToJson(p);result.getDynamicObject()->setProperty("sketch",profileId);return result;
}

void CadWorkspacePanel::updateLatheView()
{
    if(task!=Task::lathe)return;juce::String error;const auto p=readLatheForm(error);
    auto view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*service->snapshot());
    std::erase_if(view->meshes,[&](const auto& m){return m.featureId==editingLatheId;});std::erase_if(view->edges,[&](const auto& e){return e.featureId==editingLatheId;});
    if(p.isObject())
    {
        djehuti::cad::readRevolveParameters(p,latheSettings,error);
        if(lathePreviewWanted)
        {
            auto* args=new juce::DynamicObject();args->setProperty("action","preview");args->setProperty("id",editingLatheId);args->setProperty("parameters",p);juce::var details;
            if(const auto preview=service->document().lathePreview(args,details,error))view=std::make_shared<djehuti::cad::CadRenderSnapshot>(*preview);
        }
        gp_Pnt origin;gp_Dir direction;if(service->document().revolveAxis(profileId,latheSettings,origin,direction,error))
        {
            double span=1;if(const auto* sketch=service->document().findSketch(profileId))for(const auto& e:sketch->entities)span=std::max({span,std::abs(e.x1),std::abs(e.y1),std::abs(e.x2),std::abs(e.y2),e.radius});
            gp_Pnt centre=origin;djehuti::cad::CadSketchFrame frame;if(service->document().sketchFrame(profileId,frame))
            {double u=0,v=0,count=0;if(const auto* sketch=service->document().findSketch(profileId))for(const auto& e:sketch->entities)if(latheSettings.entities.contains(e.id)){u+=e.x1+e.x2;v+=e.y1+e.y2;count+=2;}if(count>0){const auto profileCentre=frame.origin.Translated(gp_Vec(frame.u)*(u/count)+gp_Vec(frame.v)*(v/count));centre=origin.Translated(gp_Vec(direction)*gp_Vec(origin,profileCentre).Dot(gp_Vec(direction)));}}
            const auto a=centre.Translated(gp_Vec(direction)*(-1.2*span)),b=centre.Translated(gp_Vec(direction)*(1.2*span));djehuti::cad::CadPolyline axis;axis.featureId="__lathe_axis";axis.points={(float)a.X(),(float)a.Y(),(float)a.Z(),(float)b.X(),(float)b.Y(),(float)b.Z()};view->sketchOutlines.push_back(std::move(axis));
        }
    }
    const auto all=service->document().snapshot(true);for(const auto& outline:all->sketchOutlines)if(std::none_of(view->sketchOutlines.begin(),view->sketchOutlines.end(),[&](const auto& e){return e.featureId==outline.featureId;}))view->sketchOutlines.push_back(outline);
    view->documentInstance=service->document().documentInstance();view->revision=(std::uint64_t(1)<<61)|++latheViewSerial;modelView.setSnapshot(view);latheViewActive=true;wakeFrames();
    if(error.isNotEmpty()&&lathePreviewWanted)showError(error);
    else if(lathePreviewWanted)setMessage("Preview updated. Turn part commits; Cancel leaves the document unchanged.",0);
}

void CadWorkspacePanel::addRevolveFields(const djehuti::cad::CadRevolveParameters& p, const juce::String& sketchId)
{
    juce::StringArray names; revolveProfileIds.clear();
    for (const auto& f : service->document().features()) if (f.type == "sketch")
    { names.add(f.name); revolveProfileIds.add(f.id); }
    form->addChoice("revolveProfile", "Profile", names, revolveProfileIds.indexOf(sketchId), "Closed sketch profile to revolve.");
    const juce::StringArray types {"sketchU", "sketchV", "worldX", "worldY", "worldZ", "custom"};
    form->addChoice("axisType", "Axis", {"Sketch U", "Sketch V", "World X", "World Y", "World Z", "Custom"}, types.indexOf(p.axisType),
                    "Sketch axes follow the sketch. World axes pass through the world origin. The axis must lie in the sketch plane.");
    form->addNumber("angleDegrees", "Angle", p.angleDegrees, "deg", "Greater than 0, up to 360 degrees for a full revolution.");
    form->addToggle("revolveReverse", "Reverse rotation", p.reverse, "Reverse rotation about the selected axis (right-hand rule).");
    for (int i = 0; i < 3; ++i)
    {
        const auto letter = juce::StringArray{"X", "Y", "Z"}[i];
        form->addNumber("axis" + letter, "Axis origin " + letter, p.origin[(size_t)i], "mm", "Custom axis origin in world coordinates.");
        form->addNumber("axisD" + letter, "Axis direction " + letter, p.direction[(size_t)i], {}, "Custom world direction; any nonzero length is accepted.");
    }
    form->addNote("revolveHelp", "Keep the profile on one side of the axis. An edge may lie on the axis. Nested loops form holes.", 2);
}

djehuti::cad::CadRevolveParameters CadWorkspacePanel::readRevolveForm() const
{
    djehuti::cad::CadRevolveParameters p;
    const juce::StringArray types {"sketchU", "sketchV", "worldX", "worldY", "worldZ", "custom"};
    const int index = form->choice("axisType");
    p.axisType = juce::isPositiveAndBelow(index, types.size()) ? types[index] : juce::String();
    p.angleDegrees = form->number("angleDegrees"); p.reverse = form->toggle("revolveReverse");
    for (int i = 0; i < 3; ++i)
    {
        const auto letter = juce::StringArray{"X", "Y", "Z"}[i];
        p.origin[(size_t)i] = form->number("axis" + letter); p.direction[(size_t)i] = form->number("axisD" + letter);
    }
    return p;
}

juce::String CadWorkspacePanel::revolveFormSketch() const
{
    const int index = form->choice("revolveProfile");
    return juce::isPositiveAndBelow(index, revolveProfileIds.size()) ? revolveProfileIds[index] : juce::String();
}

void CadWorkspacePanel::rebuildTaskPanel(bool keepValues)
{
    cancelPendingUpdate(); pendingKeepValues = true;
    if (task == Task::ik) readIkForm();   // the IK draft holds the edited values; the form is rebuilt from it
    const auto context = juce::String((int) task) + "|" + booleanKind + "|" + selectedId + "|" + editingSketchId + "|" + sketchEntityId;
    juce::NamedValueSet previous;
    int previousScroll = 0;
    if (keepValues && form != nullptr && context == formContext) { previous = form->values(); previousScroll = taskViewport.getViewPositionY(); }
    formContext = context;
    taskViewport.setViewedComponent(nullptr, false);
    form = std::make_unique<TaskForm>();
    form->onChange = [this] { if(task==Task::modeling&&surfacePreviewWanted&&((modelingKind=="surface"&&phaseOneSurface(modelingSettings))||juce::StringArray{"surface_trim","surface_extend","surface_split"}.contains(modelingKind))){clearModelingView();showModelingSources();surfacePreviewDue=juce::Time::getMillisecondCounterHiRes()+250;wakeFrames();validateTask();return;} if(task==Task::lathe){validateTask();updateLatheView();return;} if(modelingPreviewActive){clearModelingView();showModelingSources();} if(replicationPreviewActive){clearReplicationView();showReplicationSources();} clearChamferPreview(true); validateTask(); };
    const auto& document = service->document();
    const auto* f = document.find(selectedId);
    if ((task == Task::body || task == Task::sketch) && f == nullptr) task = Task::none;
    if (task == Task::reference && editingReferenceId.isNotEmpty() && !isReference(editingReferenceId)) { editingReferenceId.clear(); task = editingSketchId.isNotEmpty() ? Task::sketchEdit : Task::none; }
    if ((task == Task::instance && !isInstance(selectedId)) || (task == Task::joint && !isJoint(selectedId)) || (task == Task::coupling && !isCoupling(selectedId))) task = Task::none;
    juce::String title, instruction, accept = "Apply", cancel = "Cancel";
    bool showAccept = true, showCancel = true;
    const auto slotText = [&](const juce::String& id, const juce::String& empty) { return id.isEmpty() ? empty : featureName(id); };

    // Markers and target dragging exist only while the IK panel is open.
    if (task != Task::ik && ikMarkersShown && motionRuntime != nullptr) { motionRuntime->setIkDisplay(nullptr); ikMarkersShown = false; }
    modelView.setTargetDragEnabled(task == Task::ik && ikDragEnabled);
    if (task == Task::subshape && (selection == nullptr || !selection->selected().valid())) task = Task::none;
    if (task == Task::interference && !interferenceActive) task = Task::none;
    if (task == Task::interference) { addInterferencePanel(title, instruction); showAccept = false; showCancel = false; }
    else if (task == Task::subshape) { addSubshapePanel(title, instruction); showAccept = false; showCancel = false; }
    else if (task == Task::ik) addIkPanel(title, instruction, accept, showAccept, showCancel);
    else if (task == Task::instance || task == Task::joint || task == Task::newInstance || task == Task::newJoint || task == Task::link || task == Task::coupling || task == Task::newCoupling)
        addMotionPanels(title, instruction, accept, showAccept, showCancel);
    else switch (task)
    {
        case Task::none:
            title = "Model"; instruction = "Select a body or sketch in the tree or the model view, or choose a command above.";
            showAccept = showCancel = false;
            form->addNote({}, "Create Sketch starts a sketch on an origin plane. Extrude turns a closed sketch into a body. Subtract removes a Tool body from a Target body.", 4);
            addParameterSection();
            break;
        case Task::body:
        {
            const bool shell=!f->shape.IsNull()&&f->shape.ShapeType()==TopAbs_SHELL;
            title = f->name; instruction = shell?"Inspect this shell or edit its source surfaces.":"Edit the selected body, then press Apply."; cancel = "Revert";
            form->addHeader(shell?"Shell":"Body");
            form->addText("name", "Name", f->name, "Friendly feature name shown in the model tree.");
            juce::String materialName = "None";
            if (const auto* assignment = document.materialsData().assignmentFor(selectedId))
                if (const auto* material = document.materialsData().find(assignment->materialId)) materialName = material->name;
            form->addHeader("Material");
            form->addNote("assignedMaterial", "Material: " + materialName, 2);
            form->addButton("materials", "Materials and Sheet Stock...", [this] { showMaterialsManager(); }, "Browse engineering materials and assign, change or clear this part's material.");
            {
                juce::String colourText = "none (default)";
                const auto& appearance = document.manufacturingData().appearance;
                if (const auto found = appearance.find(selectedId); found != appearance.end()) colourText = djehuti::cad::mfg::colourToHex(found->second);
                form->addHeader("Appearance");
                form->addNote("appearanceColour", "Colour: " + colourText + " (separate from the material)", 2);
                form->addButton("colour", "Colour...", [this, id = selectedId] { showCadColourDialog(service, id, [this] { updateHighlights(); rebuildTaskPanel(true); }); }, "Choose the appearance colour of this part: RGB or hex entry, named colours or a custom colour.");
            }
            if (f->type == "box")
            {
                form->addHeader("Dimensions");
                form->addNumber("width", "Width (X)", f->width, "mm", "Box size along X.");
                form->addNumber("depth", "Depth (Y)", f->depth, "mm", "Box size along Y.");
                form->addNumber("height", "Height (Z)", f->height, "mm", "Box size along Z.");
            }
            else if (f->type == "cylinder")
            {
                form->addHeader("Dimensions");
                form->addNumber("radius", "Radius", f->radius, "mm", "Cylinder radius.");
                form->addNumber("height", "Height (Z)", f->height, "mm", "Cylinder height along Z.");
            }
            else if (f->type == "extrude")
            {
                form->addHeader("Extrude");
                form->addNote({}, "Profile: " + featureName(f->sketchId) + (f->reverse ? "  |  reversed" : ""), 1);
                form->addNumber("height", "Distance", f->height, "mm", "Extrusion distance from the sketch plane.");
            }
            else if (f->type == "cut")
            {
                form->addHeader("Cut");
                form->addNote({}, "Profile: " + featureName(f->sketchId) + "  |  Target: " + featureName(f->targetFeatureId), 2);
                if (f->throughAll) form->addNote({}, "Cuts through all.", 1);
                else form->addNumber("height", "Depth", f->height, "mm", "Cut depth from the sketch plane.");
            }
            else if (f->type == "subtract") { form->addHeader("Subtract"); form->addNote({}, "Target: " + featureName(f->firstOperand) + "\nTool: " + featureName(f->secondOperand), 2); }
            else if (f->type == "union" || f->type == "intersect") { form->addHeader(f->type == "union" ? "Union" : "Intersect"); form->addNote({}, featureName(f->firstOperand) + " and " + featureName(f->secondOperand), 2); }
            else if (f->type == "revolve")
            {
                form->addHeader("Revolve");
                if(!f->lathe)addRevolveFields(f->revolve, f->sketchId);
                if(f->lathe)form->addButton("latheProfile","Lathe profile...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::lathe);});},"Edit the source contour, rotation axis and angle; preview before applying.");
                form->addButton("revolveSketch","Edit source sketch",[this,sketch=f->sketchId]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),sketch]{if(safe!=nullptr)safe->enterSketch(sketch);});},"Edit the authoritative 2D profile.");
            }
            else if(djehuti::cad::isModelingType(f->type))
            {
                form->addHeader(f->type=="surface"&&phaseOneSurface(f->modeling)?juce::StringArray{"Planar Surface","Extruded Surface","Revolved Surface","Ruled Surface"}[juce::StringArray{"planar","extrude","revolve","ruled"}.indexOf(f->modeling["method"].toString())]:djehuti::cad::modelingLabel(f->type));
                if(djehuti::cad::isSurfaceType(f->type))
                {
                    const auto topology=djehuti::cad::surfaceTopology(f->shape);
                    form->addNote({},topology["faces"].toString()+" faces | "+topology["connectedRegions"].toString()+" region(s) | "+topology["unmatchedEdges"].toString()+" open edges | "+(bool(topology["closed"])?"Closed":"Open"),2);
                    if(shell)
                    {
                        form->addNote("shellDiagnostics","Open boundary length: "+juce::String((double)topology["openBoundaryLength_mm"],3)+" mm | Nonmanifold edges: "+topology["nonmanifoldEdges"].toString()+" | "+((bool)topology["solidConvertible"]?"Ready to create a solid":"Not ready for solid conversion"),(bool)topology["solidConvertible"]?2:4);
                        if((bool)topology["solidConvertible"])
                            form->addButton("shellSolidify","Create Solid from Shell...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::modeling,"surface_solidify");});},"Preview and create a genuine solid that remains dependent on this shell.");
                    }
                }
                if(f->type=="gear")
                {
                    form->addNote("gearDerived",gearDerivedText(f->modeling),3);
                    const auto mate=f->modeling["pair"]["mate"].toString();
                    if(mate.isNotEmpty())
                    {
                        const auto status=service->document().gearPairStatus(f->id);
                        juce::String text="Paired with "+featureName(mate)+": ";
                        if((bool)status["compatible"])text<<"meshes (centre distance "<<juce::String((double)status["expected"]["centreDistance"],4)<<" mm, ratio "<<juce::String((double)status["expected"]["ratio"],6)<<").";
                        else {text<<"DOES NOT MESH. ";if(const auto* problems=status["problems"].getArray())for(const auto& problem:*problems)text<<problem.toString()<<" ";}
                        form->addNote("gearPairStatus",text.trim(),(bool)status["compatible"]?2:5);
                        form->addButton("gearPairEdit","Edit gear pair...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::gearPair);});},"Edit both gears together; placements, joints and the coupling stay compatible.");
                    }
                }
                form->addButton("modelingEdit",f->type=="gear"?juce::String("Edit gear parameters..."):juce::String("Edit sources and parameters..."),[this,type=f->type]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),type]{if(safe!=nullptr)safe->startTask(Task::modeling,type=="surface_split_region"?juce::String("surface_split"):type);});},"Edit the parametric sources, settings and operation; preview before applying.");
            }
            else if(djehuti::cad::isReplicationType(f->type))
            {
                form->addHeader(f->type=="mirror"?"Mirror":f->type=="linearPattern"?"Linear Pattern":"Circular Pattern");form->addNote({},"Parametric sources, references and distribution",1);
                form->addButton("repEdit","Edit sources and parameters...",[this,type=f->type]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),type]{if(safe!=nullptr)safe->startTask(Task::replication,type);});},"Edit the parametric definition, preview and apply.");
            }
            else if(f->type=="hole")
            {
                form->addHeader("Hole / Drill Press");addHoleFields(f->hole,f->targetFeatureId);
                form->addButton("holeEditFace","Edit support face...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::hole);});},"Show the source body and select another planar support face.");
            }
            else if(f->type=="chamfer")
            {
                form->addHeader("Chamfer");form->addNumber("chamferDistance","Distance",f->width,"mm","Equal distance on both adjacent faces.",12);
                form->addNote({},juce::String(f->edges.size())+" persistent edge references",1);
                form->addButton("chamferEditEdges","Edit edges...",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->startTask(Task::chamfer);});},"Show the source body and reselect edges.");
                form->addButton("chamferPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewChamfer();});},"Preview without changing the document.");
                form->addButton("chamferClearPreview","Clear preview",[this]{clearChamferPreview(true);validateTask();},"Restore the authored geometry.");
            }
            else if (f->type == "fillet")
            {
                form->addHeader("Fillet");
                form->addNote({}, "Target: " + featureName(f->targetFeatureId) + "  |  " + juce::String(f->edges.size()) + " edges filleted", 2);
                form->addNumber("radius", "Radius", f->radius, "mm", "Fillet radius.");
                form->addButton("filletEditEdges", "Edit edges...", [this] {
                    postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] {
                        if (safe != nullptr) safe->startTask(Task::fillet);
                    });
                }, "Reopen Fillet to add, remove or change edges.");
            }
            addFeatureExpressionSection(f->id);
            const juce::String placement = f->type == "box" ? "Corner " : f->type == "cylinder" ? "Base centre " : "Offset ";
            form->addHeader("Placement (world)");
            form->addNumber("x", placement + "X", f->x, "mm", "World X position.");
            form->addNumber("y", placement + "Y", f->y, "mm", "World Y position.");
            form->addNumber("z", placement + "Z", f->z, "mm", "World Z position.");
            form->addNumber("rx", "Rotate X", f->rx, "deg", "Rotation about world X through the placement point, applied first (then Y, then Z).");
            form->addNumber("ry", "Rotate Y", f->ry, "deg", "Rotation about world Y, applied second.");
            form->addNumber("rz", "Rotate Z", f->rz, "deg", "Rotation about world Z, applied last.");
            form->addNote({}, "Placement moves the whole body; its modeled geometry is unchanged. Press T (Move / Rotate) to drag it in the view.", 2);
            form->addHeader("Actions");
            const auto id = selectedId;
            form->addButton("visibility", f->visible ? "Hide" : "Show", [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->toggleVisibility(id); }); }, "Toggle visibility in the model view.");
            if (isSolid(selectedId)) form->addButton("subtractFrom", "Subtract from this body...", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->startTask(Task::boolean, "subtract"); }); }, "Start Subtract with this body as the Target.");
            form->addButton("delete", "Delete", [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->deleteFeature(id); }); }, "Delete this feature (Undo restores it).");
            break;
        }
        case Task::sketch:
        {
            const auto* sketch = document.findSketch(selectedId);
            title = f->name; instruction = "Edit the sketch to draw on it, or use it as the profile for Extrude, Revolve or Cut Sketch.";
            accept = "Edit Sketch"; showCancel = false;
            form->addHeader("Sketch");
            form->addText("name", "Name", f->name, "Friendly sketch name.");
            form->addButton("rename", "Rename", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe == nullptr || safe->form == nullptr) return; juce::String e; if (!safe->service->rename(safe->selectedId, safe->form->text("name"), e)) safe->showError(e); else { safe->refreshFromDocument(true); safe->rebuildTaskPanel(false); safe->setMessage("Sketch renamed.", 0); } }); }, "Apply the new sketch name.");
            if (sketch != nullptr) form->addNote({}, (sketch->onFace() ? "On " + supportText(*sketch) : sketch->plane + " plane  |  offset " + juce::String(sketch->offset) + " mm") + "  |  " + juce::String((int) sketch->entities.size()) + " entities", sketch->onFace() ? 2 : 1);
            if (sketch != nullptr)
            {
                const auto sketchIdentity = sketch->id; const auto info = service->sketchPlaneInfo(sketchIdentity);
                const auto at = [](const juce::var& v) { return "(" + juce::String((double) v[0], 2) + ", " + juce::String((double) v[1], 2) + ", " + juce::String((double) v[2], 2) + ")"; };
                const bool associative = (bool) info["associative"];
                form->addHeader("Plane");
                form->addNote({}, info["relationship"].toString() + ". Origin " + at(info["origin"]) + " mm, normal " + at(info["normal"]) + ".", 4);
                const auto apply = [this, sketchIdentity](juce::var spec, const juce::String& what)
                {
                    postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), sketchIdentity, spec, what]
                    {
                        if (safe == nullptr) return;
                        juce::String e;
                        if (!safe->service->setSketchPlane(sketchIdentity, spec, e)) { safe->showError(e); return; }
                        safe->refreshFromDocument(true); safe->rebuildTaskPanel(false); safe->setMessage(what + " " + safe->service->sketchPlaneInfo(sketchIdentity)["relationship"].toString() + ".", 0);
                    });
                };
                const auto plain = [](std::initializer_list<std::pair<const char*, juce::var>> fields) { juce::var v(new juce::DynamicObject()); for (const auto& f : fields) v.getDynamicObject()->setProperty(f.first, f.second); return v; };
                form->addNumber("planeOffset", associative ? "Offset from support" : "Move along normal", associative ? sketch->offset : 0.0, "mm", associative ? "Offset of this plane from the face or reference it follows; it keeps following." : "Moves the plane along its own normal; the sketch geometry keeps its 2D coordinates.");
                form->addButton("planeOffsetApply", "Apply offset", [this, apply, plain] { apply(plain({ { "offset", form->number("planeOffset") } }), "Plane moved."); }, "Moves the sketch plane; everything built on this sketch regenerates (Undo restores it).");
                form->addNumber("planeAngle", "Angle", 0.0, "deg", "Angle for the buttons below.");
                form->addButton("planeSpin", "Spin about normal", [this, apply, plain, associative] { apply(plain({ { "spin", form->number("planeAngle") } }), associative ? "Plane spun." : "Plane spun."); }, associative ? "Sets the spin of the sketch axes about the normal (it keeps following its support)." : "Turns the sketch axes about the plane's normal.");
                if (!associative)
                {
                    form->addButton("planeTiltU", "Tilt about U axis", [this, apply, plain] { apply(plain({ { "relation", "angle" }, { "angle", form->number("planeAngle") }, { "about", "u" } }), "Plane tilted."); }, "Rotates the plane about its own U axis through its origin.");
                    form->addButton("planeTiltV", "Tilt about V axis", [this, apply, plain] { apply(plain({ { "relation", "angle" }, { "angle", form->number("planeAngle") }, { "about", "v" } }), "Plane tilted."); }, "Rotates the plane about its own V axis through its origin.");
                    djehuti::cad::CadFaceInfo support; juce::String reason;
                    if (selectedSupport(support, reason))
                    {
                        juce::var base(new juce::DynamicObject()); base.getDynamicObject()->setProperty("type", "face"); base.getDynamicObject()->setProperty("feature", support.featureId); base.getDynamicObject()->setProperty("face", support.token);
                        form->addButton("planeAlignFace", "Align to selected face", [apply, plain, base] { apply(plain({ { "base", base } }), "Plane aligned once to the face."); }, "One-time alignment to the selected face: the plane moves onto it and then stays put if the body changes.");
                    }
                }
            }
            form->addHeader("Use sketch");
            form->addButton("extrude", "Extrude...", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->startTask(Task::extrude); }); }, "Extrude this sketch's closed profile.");
            form->addButton("revolve", "Revolve...", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->startTask(Task::revolve); }); }, "Revolve this sketch around an axis.");
            form->addButton("cut", "Cut Sketch...", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->startTask(Task::cut); }); }, "Cut this sketch's profile from a body.");
            const auto id = selectedId;
            form->addButton("visibility", f->visible ? "Hide" : "Show", [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->toggleVisibility(id); }); }, "Toggle visibility in the model view; the sketch is kept.");
            form->addButton("delete", "Delete", [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->deleteFeature(id); }); }, "Delete this sketch (Undo restores it).");
            break;
        }
        case Task::createSketch:
        {
            title = "Create Sketch"; instruction = "Choose the selected face or an origin plane to sketch on, then press Create Sketch."; accept = "Create Sketch";
            {
                djehuti::cad::CadFaceInfo support; juce::String reason;
                form->addHeader("Face");
                if (selectedSupport(support, reason))
                    form->addSlot("planeFACE", "Selected face", sketchPlane == "FACE" ? "Selected" : "Choose", targetColour, sketchPlane == "FACE",
                                  [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { safe->sketchPlane = "FACE"; safe->rebuildTaskPanel(true); } }); },
                                  "Attach the sketch to " + support.token + " of " + featureName(support.featureId) + "; it follows that face when the body changes.");
                else form->addNote({}, reason + " Switch to Face mode and click a planar face to sketch on it.", 2);
            }
            form->addHeader("Plane");
            for (const auto& plane : { juce::String("XY"), juce::String("XZ"), juce::String("YZ") })
            {
                const auto tip = plane == "XY" ? "Sketch on the XY plane (normal along Z)." : plane == "XZ" ? "Sketch on the XZ plane (normal along Y)." : "Sketch on the YZ plane (normal along X).";
                form->addSlot("plane" + plane, plane + " plane", sketchPlane == plane ? "Selected" : "Choose", targetColour, sketchPlane == plane,
                              [this, plane] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), plane] { if (safe != nullptr) { safe->sketchPlane = plane; safe->rebuildTaskPanel(true); } }); }, tip);
            }
            {
                djehuti::cad::CadFaceInfo support; juce::String reason; const bool haveFace = selectedSupport(support, reason);
                form->addHeader("Placed plane");
                form->addSlot("planeFREE", "Free plane in space", sketchPlane == "FREE" ? "Selected" : "Choose", targetColour, sketchPlane == "FREE",
                              [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { safe->sketchPlane = "FREE"; safe->rebuildTaskPanel(true); } }); },
                              "A plane anywhere in 3D space, set by an origin and rotation angles. It is placed once and does not follow anything.");
                if (haveFace)
                    form->addSlot("planeALIGN", "Aligned to the selected face", sketchPlane == "ALIGN" ? "Selected" : "Choose", targetColour, sketchPlane == "ALIGN",
                                  [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { safe->sketchPlane = "ALIGN"; safe->rebuildTaskPanel(true); } }); },
                                  "One-time alignment to " + support.token + ": the plane starts on the face, optionally tilted, then stays where it is if the body changes. Use 'Selected face' above for a plane that follows the face.");
                if (sketchPlane == "FREE")
                {
                    form->addNumber("planeOx", "Origin X", 0.0, "mm", "World position of the sketch origin.");
                    form->addNumber("planeOy", "Origin Y", 0.0, "mm", "World position of the sketch origin.");
                    form->addNumber("planeOz", "Origin Z", 0.0, "mm", "World position of the sketch origin.");
                    form->addNumber("planeRx", "Rotate about X", 0.0, "deg", "Extrinsic X, Y, Z rotation of the plane (as body placement). The sketch normal starts along +Z.");
                    form->addNumber("planeRy", "Rotate about Y", 0.0, "deg", "Extrinsic X, Y, Z rotation of the plane.");
                    form->addNumber("planeRz", "Rotate about Z", 0.0, "deg", "Extrinsic X, Y, Z rotation of the plane.");
                    form->addNote({}, "Placed once. The plane does not follow any body; move or tilt it later from the sketch's Plane section.", 2);
                }
                else if (sketchPlane == "ALIGN")
                {
                    form->addNumber("planeTiltU", "Tilt about face U", 0.0, "deg", "Rotate the plane about the face's U axis through its origin (90 makes it perpendicular to the face).");
                    form->addNumber("planeTiltV", "Tilt about face V", 0.0, "deg", "Then rotate about the face's V axis.");
                    form->addNote({}, "One-time alignment: the plane does not follow the face afterwards.", 2);
                }
                else if (sketchPlane == "FACE")
                {
                    form->addNumber("planeSpin", "Spin", 0.0, "deg", "Rotate the sketch axes about the face normal. Still follows the face.");
                    form->addNote({}, "Associative: the sketch follows the face (and its offset and spin) when the body changes.", 2);
                }
            }
            form->addNumber("offset", "Offset", 0.0, "mm", "Distance of the sketch plane from the origin plane, face or placed plane, along its normal.");
            break;
        }
        case Task::sketchEdit:
        case Task::sketchEntity:
        {
            const auto* sketch = document.findSketch(editingSketchId);
            const auto plane = sketch != nullptr ? (sketch->onFace() ? juce::String("UV") : sketch->plane) : juce::String("XY");
            const djehuti::cad::CadSketchEntity* entity = nullptr;
            if (sketch != nullptr) for (const auto& e : sketch->entities) if (e.id == sketchEntityId) entity = &e;
            const auto tool = sketchCanvas->tool();
            if(tool=="line")
            {
                auto& interaction=form->addChoice("lineInteraction","Line input",{"Click-click (connected)","Click-and-drag"},lineClickAndDrag?1:0,"Remembered across sessions. Enter or Esc ends a connected line sequence without adding geometry.");
                interaction.onChange=[this]{lineClickAndDrag=form->choice("lineInteraction")==1;sketchCanvas->cancelGesture();};
                form->addButton("finishLineSequence","End line sequence (Enter)",[this]{sketchCanvas->cancelGesture();setMessage("Line sequence finished. Click to start another.",0);},"Keep completed segments and the Line tool; discard only the uncommitted preview.");
            }
            if (tool == "polygon") form->addNumber("polygonSides", "Sides", polygonSides, "", "Number of sides of the next polygon, 3 to 128.", 0);
            if (tool == "slot") form->addNumber("slotWidth", "Slot width", slotWidth, "mm", "Width of the next slot (twice the end-arc radius). Edit an arc's radius afterwards to change one end.");
            if (entity == nullptr)
            {
                title = featureName(editingSketchId) + "  |  " + (sketch != nullptr && sketch->onFace() ? "on " + supportText(*sketch) : plane + " plane");
                instruction = tool == "line" ? (lineClickAndDrag ? "Line: drag from start to end. Ends snap to existing geometry. Esc cancels." : "Line: click the start, then click connected endpoints. Move freely to preview. Enter or Esc ends the sequence.")
                            : tool == "rectangle" ? "Rectangle: drag from one corner to the opposite corner. Esc cancels the gesture."
                            : tool == "circle" ? "Circle: drag from the centre outwards. Esc cancels the gesture."
                            : tool == "curve" ? "Curve: drag from start to end (ends snap like lines). Then, with Select, drag its square handles to shape it."
                            : tool == "point" ? "Point: click to place a reference point. Points are not part of any profile."
                            : tool == "arc" ? "Arc: click the start, click the end, then click a point on the arc. Ends snap to existing endpoints. Esc cancels."
                            : tool == "polygon" ? "Polygon: drag from the centre to a vertex. The side count is in the panel. Esc cancels the gesture."
                            : tool == "slot" ? "Slot: drag between the two end centres. The width is in the panel. Esc cancels the gesture."
                            : tool == "spline" ? "Spline: click fit points; double-click or press Enter to finish; Esc cancels. Move fit points afterwards with cad_sketch_spline."
                            : "Select: click an entity to edit it; drag a vertex (ring on hover) or a curve handle to move it; double-click a line to insert a vertex. Ctrl+Z undoes, Ctrl+Y redoes.";
                accept = "Finish Sketch"; showCancel = false;
                form->addNote({}, "Choose Line, Rectangle, Circle or Curve above to draw. The tool stays active until you pick another tool or press Esc. Finish Sketch keeps all completed geometry.", 4);
                if (tool == "select") addGeometricConstraintSection();
                break;
            }
            form->addButton("deleteSketchEntities","Delete selected geometry",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->deleteSelectedSketchEntities();});},"Delete selected entities and their constraints; Ctrl+Z restores them.");
            form->addButton("selectTool","Return to Select (Esc)",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->setSketchTool("select");});},"Stop drawing while keeping completed geometry.");
            // A selected endpoint of this entity: exact coordinates, moved with everything joined to it.
            const auto addVertexSection = [&]
            {
                if (!sketchVertexRef.startsWith(entity->id + ":")) return;
                const auto which = sketchVertexRef.fromFirstOccurrenceOf(":", false, false);
                const auto vu = which == "p1" ? entity->x1 : entity->x2, vv = which == "p1" ? entity->y1 : entity->y2;
                form->addHeader("Selected vertex (" + juce::String(which == "p1" ? "start" : "end") + ")");
                form->addNumber("vertexU", "Vertex " + plane.substring(0, 1), vu, "mm", "Exact position of the selected vertex; joined vertices move with it.");
                form->addNumber("vertexV", "Vertex " + plane.substring(1, 2), vv, "mm", "Exact position of the selected vertex; joined vertices move with it.");
                const auto ref = sketchVertexRef;
                form->addButton("moveVertex", "Move vertex", [this, ref] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), ref] { if (safe != nullptr && safe->form != nullptr) safe->moveSketchPoint(ref, safe->form->number("vertexU"), safe->form->number("vertexV")); }); }, "Move the selected vertex to these coordinates.");
            };
            if(entity->type=="ellipse")
            {
                title="Ellipse | "+plane+" plane";instruction="Drag the semiaxis handles or enter exact dimensions.";showAccept=false;cancel="Done";
                form->addNumber("ellipseX","Centre U",entity->x1,"mm","Centre in sketch coordinates.",12);
                form->addNumber("ellipseY","Centre V",entity->y1,"mm","Centre in sketch coordinates.",12);
                form->addNumber("ellipseRx","Horizontal radius",entity->radius,"mm","First local semiaxis.",12);
                form->addNumber("ellipseRy","Vertical radius",entity->radiusY,"mm","Second local semiaxis.",12);
                form->addNumber("ellipseAngle","Rotation",entity->angle*180/juce::MathConstants<double>::pi,"deg","Local ellipse axes rotation.",12);
                const auto id=entity->id;
                form->addButton("ellipseApply","Apply ellipse dimensions",[this,id]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this),id]{if(!safe||!safe->form)return;for(const auto* key:{"ellipseX","ellipseY","ellipseRx","ellipseRy","ellipseAngle"})if(!safe->form->numberValid(key)){safe->showError("Enter finite ellipse dimensions.");return;}safe->sketchCanvas->edit("resize_ellipse",SketchCanvas::values({{"x",safe->form->number("ellipseX")},{"y",safe->form->number("ellipseY")},{"rx",safe->form->number("ellipseRx")},{"ry",safe->form->number("ellipseRy")},{"angle",safe->form->number("ellipseAngle")*juce::MathConstants<double>::pi/180}}),{id});});},"One undoable ellipse edit.");
                break;
            }
            if (entity->type == "bezier")
            {
                title = friendlyEntity(entity->id) + "  |  " + plane + " plane"; cancel = "Done";
                instruction = "Drag the endpoints (rings) or the square handles in the canvas, or type positions and press Apply.";
                form->addHeader("Endpoints (" + plane + " plane)");
                form->addNumber("p1u", "Start " + plane.substring(0, 1), entity->x1, "mm", "Curve start; joined vertices move with it.");
                form->addNumber("p1v", "Start " + plane.substring(1, 2), entity->y1, "mm", "Curve start; joined vertices move with it.");
                form->addNumber("p2u", "End " + plane.substring(0, 1), entity->x2, "mm", "Curve end; joined vertices move with it.");
                form->addNumber("p2v", "End " + plane.substring(1, 2), entity->y2, "mm", "Curve end; joined vertices move with it.");
                form->addHeader("Handles (control points)");
                form->addNumber("c1u", "Handle 1 " + plane.substring(0, 1), entity->cx1, "mm", "Control point at the start; sets the start tangent.");
                form->addNumber("c1v", "Handle 1 " + plane.substring(1, 2), entity->cy1, "mm", "Control point at the start; sets the start tangent.");
                form->addNumber("c2u", "Handle 2 " + plane.substring(0, 1), entity->cx2, "mm", "Control point at the end; sets the end tangent.");
                form->addNumber("c2v", "Handle 2 " + plane.substring(1, 2), entity->cy2, "mm", "Control point at the end; sets the end tangent.");
                form->addHeader("Continuity");
                const auto id = entity->id, sketchId = editingSketchId;
                for (const auto* end : { "p1", "p2" })
                {
                    const juce::String endName(end);
                    form->addButton(juce::String("smooth") + end, endName == "p1" ? "Smooth join at start" : "Smooth join at end", [this, id, sketchId, endName]
                    {
                        postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id, sketchId, endName]
                        {
                            if (safe == nullptr) return;
                            juce::String e;
                            if (!safe->service->smoothSketchJoint(sketchId, id, endName, e)) { safe->showError(e); return; }
                            safe->refreshFromDocument(true); safe->rebuildTaskPanel(false); safe->sketchCanvas->repaint();
                            safe->setMessage("Handle aligned with the connected segment: the join is tangent.", 0);
                        });
                    }, "Turn this end's handle onto the direction of the segment joined there (tangent join), keeping its length.");
                }
                addVertexSection();
                break;
            }
            const bool circle = entity->type == "circle";
            const bool diameter = circle && circleDiameterDriven(*sketch, entity->id);
            title = friendlyEntity(entity->id) + "  |  " + plane + " plane"; instruction = "Edit the entity's dimension and position, or add a constraint."; cancel = "Done";
            form->addHeader("Dimension");
            if (circle) form->addNumber("dimension", diameter ? "Diameter" : "Radius", diameter ? entity->radius * 2.0 : entity->radius, "mm", diameter ? "This circle is driven by a diameter constraint." : "Circle radius.", 9);
            else form->addNumber("dimension", "Length", std::hypot(entity->x2 - entity->x1, entity->y2 - entity->y1), "mm", "Change length while keeping the start and direction.",12);
            form->addHeader("Position (" + plane + " plane)");
            const juce::String point = circle ? "Centre " : "Start ";
            form->addNumber("u", point + plane.substring(0, 1), entity->x1, "mm", "Sketch-plane coordinate along " + plane.substring(0, 1) + ".", circle?9:12);
            form->addNumber("v", point + plane.substring(1, 2), entity->y1, "mm", "Sketch-plane coordinate along " + plane.substring(1, 2) + ".", circle?9:12);
            if (!circle)
            {
                instruction="Edit start/end coordinates or direction/length, then Apply. Start-coordinate edits keep the endpoint. Existing constraints remain active.";
                form->addNumber("endU","End "+plane.substring(0,1),entity->x2,"mm","Endpoint along the sketch's positive horizontal axis.",12);
                form->addNumber("endV","End "+plane.substring(1,2),entity->y2,"mm","Endpoint along the sketch's positive vertical axis.",12);
                form->addHeader("Direction and length");
                const auto angle=std::atan2(entity->y2-entity->y1,entity->x2-entity->x1);
                auto& directionEditor=form->addNumber("direction","Direction",angle*(lineAnglesInRadians?1.0:180.0/juce::MathConstants<double>::pi),lineAnglesInRadians?"rad":"deg","Counterclockwise from the positive horizontal sketch axis. Keeps the start and length.",15);
                directionEditor.setCaretPosition(0);
                directionEditor.onFocusLost=[safe=juce::Component::SafePointer<juce::TextEditor>(&directionEditor)]{if(safe!=nullptr)safe->setCaretPosition(0);};
                auto& unit=form->addChoice("angleUnit","Angle units",{"Degrees","Radians"},lineAnglesInRadians?1:0,"Display/edit direction in degrees or radians; remembered as a workspace preference.");
                unit.onChange=[this]
                {
                    const bool radians=form->choice("angleUnit")==1;
                    if(radians!=lineAnglesInRadians)
                    {
                        if(form->numberValid("direction"))
                            if(auto* editor=dynamic_cast<juce::TextEditor*>(form->control("direction")))
                            {editor->setText(juce::String(form->number("direction")*(radians?juce::MathConstants<double>::pi/180.0:180.0/juce::MathConstants<double>::pi),15),false);if(!editor->hasKeyboardFocus(true))editor->setCaretPosition(0);}
                        lineAnglesInRadians=radians;form->setUnit("direction",radians?"rad":"deg");
                    }
                    validateTask();
                };
                for(const auto* key:{"u","v","endU","endV"})
                    if(auto* editor=dynamic_cast<juce::TextEditor*>(form->control(key))) editor->onTextChange=[this]{syncLineProperties(false);};
                for(const auto* key:{"direction","dimension"})
                    if(auto* editor=dynamic_cast<juce::TextEditor*>(form->control(key))) editor->onTextChange=[this]{syncLineProperties(true);};
            }
            form->addHeader("Constraint");
            { juce::var solverStatus; juce::String solverError; if (service->sketchSolveStatus(editingSketchId, solverStatus, solverError)) form->addNote("solverStatus", "Sketch: " + solverStatus["summary"].toString(), 3); }
            const auto types = juce::StringArray::fromTokens(applicableConstraintTypes(), ",", {});
            auto& typeBox = form->addChoice("constraintType", "Type", types, 0, "Constraint to add to the selected entity.");
            form->addNumber("constraintValue", "Value", 0.0, "mm", "Value for the dimensional constraint.");
            form->addNote("second", "Second entity: " + (sketchSecondEntityId.isEmpty() ? juce::String("none (Shift-click another entity)") : friendlyEntity(sketchSecondEntityId)), 1);
            form->addButton("addConstraint", "Add Constraint", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->addConstraint(); }); }, "Add the chosen constraint.");
            const auto length = std::hypot(entity->x2 - entity->x1, entity->y2 - entity->y1), radius = entity->radius;
            auto syncValue = [this, length, radius, circle]
            {
                if (form == nullptr) return;
                const auto type = form->choiceText("constraintType").toLowerCase();
                const bool dimensional = type == "length" || type == "radius" || type == "diameter";
                form->setRowVisible("constraintValue", dimensional);
                form->setCaption("constraintValue", type == "diameter" ? "Diameter" : type == "radius" ? "Radius" : "Length");
                if (auto* e = dynamic_cast<juce::TextEditor*>(form->control("constraintValue"))) e->setText(juce::String(type == "diameter" ? radius * 2.0 : type == "radius" ? radius : (circle ? radius : length), 3), false);
                resized(); validateTask();
            };
            typeBox.onChange = syncValue;
            syncValue();
            addGeometricConstraintSection();
            if (!circle)
            {
                form->addHeader("Vertices");
                const auto id = entity->id; const auto mu = (entity->x1 + entity->x2) * 0.5, mv = (entity->y1 + entity->y2) * 0.5;
                form->addButton("insertVertex", "Insert vertex at midpoint", [this, id, mu, mv] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id, mu, mv] { if (safe != nullptr) safe->insertSketchVertex(id, mu, mv); }); },
                                "Split this line into two joined lines at its midpoint (or double-click the line where the vertex should go).");
                addVertexSection();
            }
            break;
        }
        case Task::newBox:
            title = "New Box"; instruction = "Enter the box size, then press Create Box. Set its placement afterwards in its properties."; accept = "Create Box";
            form->addHeader("Dimensions");
            form->addNumber("width", "Width (X)", boxSize[0], "mm", "Box size along X.");
            form->addNumber("depth", "Depth (Y)", boxSize[1], "mm", "Box size along Y.");
            form->addNumber("height", "Height (Z)", boxSize[2], "mm", "Box size along Z.");
            break;
        case Task::newCylinder:
            title = "New Cylinder"; instruction = "Enter the cylinder size, then press Create Cylinder. Set its placement afterwards in its properties."; accept = "Create Cylinder";
            form->addHeader("Dimensions");
            form->addNumber("radius", "Radius", cylinderSize[0], "mm", "Cylinder radius.");
            form->addNumber("height", "Height (Z)", cylinderSize[1], "mm", "Cylinder height along Z.");
            break;
        case Task::extrude:
            title = "Extrude"; instruction = "Choose a closed sketch profile in the model tree and set the distance."; accept = "Extrude";
            form->addHeader("Profile");
            form->addSlot("profile", "Profile", slotText(profileId, "Select a sketch in the tree"), selectedColour, true, [] {}, "The sketch whose closed profile is extruded.");
            form->addHeader("Extent");
            form->addNumber("distance", "Distance", extrudeDistance, "mm", "Extrusion distance from the sketch plane.");
            form->addToggle("reverse", "Reverse direction", false, "Extrude to the opposite side of the sketch plane.");
            break;
        case Task::modeling:
            title=djehuti::cad::modelingLabel(modelingKind);instruction="Select the source geometry and parameters. Preview validates the result before Apply.";accept=editingModelingId.isEmpty()?"Create":"Update";addModelingFields();break;
        case Task::cursor:
            title="Working Cursor";instruction="A movable construction point for placing references and operations. It is temporary: moving it never changes geometry or earlier operations.";accept="Done";cancel="Close";showAccept=false;addCursorFields();break;
        case Task::reference:
            title=editingReferenceId.isEmpty()?"New Construction Reference":"Construction Reference";instruction="Points, axes, coordinate systems and planes for placement, alignment, rotation, mirroring and scaling. Fixed references keep their coordinates; the others follow their source.";accept=editingReferenceId.isEmpty()?"Create":"Update";addReferenceFields();break;
        case Task::referenceTransform:
            title="Transform with References";instruction="Move, rotate, align, mirror or scale a body or occurrence using construction references. Occurrences change only their placement; part geometry is never altered.";accept="Apply";addReferenceTransformFields();break;
        case Task::gearPair:
            title=editingGearPairId.isEmpty()?"Gear Pair":"Edit Gear Pair";instruction="Shared module and pressure angle, individual tooth counts. Both gears sit on parallel Z shafts at the meshing centre distance with engaged teeth.";accept=editingGearPairId.isEmpty()?"Create pair":"Update pair";addGearPairFields();break;
        case Task::replication:
            title=replicationKind=="mirror"?"Mirror":replicationKind=="linearPattern"?"Linear Pattern":"Circular Pattern";instruction="Choose source bodies or a modeling feature, then references and distribution. Preview before applying.";accept=editingReplicationId.isEmpty()?"Create":"Update";addReplicationFields();break;
        case Task::hole:
            title="Drill Press / Hole";instruction="Pick a planar face, then set its U/V position, diameter and drilling depth.";accept=editingHoleId.isEmpty()?"Drill hole":"Update hole";
            form->addSlot("holeTarget","Support face",targetId.isEmpty()?juce::String("Pick a planar face"):featureName(targetId),targetColour,true,[this]{if(selection!=nullptr)selection->setMode(djehuti::cad::CadSelection::Mode::face);setMessage("Pick a planar face on the target body.",0);},"Select the planar entry face in Face mode.");
            addHoleFields(holeSettings,targetId);break;
        case Task::lathe:
            title = "Virtual Lathe"; instruction = "Select a sketch and closed contour, choose a document axis, then Preview and Turn part."; accept = editingLatheId.isEmpty()?"Turn part":"Update turned part";
            addLatheFields(); break;
        case Task::revolve:
            title = "Revolve"; instruction = "Choose a closed sketch and an axis in its plane. Set the rotation angle."; accept = "Revolve";
            addRevolveFields(revolveSettings, profileId);
            break;
        case Task::cut:
            title = "Cut Sketch"; instruction = "Choose a sketch profile and the Target body to cut. Pick in the tree or the model view."; accept = "Cut";
            form->addHeader("Inputs");
            form->addSlot("profile", "Profile", slotText(profileId, "Select a sketch in the tree"), selectedColour, profileId.isEmpty(), [] {}, "Closed sketch profile used as the cutter.");
            form->addSlot("target", "Target", slotText(targetId, "Select a body to cut"), targetColour, profileId.isNotEmpty(), [] {}, "Body that is cut (kept).");
            form->addHeader("Extent");
            form->addNumber("depth", "Depth", cutDepth, "mm", "Cut depth from the sketch plane.");
            form->addToggle("throughAll", "Through all", false, "Cut through the whole target.");
            form->addToggle("reverse", "Reverse direction", false, "Cut toward the opposite side of the sketch plane.");
            break;
        case Task::boolean:
        {
            const bool subtract = booleanKind == "subtract";
            title = booleanKind.substring(0, 1).toUpperCase() + booleanKind.substring(1); accept = title;
            instruction = subtract ? "Target is the body to keep; Tool is the body that cuts it. Click a slot, then pick a body in the tree or the model view."
                                   : "Choose the two bodies. Click a slot, then pick a body in the tree or the model view.";
            const auto first = subtract ? "Target" : "First body", second = subtract ? "Tool" : "Second body";
            form->addHeader("Bodies");
            form->addSlot("target", first, slotText(targetId, subtract ? "Select the body to keep" : "Select a body"), targetColour, activeRole == 0,
                          [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { safe->activeRole = 0; safe->rebuildTaskPanel(true); } }); }, "Click, then pick the body in the tree or the view.");
            form->addSlot("tool", second, slotText(toolId, subtract ? "Select the cutting body" : "Select a body"), toolColour, activeRole == 1,
                          [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { safe->activeRole = 1; safe->rebuildTaskPanel(true); } }); }, "Click, then pick the body in the tree or the view.");
            form->addButton("swap", "Swap", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) { std::swap(safe->targetId, safe->toolId); safe->updateHighlights(); safe->rebuildTaskPanel(true); } }); }, "Exchange the two roles.");
            form->addNote({}, subtract ? "Both source bodies stay in the feature history and are hidden after the operation. Undo restores them." : "Both source bodies stay in the feature history and are hidden after the operation.", 3);
            break;
        }
        case Task::chamfer:
        case Task::fillet:
        {
            const bool chamfer=task==Task::chamfer;
            title = chamfer?"Chamfer":"Fillet";
            instruction = chamfer?"Click each edge on one solid body in Edge mode to add it, then enter the distance. Clear selected edges to start again.":"Select a solid body and one or more of its edges in Edge mode, then enter the radius.";
            accept = chamfer?(editingChamferId.isEmpty()?"Chamfer":"Update Chamfer"):(editingFilletId.isEmpty()?"Fillet":"Update Fillet");
            form->addHeader("Body and Edges");
            form->addSlot("target", "Target body", slotText(targetId, "Select a body in tree or view"), targetColour, targetId.isEmpty(), [this] {
                postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] {
                    if (safe != nullptr) { safe->activeRole = 0; safe->rebuildTaskPanel(true); }
                });
            }, "Click, then pick the solid target body.");
            juce::String edgeSummary;
            if (filletEdges.empty())
            {
                edgeSummary = "0 edges selected (pick edges in Edge mode)";
            }
            else
            {
                juce::StringArray edgeNums;
                for (int idx : filletEdges) edgeNums.add(juce::String(idx));
                edgeSummary = juce::String((int)filletEdges.size()) + " edge" + (filletEdges.size() == 1 ? "" : "s") + " selected: " + edgeNums.joinIntoString(", ");
            }
            form->addNote("edgeCount", edgeSummary, filletEdges.size() > 4 ? 2 : 1);
            form->addButton("allEdges","Select All Edges (Ctrl+A)",[this]{chooseAll();},"Select nondegenerate edges shared by two distinct faces; seams and unsupported edges are excluded. The radius/distance is still validated by Preview/Apply.");
            form->addButton("boxEdges","Box select edges (B)",[this]{executeUiCommand("boxSelect");},"Left-to-right: fully enclosed. Right-to-left: intersecting. Includes obscured edges; adds to current target selection.");
            form->addButton("circleEdges","Circle select edges (C)",[this]{executeUiCommand("circleSelect");},"Drag centre to radius. Select intersecting projected edges, including obscured edges; adds to current target selection.");
            {
                form->addButton("clearEdges", "Clear selected edges", [this] {
                    postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] {
                        if (safe != nullptr) {
                            safe->filletEdges.clear();
                            if (safe->selection != nullptr) safe->selection->clear();
                            safe->rebuildTaskPanel(true);
                        }
                    });
                }, "Clear the currently selected edges.");
            }
            form->addHeader("Parameters");
            if(chamfer)
            {
                form->addNumber("chamferDistance","Distance",chamferDistance,"mm","Equal distance on both faces adjoining each edge.",12);
                form->addButton("chamferPreview","Preview",[this]{postUiAction([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)]{if(safe!=nullptr)safe->previewChamfer();});},"Validate and display the candidate without committing.");
                form->addButton("chamferClearPreview","Clear preview",[this]{clearChamferPreview(true);validateTask();},"Restore the source body for edge picking.");
            }
            else form->addNumber("radius", "Radius", filletRadius, "mm", "Constant fillet radius.");
            break;
        }
    }

    if (!previous.isEmpty() && task != Task::ik) form->restore(previous);
    taskTitle.setText(title, juce::dontSendNotification);
    taskInstruction.setText(instruction, juce::dontSendNotification);
    acceptButton.setButtonText(accept); cancelButton.setButtonText(cancel);
    acceptButton.setVisible(showAccept); cancelButton.setVisible(showCancel);
    taskViewport.setViewedComponent(form.get(), false);
    validateTask();
    resized();
    if (previousScroll > 0) taskViewport.setViewPosition(0, previousScroll);   // refreshes keep the reader's place
    repaint();
}

juce::String CadWorkspacePanel::applicableConstraintTypes() const
{
    if (const auto* sketch = service->document().findSketch(editingSketchId))
        for (const auto& e : sketch->entities)
            if (e.id == sketchEntityId) return e.type == "circle" ? "Radius,Diameter,Fixed,Coincident" : "Length,Horizontal,Vertical,Fixed,Coincident";
    return "Length,Horizontal,Vertical,Fixed,Coincident";
}

void CadWorkspacePanel::assignRole(const juce::String& id)
{
    if(task==Task::modeling){pickModeling({id,id,-1,-1});return;}
    if(task==Task::replication){pickReplication({id,id,-1,-1});return;}
    if (task == Task::newCoupling)
    {
        if (!isJoint(id)) { setMessage(featureName(id) + " is not a joint. Pick the two joints to couple in the Assembly group of the tree.", 1); return; }
        if (activeRole == 0) { couplingJointA = id; if (couplingJointB == id) couplingJointB.clear(); if (couplingJointB.isEmpty()) activeRole = 1; }
        else { couplingJointB = id; if (couplingJointA == id) couplingJointA.clear(); }
        commandMessage.clear(); rebuildTaskPanel(true); return;
    }
    if (task == Task::newJoint)
    {
        if (!isInstance(id)) { setMessage(featureName(id) + " is not an assembly instance. Create an instance of the body first (Instance).", 1); return; }
        if (activeRole == 0) { jointParentId = id; if (jointChildId == id) jointChildId.clear(); if (jointChildId.isEmpty()) activeRole = 1; }
        else { jointChildId = id; if (jointParentId == id) jointParentId.clear(); }
        commandMessage.clear(); updateHighlights(); rebuildTaskPanel(true); return;
    }
    if (task == Task::newInstance)
    {
        const auto body = isInstance(id) ? service->document().mechanicsData().findInstance(id)->featureId : id;
        if (!isSolid(body)) { setMessage(featureName(id) + " is not a solid body.", 2); return; }
        instanceBodyId = body; commandMessage.clear(); updateHighlights(); rebuildTaskPanel(true); return;
    }
    // Bodies picked through an assembly instance take part in modeling commands as their source body.
    const auto featureId = isInstance(id) ? service->document().mechanicsData().findInstance(id)->featureId : id;
    if (featureId != id) { assignRole(featureId); return; }
    const auto* f = service->document().find(id);
    if (f == nullptr) return;
    commandMessage.clear();
    if (task == Task::revolve && f->type == "sketch")
    {
        revolveSettings = readRevolveForm(); profileId = id;
        rebuildTaskPanel(false); return;
    }
    if (task == Task::extrude || task == Task::revolve || task == Task::cut)
    {
        if (f->type == "sketch") profileId = id;
        else if (task == Task::cut && isSolid(id)) targetId = id;
        else setMessage(f->name + " is not a sketch. Choose a sketch profile for " + (task == Task::extrude ? juce::String("Extrude.") : juce::String("Cut Sketch.")), 1);
    }
    else if (task == Task::boolean)
    {
        if (!isSolid(id)) { setMessage(f->name + " is not a solid body.", 2); return; }
        if (activeRole == 0) { targetId = id; if (toolId == id) toolId.clear(); if (toolId.isEmpty()) activeRole = 1; }
        else { toolId = id; if (targetId == id) targetId.clear(); if (targetId.isEmpty()) activeRole = 0; }
    }
    else if (task == Task::fillet || task == Task::chamfer)
    {
        if (!isSolid(id)) { setMessage(f->name + " is not a solid body.", 2); return; }
        targetId = id;
        filletEdges.clear();
    }
    updateHighlights();
    rebuildTaskPanel(true);
}

void CadWorkspacePanel::validateTask()
{
    if (form == nullptr) return;
    juce::String problem; int severity = 0;
    auto requirePositive = [&](const juce::String& key, const juce::String& label)
    {
        if (problem.isEmpty() && form->rowVisible(key) && (!form->numberValid(key) || form->number(key) <= 0.0)) { problem = label + " must be a number greater than zero."; severity = 2; }
    };
    auto requireNumber = [&](const juce::String& key, const juce::String& label)
    {
        if (problem.isEmpty() && form->rowVisible(key) && !form->numberValid(key)) { problem = label + " must be a number."; severity = 2; }
    };
    switch (task)
    {
        case Task::body:
            if (form->text("name").isEmpty()) { problem = "Name cannot be empty."; severity = 2; }
            for (const auto* key : { "width", "depth", "height", "radius" }) requirePositive(key, form->control(key) != nullptr ? juce::String(key).substring(0, 1).toUpperCase() + juce::String(key).substring(1) : juce::String());
            for (const auto* key : { "x", "y", "z" }) requireNumber(key, juce::String("Position ") + juce::String(key).toUpperCase());
            for (const auto* key : { "rx", "ry", "rz" }) requireNumber(key, juce::String("Rotation ") + juce::String(key).getLastCharacters(1).toUpperCase());
            break;
        case Task::createSketch:
            if (sketchPlane.isEmpty()) problem = "Choose the selected face, the XY, XZ or YZ plane, or a free plane.";
            requireNumber("offset", "Offset");
            if (sketchPlane == "FREE") for (const auto* key : { "planeOx", "planeOy", "planeOz", "planeRx", "planeRy", "planeRz" }) requireNumber(key, "The plane placement");
            if (sketchPlane == "ALIGN") { requireNumber("planeTiltU", "The tilt"); requireNumber("planeTiltV", "The tilt"); }
            if (sketchPlane == "FACE") requireNumber("planeSpin", "The spin");
            break;
        case Task::sketchEntity:
            requirePositive("dimension", "The dimension");
            requireNumber("u", "Position"); requireNumber("v", "Position");
            if(form->control("endU")!=nullptr)
            {
                for(const auto* key:{"endU","endV","direction"})requireNumber(key,key);
                if(form->number("dimension")<1.0e-8||std::hypot(form->number("endU")-form->number("u"),form->number("endV")-form->number("v"))<1.0e-8)
                    problem="Line endpoints must be distinct (length at least 0.00000001 mm).";
            }
            break;
        case Task::newBox: requirePositive("width", "Width"); requirePositive("depth", "Depth"); requirePositive("height", "Height"); break;
        case Task::newCylinder: requirePositive("radius", "Radius"); requirePositive("height", "Height"); break;
        case Task::modeling: {juce::String e;readModelingForm(e);if(e.isNotEmpty())problem=e;if(modelingRevision!=service->document().revision())problem="The model changed. Reopen this tool to refresh its sources.";break;}
        case Task::cursor: break;
        case Task::reference: {juce::String e;readReferenceForm(e);if(e.isNotEmpty())problem=e;break;}
        case Task::referenceTransform: {juce::String e;readReferenceTransform(e);if(e.isNotEmpty())problem=e;break;}
        case Task::gearPair: {juce::String e;readGearPairForm(e);if(e.isNotEmpty())problem=e;if(gearPairRevision!=service->document().revision())problem="The model changed. Reopen this tool to refresh the pair.";break;}
        case Task::replication: { juce::String e;readReplicationForm(e);if(e.isNotEmpty())problem=e;if(replicationRevision!=service->document().revision())problem="The model changed. Reopen this tool to refresh its references.";break; }
        case Task::hole: break;
        case Task::lathe: { juce::String e; readLatheForm(e); if(e.isNotEmpty()){problem=e;severity=2;} break; }
        case Task::revolve: break;
        case Task::extrude:
            if (profileId.isEmpty()) problem = "Select a sketch with a closed profile in the model tree.";
            requirePositive("distance", "Distance");
            break;
        case Task::cut:
            if (profileId.isEmpty()) problem = "Select the sketch profile in the model tree.";
            else if (targetId.isEmpty()) problem = "Select the Target body to cut in the tree or the model view.";
            if (!form->toggle("throughAll")) requirePositive("depth", "Depth");
            break;
        case Task::boolean:
        {
            const bool subtract = booleanKind == "subtract";
            if (targetId.isEmpty()) problem = subtract ? "Select the Target body (the body to keep)." : "Select the first body.";
            else if (toolId.isEmpty()) problem = subtract ? "Select the Tool body (the body that cuts the Target)." : "Select the second body.";
            else if (targetId == toolId) { problem = "Choose two different bodies."; severity = 2; }
            else if (!isSolid(targetId) || !isSolid(toolId)) { problem = "Both inputs must be solid bodies."; severity = 2; }
            break;
        }
        case Task::chamfer:
        case Task::fillet:
            if (targetId.isEmpty()) problem = "Select a solid target body.";
            else if (!isSolid(targetId)) problem = featureName(targetId) + " is not a solid body.";
            else if (filletEdges.empty()) problem = "Select at least one edge in Edge mode.";
            if(task==Task::chamfer)requirePositive("chamferDistance","Chamfer distance");else requirePositive("radius", "Radius");
            break;
        case Task::none: case Task::sketch: case Task::sketchEdit: break;
        default: validateMotionTask(problem, severity); break;
    }
    if (task == Task::revolve || (task == Task::body && form->control("angleDegrees") != nullptr))
    {
        if (revolveFormSketch().isEmpty()) { problem = "Select a closed sketch profile."; severity = 2; }
        requirePositive("angleDegrees", "Revolve angle");
        if (problem.isEmpty() && form->number("angleDegrees") > 360) { problem = "Revolve angle must be no greater than 360 degrees."; severity = 2; }
        const bool custom = form->choice("axisType") == 5;
        for (const auto* key : {"axisX", "axisY", "axisZ", "axisDX", "axisDY", "axisDZ"})
        { form->setRowVisible(key, custom); if (custom) requireNumber(key, "Custom axis coordinate"); }
        if (custom && problem.isEmpty() && std::hypot(form->number("axisDX"), form->number("axisDY"), form->number("axisDZ")) < 1e-12)
        { problem = "Custom axis direction must be nonzero."; severity = 2; }
    }
    if (task == Task::cut) form->setRowVisible("depth", !form->toggle("throughAll"));
    if(task==Task::chamfer&&chamferSelectionRevision!=service->document().revision()){problem="The model changed. Reopen Chamfer and reselect its edges.";severity=2;}
    if(form->control("holeDiameter")!=nullptr)
    {
        const int style=form->choice("holeStyle");form->setRowVisible("holeDepth",!form->toggle("holeThroughAll"));form->setRowVisible("holeHeadDiameter",style>0);form->setRowVisible("holeHeadDepth",style==1);form->setRowVisible("holeAngle",style==2);
        juce::String e;auto parameters=readHoleForm(e);djehuti::cad::CadHoleParameters p;
        if(parameters.isObject()){const auto target=parameters["target"].toString();parameters.getDynamicObject()->removeProperty("target");if(!isSolid(target))e="Choose a solid target and a planar face.";else if(e.isEmpty())djehuti::cad::readHoleParameters(parameters,p,e);}
        if(e.isNotEmpty()){problem=e;severity=2;}
        if(task==Task::hole&&holeSelectionRevision!=service->document().revision()){problem="The model changed. Reopen Drill Press and choose its face again.";severity=2;}
    }
    if(task==Task::reference)
    {
        const int assoc=form->choice("refAssoc"),kind=form->choice("refKind");   // 0 fixed, 1 follow, 2 cylinder axis, 3 face centre, 4 offset; 0 point, 1 axis, 2 cs, 3 plane
        const bool derived=assoc==2||assoc==3,follows=assoc!=0;
        form->setRowVisible("refSource",follows);form->setRowVisible("refFace",derived);form->setRowVisible("refUseFace",derived);
        const char* assocNotes[]{"Fixed: keeps exactly these world coordinates.","Follows the chosen occurrence or body. Typed values are world coordinates; the reference stays associative and keeps its offset in the source's frame.","Axis of the chosen cylindrical face (midpoint along it). Position and direction come from the face and cannot be typed.","Centre of the chosen face (planar faces also give the orientation). Position comes from the face and cannot be typed.","Offset from another reference. Typed values are world coordinates; the reference stays associative."};
        form->setCaption("refAssocNote",assocNotes[juce::jlimit(0,4,assoc)]);
        for(const auto* k:{"refOx","refOy","refOz"})form->setRowVisible(k,!derived);
        for(const auto* k:{"refDx","refDy","refDz"})form->setRowVisible(k,!derived&&(kind==1||kind==3));
        for(const auto* k:{"refRx","refRy","refRz"})form->setRowVisible(k,!derived&&kind==2);
    }
    if(task==Task::referenceTransform)
    {
        const int op=juce::jlimit(0,5,form->choice("trOp"));
        for(const auto* k:{"trDx","trDy","trDz"})form->setRowVisible(k,op==0);
        form->setRowVisible("trRef2",op==1||op==3);form->setRowVisible("trAngle",op==2);form->setRowVisible("trFlip",op==3);form->setRowVisible("trFactor",op==5);
        const char* first[]{"Displacement frame (optional)","Move to","Rotation axis","Source (on the part)","Mirror plane","Scale centre"};
        const char* help[]{"Move by the displacement in world axes, or in the axes of the chosen reference.","Move so the part's origin (or the 'move from' reference) lands on the chosen reference.","Rotate about the chosen axis (or a coordinate system's / plane's Z axis) by an exact angle.","Move and rotate so the source reference lands on the target: points coincide, axes become concentric, planes coplanar, coordinate systems match exactly.","Mirror a body across the plane. Create copy keeps the source body; occurrences cannot be mirrored.","Scale a box or cylinder body about the point. Occurrences are never scaled."};
        form->setCaption("trRef1",first[op]);form->setCaption("trRef2",op==1?"Move from (default: part origin)":"Target reference");form->setCaption("trHelp",help[op]);
    }
    if(task==Task::gearPair)
    {
        if(auto* button=form->control("gearPairPreview"))button->setEnabled(problem.isEmpty());
        juce::String e;const auto request=readGearPairForm(e);djehuti::cad::gear::PairPlan plan;
        if(e.isEmpty()&&djehuti::cad::gear::planPair(request,plan,e))
        {
            juce::String text="Centre distance "+juce::String(plan.values.centreDistance,4)+" mm | ratio "+juce::String(plan.values.ratio,6)+" (B turns opposite to A)\nContact ratio "+juce::String(plan.values.contactRatio,3)+" | tip clearance "+juce::String(std::min(plan.values.tipClearanceA,plan.values.tipClearanceB),4)+" mm";
            if(!plan.warnings.isEmpty())text<<"\n"<<plan.warnings[0];
            form->setCaption("gearPairDerived",text);
        }
        else form->setCaption("gearPairDerived",e);
    }
    if(task==Task::modeling)
    {
        if(auto* button=form->control("modelingPreview"))button->setEnabled(problem.isEmpty());
        if(modelingKind=="gear"){juce::String e;const auto current=readModelingForm(e);form->setCaption("gearDerived",current.isObject()?gearDerivedText(current):e);}
        if(modelingKind=="text"){const int operation=form->choice("advTextOperation"),reference=form->choice("advTextPlane");form->setRowVisible("adv_clearanceMm",operation==3);form->setRowVisible("advTextPick",reference==3);form->setRowVisible("advTextFace",reference==3);form->setRowVisible("advTextTarget",operation!=0);}
        else if(!djehuti::cad::isSurfaceType(modelingKind)&&modelingKind!="mill")form->setRowVisible("advTarget",form->choice("advOperation")!=0);
        if(modelingKind=="sweep")for(const auto* component:{"X","Y","Z"})form->setRowVisible(juce::String("advBinormal")+component,form->choice("advOrientation")==2);
        if(modelingKind=="mill")
        {
            const int strategy=form->choice("advStrategy"),reference=form->choice("advReference");form->setRowVisible("advRegion",strategy==0);form->setRowVisible("advPath",strategy!=0);form->setRowVisible("advClearPath",strategy!=0);form->setRowVisible("advCompensation",strategy==2);form->setRowVisible("adv_depth",!form->toggle("adv_throughAll"));
            for(const auto* component:{"X","Y","Z"}){form->setRowVisible(juce::String("advOrigin")+component,reference==3);form->setRowVisible(juce::String("advNormal")+component,reference==3);}form->setRowVisible("advReferencePick",reference==4);
        }
    }
    if(task==Task::replication)
    {
        for(const auto& key:juce::StringArray{"plane","direction1","direction2","axis"})if(form->control(key+"Type")!=nullptr)
        {
            const auto index=form->choice(key+"Type");const bool custom=index==3;for(const auto* letter:{"X","Y","Z"}){form->setRowVisible(key+"O"+letter,custom);form->setRowVisible(key+"D"+letter,custom);}
            form->setRowVisible(key+"Pick",index>=4);form->setRowVisible(key+"Picked",index>=4);
        }
        if(auto* button=form->control("repPreview"))button->setEnabled(problem.isEmpty());
    }
    if(form->control("chamferDistance")!=nullptr)requirePositive("chamferDistance","Chamfer distance");
    if(auto* button=form->control("chamferPreview"))button->setEnabled(problem.isEmpty());
    if(auto* button=form->control("chamferClearPreview"))button->setEnabled(chamferPreviewActive);
    validationMessage = problem; validationSeverity = severity;
    acceptButton.setEnabled(problem.isEmpty());
    setMessage(commandMessage, commandSeverity);
}

void CadWorkspacePanel::setMessage(const juce::String& text, int severity)
{
    if (&text != &commandMessage) { commandMessage = text; commandSeverity = severity; }
    const bool showValidation = validationMessage.isNotEmpty() && (commandMessage.isEmpty() || validationSeverity >= commandSeverity);
    const auto shown = showValidation ? validationMessage : commandMessage;
    const auto level = showValidation ? validationSeverity : commandSeverity;
    messageLabel.setText(shown, juce::dontSendNotification);
    messageLabel.setColour(juce::Label::textColourId, level == 2 ? juce::Colour(0xffff8a80) : level == 1 ? juce::Colour(0xffffcf70) : juce::Colour(0xff8fd7c7));
    messageLabel.setColour(juce::Label::backgroundColourId, shown.isEmpty() ? juce::Colours::transparentBlack : (level == 2 ? juce::Colour(0x33ff5a50) : level == 1 ? juce::Colour(0x26ffcf70) : juce::Colour(0x1f2a8c99)));
    statusLabel.setText(editingSketchId.isNotEmpty() ? "Editing " + featureName(editingSketchId) + "  |  " + sketchCanvas->tool() + " tool  |  Esc cancels the current gesture" : (shown.isNotEmpty() ? shown : juce::String("Select a body, create a sketch, or choose Subtract.")), juce::dontSendNotification);
    resized();
}

void CadWorkspacePanel::acceptTask()
{
    if (form == nullptr || !acceptButton.isEnabled()) return;
    juce::String e, id;
    const auto& document = service->document();
    switch (task)
    {
        case Task::body:
        {
            const auto* f = document.find(selectedId);
            if (f == nullptr) return;
            const auto name = form->text("name");
            const auto w = form->control("width") ? form->number("width") : f->width, d = form->control("depth") ? form->number("depth") : f->depth;
            const auto h = form->control("height") ? form->number("height") : f->height, r = form->control("radius") ? form->number("radius") : f->radius;
            const auto x = form->number("x"), y = form->number("y"), z = form->number("z");
            bool ok = true;
            if (f->type == "revolve" && !f->lathe)
            {
                const auto p = readRevolveForm(); const auto sketch = revolveFormSketch();
                if (sketch != f->sketchId || juce::JSON::toString(djehuti::cad::revolveParametersToJson(p),false,17) != juce::JSON::toString(djehuti::cad::revolveParametersToJson(f->revolve),false,17))
                    ok = service->updateRevolve(selectedId, sketch, p, e);
                if (!ok) { showError(e); return; }
                f = document.find(selectedId);
            }
            if(f->type=="hole")
            {
                auto parameters=readHoleForm(e);if(e.isNotEmpty()){showError(e);return;}auto* args=new juce::DynamicObject();args->setProperty("action","update");args->setProperty("id",selectedId);args->setProperty("parameters",parameters);const auto reply=service->holeCommand(args);
                if(!(bool)reply["ok"]){showError(reply["error"].toString());return;}f=document.find(selectedId);
            }
            if(f->type=="chamfer")
            {
                const auto request=chamferArguments("update");clearChamferPreview(false);const auto reply=service->chamferCommand(request);
                if(!(bool)reply["ok"]){showError(reply["error"].toString());return;}f=document.find(selectedId);
            }
            if(f->type=="fillet")
            {
                if(r > 0 && std::abs(r - f->radius) > 1e-9)
                {
                    ok = service->updateFillet(selectedId, f->targetFeatureId, service->document().filletEdgeIndices(selectedId), r, e);
                    if(!ok){showError(e);return;}f=document.find(selectedId);
                }
            }
            if (ok && name != f->name) ok = service->rename(selectedId, name, e);
            if (ok && (f = document.find(selectedId)) != nullptr && (f->type!="chamfer" && f->type!="hole" && (w != f->width || d != f->depth || h != f->height || r != f->radius))) ok = service->setDimensions(selectedId, w, d, h, r, e);
            if (ok && (f = document.find(selectedId)) != nullptr)
            {
                const auto rx = form->control("rx") ? form->number("rx") : f->rx, ry = form->control("ry") ? form->number("ry") : f->ry, rz = form->control("rz") ? form->number("rz") : f->rz;
                if (x != f->x || y != f->y || z != f->z || rx != f->rx || ry != f->ry || rz != f->rz) ok = service->setPlacement(selectedId, x, y, z, rx, ry, rz, e);
            }
            refreshFromDocument(true);
            rebuildTaskPanel(false);
            if (!ok) showError(e); else setMessage("Changes applied.", 0);
            return;
        }
        case Task::sketch: enterSketch(selectedId); return;
        case Task::createSketch:
            if (sketchPlane == "FREE" || sketchPlane == "ALIGN" || (sketchPlane == "FACE" && (form->number("offset") != 0.0 || form->number("planeSpin") != 0.0)))
            {
                juce::var spec(new juce::DynamicObject()); auto* o = spec.getDynamicObject();
                const auto numbers = [](double a, double b, double c2) { juce::Array<juce::var> v; v.add(a); v.add(b); v.add(c2); return juce::var(v); };
                if (sketchPlane == "FREE")
                {
                    o->setProperty("mode", "free"); o->setProperty("origin", numbers(form->number("planeOx"), form->number("planeOy"), form->number("planeOz")));
                    o->setProperty("rotation", numbers(form->number("planeRx"), form->number("planeRy"), form->number("planeRz")));
                }
                else
                {
                    djehuti::cad::CadFaceInfo support; juce::String reason;
                    if (!selectedSupport(support, reason)) { showError(reason); return; }
                    juce::var base(new juce::DynamicObject()); base.getDynamicObject()->setProperty("type", "face"); base.getDynamicObject()->setProperty("feature", support.featureId); base.getDynamicObject()->setProperty("face", support.token);
                    o->setProperty("base", base);
                    if (sketchPlane == "FACE") { o->setProperty("associate", true); o->setProperty("spin", form->number("planeSpin")); }
                    else
                    {
                        juce::Array<juce::var> turns;
                        for (const auto& [axis, key] : { std::pair<const char*, const char*> { "u", "planeTiltU" }, { "v", "planeTiltV" } })
                            if (form->number(key) != 0.0) { juce::var turn(new juce::DynamicObject()); turn.getDynamicObject()->setProperty("axis", axis); turn.getDynamicObject()->setProperty("angle", form->number(key)); turns.add(turn); }
                        if (!turns.isEmpty()) o->setProperty("rotate", juce::var(turns));
                    }
                }
                o->setProperty("offset", form->number("offset"));
                if (!service->createSketchPlane(spec, id, e)) { showError(e); return; }
                if (selection != nullptr) selection->clear();
                refreshFromDocument(true);
                enterSketch(id);
                setMessage(featureName(id) + " created. " + service->sketchPlaneInfo(id)["relationship"].toString() + ". Choose a drawing tool.", 0);
                return;
            }
            if (sketchPlane == "FACE")
            {
                djehuti::cad::CadFaceInfo support; juce::String reason;
                if (!selectedSupport(support, reason)) { showError(reason); return; }
                if (!service->createFaceSketch(support.featureId, support.token, id, e)) { showError(e); return; }
                if (selection != nullptr) selection->clear();
                refreshFromDocument(true);
                enterSketch(id);
                setMessage(featureName(id) + " created on face " + support.token + " of " + featureName(support.featureId) + ". Choose a drawing tool.", 0);
                return;
            }
            if (!service->createSketch(sketchPlane, form->number("offset"), id, e)) { showError(e); return; }
            refreshFromDocument(true);
            enterSketch(id);
            setMessage(featureName(id) + " created on the " + sketchPlane + " plane. Choose a drawing tool.", 0);
            return;
        case Task::sketchEdit: finishSketch(); return;
        case Task::sketchEntity:
        {
            const auto* sketch = document.findSketch(editingSketchId);
            const djehuti::cad::CadSketchEntity* entity = nullptr;
            if (sketch != nullptr) for (const auto& item : sketch->entities) if (item.id == sketchEntityId) entity = &item;
            if (entity == nullptr) return;
            if (entity->type == "bezier")
            {
                // Each changed point is one move (endpoints carry what is joined to them); usually one changes.
                const auto sketchId = editingSketchId, entityId = sketchEntityId;
                const struct { const char* ref; const char* u; const char* v; double x, y; } points[] {
                    { "p1", "p1u", "p1v", entity->x1, entity->y1 }, { "p2", "p2u", "p2v", entity->x2, entity->y2 },
                    { "c1", "c1u", "c1v", entity->cx1, entity->cy1 }, { "c2", "c2u", "c2v", entity->cx2, entity->cy2 } };
                bool ok = true, changed = false;
                for (const auto& p : points)
                {
                    const auto u = form->number(p.u), v = form->number(p.v);
                    if (std::abs(u - p.x) <= 1.0e-9 && std::abs(v - p.y) <= 1.0e-9) continue;
                    changed = true;
                    if (!(ok = service->moveSketchPoint(sketchId, entityId + ":" + p.ref, u, v, e))) break;
                }
                refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
                if (!ok) showError(e); else setMessage(changed ? "Curve updated." : "No changes to apply.", 0);
                return;
            }
            if(entity->type=="line")
            {
                const auto u=form->number("u"),v=form->number("v"),endU=form->number("endU"),endV=form->number("endV");
                const auto sketchId=editingSketchId,entityId=sketchEntityId;
                const bool changed=std::abs(u-entity->x1)>1.0e-12||std::abs(v-entity->y1)>1.0e-12||std::abs(endU-entity->x2)>1.0e-12||std::abs(endV-entity->y2)>1.0e-12;
                const bool ok=!changed||service->setSketchLineGeometry(sketchId,entityId,u,v,endU,endV,e);
                refreshFromDocument(true);rebuildTaskPanel(false);sketchCanvas->repaint();
                if(!ok)showError(e);else setMessage(changed?"Line updated.":"No changes to apply.",0);
                return;
            }
            const bool circle = entity->type == "circle", diameter = circle && circleDiameterDriven(*sketch, entity->id);
            const auto current = circle ? (diameter ? entity->radius * 2.0 : entity->radius) : std::hypot(entity->x2 - entity->x1, entity->y2 - entity->y1);
            const auto u = form->number("u"), v = form->number("v"), value = form->number("dimension");
            const auto sketchId = editingSketchId, entityId = sketchEntityId;
            const bool moved = std::abs(u - entity->x1) > 1.0e-9 || std::abs(v - entity->y1) > 1.0e-9, resized_ = std::abs(value - current) > 1.0e-9;
            bool ok = true;
            if (moved || resized_) ok = service->editSketchEntity(sketchId, entityId, moved, u, v, resized_, value, e);   // one Apply = one undo step
            refreshFromDocument(true);
            rebuildTaskPanel(false);
            if (!ok) showError(e); else setMessage(moved || resized_ ? "Sketch entity updated." : "No changes to apply.", 0);
            return;
        }
        case Task::newBox:
            boxSize[0] = form->number("width"); boxSize[1] = form->number("depth"); boxSize[2] = form->number("height");
            if (!service->createBox(boxSize[0], boxSize[1], boxSize[2], id, e)) { showError(e); return; }
            refreshFromDocument(true); selectFeature(id); setMessage(featureName(id) + " created at the origin.", 0);
            return;
        case Task::newCylinder:
            cylinderSize[0] = form->number("radius"); cylinderSize[1] = form->number("height");
            if (!service->createCylinder(cylinderSize[0], cylinderSize[1], id, e)) { showError(e); return; }
            refreshFromDocument(true); selectFeature(id); setMessage(featureName(id) + " created at the origin.", 0);
            return;
        case Task::modeling:
        {
            const auto p=readModelingForm(e);if(e.isNotEmpty()){showError(e);return;}
            if(modelingKind=="tslot_rail")
            {
                auto* request=new juce::DynamicObject();request->setProperty("action",editingModelingId.isEmpty()?"create":"update");request->setProperty("id",editingModelingId);request->setProperty("part","rail");request->setProperty("parameters",p);clearModelingView();
                const auto result=service->tslotCommand(request);
                if(!(bool)result["ok"]){showModelingSources();showError(result["error"].toString());return;}
                id=result["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("T-slot rail applied.",0);return;
            }
            if(modelingKind=="din_bottom"&&editingModelingId.isEmpty())
            {
                auto module=juce::JSON::parse(juce::JSON::toString(p,false,17));module.getDynamicObject()->removeProperty("module");
                module.getDynamicObject()->setProperty("xMm",form->numberValid("adv_xMm")?form->number("adv_xMm"):0.0);module.getDynamicObject()->setProperty("screwAdvanceMm",form->numberValid("adv_screwAdvanceMm")?form->number("adv_screwAdvanceMm"):0.0);
                for(const auto& f:service->document().features())if(f.type=="din_rail"){module.getDynamicObject()->setProperty("rail",f.id);break;}
                auto* request=new juce::DynamicObject();request->setProperty("action","module");request->setProperty("parameters",module);clearModelingView();
                const auto result=service->dinCommand(request);
                if(!(bool)result["ok"]){showModelingSources();showError(result["error"].toString());return;}
                id=result["bottom"].toString();refreshFromDocument(true);selectFeature(id);setMessage("DIN module created: bottom, clip and friction screw.",0);return;
            }
            auto* a=new juce::DynamicObject();a->setProperty("action",editingModelingId.isEmpty()?"create":"update");a->setProperty("id",editingModelingId);a->setProperty("parameters",p);clearModelingView();const auto result=service->modelingCommand(modelingKind,a);
            if(!(bool)result["ok"]){showModelingSources();showError(result["error"].toString());return;}id=result["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("Modeling feature applied.",0);return;
        }
        case Task::reference: acceptReference(); return;
        case Task::referenceTransform: acceptReferenceTransform(); return;
        case Task::cursor: return;
        case Task::gearPair:
        {
            const auto request=readGearPairForm(e);if(e.isNotEmpty()){showError(e);return;}
            auto* a=new juce::DynamicObject();a->setProperty("action",editingGearPairId.isEmpty()?"create":"update");a->setProperty("id",editingGearPairId);a->setProperty("parameters",request);
            clearGearPairView();const auto result=service->gearPairCommand(juce::var(a));
            if(!(bool)result["ok"]){showError(result["error"].toString());return;}
            id=result["gearA"].toString();refreshFromDocument(true);selectFeature(id);
            setMessage("Gear pair applied: centre distance "+juce::String((double)result["plan"]["centreDistance"],4)+" mm, ratio "+juce::String((double)result["plan"]["ratio"],6)+".",0);return;
        }
        case Task::replication:
        {
            auto p=readReplicationForm(e);if(e.isNotEmpty()){showError(e);return;}auto* a=new juce::DynamicObject();a->setProperty("action",editingReplicationId.isEmpty()?"create":"update");a->setProperty("id",editingReplicationId);a->setProperty("parameters",p);clearReplicationView();const auto r=service->replicationCommand(replicationKind,a);
            if(!(bool)r["ok"]){showReplicationSources();showError(r["error"].toString());return;}id=r["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("Parametric "+replicationKind+" applied.",0);return;
        }
        case Task::hole:
        {
            auto parameters=readHoleForm(e);if(e.isNotEmpty()){showError(e);return;}auto* args=new juce::DynamicObject();args->setProperty("action",editingHoleId.isEmpty()?"create":"update");args->setProperty("id",editingHoleId);args->setProperty("parameters",parameters);clearHoleSource();
            const auto reply=service->holeCommand(args);if(!(bool)reply["ok"]){if(editingHoleId.isNotEmpty())showHoleSource();showError(reply["error"].toString());return;}
            id=reply["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("Hole drilled.",0);return;
        }
        case Task::lathe:
        {
            auto parameters=readLatheForm(e);if(e.isNotEmpty()){showError(e);return;}
            auto* args=new juce::DynamicObject();args->setProperty("action",editingLatheId.isEmpty()?"create":"update");args->setProperty("id",editingLatheId);args->setProperty("parameters",parameters);
            const auto reply=service->latheCommand(args);if(!(bool)reply["ok"]){showError(reply["error"].toString());return;}
            id=reply["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("Turned part updated from its editable profile.",0);return;
        }
        case Task::revolve:
            revolveSettings = readRevolveForm();
            if (!service->createRevolve(revolveFormSketch(), revolveSettings, id, e)) { showError(e); return; }
            refreshFromDocument(true); selectFeature(id); setMessage(featureName(id) + " created.", 0);
            return;
        case Task::extrude:
            extrudeDistance = form->number("distance");
            if (!service->createExtrude(profileId, extrudeDistance, form->toggle("reverse"), id, e)) { showError(e); return; }
            refreshFromDocument(true); selectFeature(id); setMessage(featureName(id) + " created from " + featureName(profileId) + ".", 0);
            return;
        case Task::cut:
        {
            const bool through = form->toggle("throughAll");
            if (!through) cutDepth = form->number("depth");
            const auto target = targetId, profile = profileId;
            if (!service->createCut(profile, target, through ? 0.0 : cutDepth, through, form->toggle("reverse"), id, e)) { showError(e); return; }
            refreshFromDocument(true); selectFeature(id); setMessage(featureName(id) + " cut " + featureName(profile) + " from " + featureName(target) + ". The original body is hidden; Undo restores it.", 0);
            return;
        }
        case Task::boolean:
        {
            const auto target = targetId, tool = toolId, kind = booleanKind;
            const auto* a = document.find(target); const auto* b = document.find(tool);
            const auto targetVolume = a != nullptr ? volumeOf(a->shape) : 0.0, toolVolume = b != nullptr ? volumeOf(b->shape) : 0.0;
            if (!service->booleanOp(kind, target, tool, id, e)) { showError(e); return; }
            const auto* result = document.find(id);
            const auto resultVolume = result != nullptr ? volumeOf(result->shape) : 0.0;
            refreshFromDocument(true); selectFeature(id);
            const auto tolerance = 1.0e-6 * juce::jmax(1.0, targetVolume + toolVolume);
            if (kind == "subtract" && std::abs(resultVolume - targetVolume) <= tolerance)
                setMessage("The Tool does not intersect the Target, so " + featureName(id) + " has the same shape as " + featureName(target) + ". Undo removes it.", 1);
            else if (kind == "union" && std::abs(resultVolume - (targetVolume + toolVolume)) <= tolerance)
                setMessage("The bodies do not overlap, so " + featureName(id) + " keeps them as separate solids.", 1);
            else
                setMessage(featureName(id) + " created. " + featureName(target) + " and " + featureName(tool) + " are hidden in the tree; Undo restores them.", 0);
            return;
        }
        case Task::chamfer:
        {
            const auto request=chamferArguments(editingChamferId.isEmpty()?"create":"update");chamferDistance=form->number("chamferDistance");clearChamferPreview(false);
            const auto reply=service->chamferCommand(request);if(!(bool)reply["ok"]){showError(reply["error"].toString());return;}
            id=reply["id"].toString();refreshFromDocument(true);selectFeature(id);setMessage("Chamfer applied.",0);return;
        }
        case Task::fillet:
        {
            filletRadius = form->number("radius");
            const auto target = targetId;
            const auto edges = filletEdges;
            bool ok = false;
            if (editingFilletId.isNotEmpty())
            {
                ok = service->updateFillet(editingFilletId, target, edges, filletRadius, e);
                id = editingFilletId;
            }
            else
            {
                ok = service->createFillet(target, edges, filletRadius, id, e);
            }
            if (!ok) { showError(e); return; }
            clearChamferPreview(false);
            refreshFromDocument(true); selectFeature(id);
            setMessage(featureName(id) + (editingFilletId.isNotEmpty() ? " updated." : " created. " + featureName(target) + " is hidden in the tree; Undo restores it."), 0);
            return;
        }
        case Task::none: return;
        default: acceptMotionTask(); return;
    }
}

void CadWorkspacePanel::cancelTask()
{
    surfacePreviewWanted=false;surfacePreviewDue=0;
    clearLatheView();clearModelingView();clearGearPairView();clearReplicationView();clearHoleSource();clearChamferPreview(false);
    if (task == Task::fillet || task == Task::chamfer)
    {
        filletEdges.clear();
        const auto restoreId = editingFilletId.isNotEmpty() ? editingFilletId : (editingChamferId.isNotEmpty() ? editingChamferId : (targetId.isNotEmpty() ? targetId : selectedId));
        editingFilletId.clear();
        editingChamferId.clear();
        if (selection != nullptr) { selection->setMode(djehuti::cad::CadSelection::Mode::body); selection->clear(); }
        selectFeature(restoreId);
        setMessage("Command cancelled; the model is unchanged.", 0);
        return;
    }
    switch (task)
    {
        case Task::body: rebuildTaskPanel(false); setMessage("Changes reverted.", 0); return;
        case Task::sketchEntity: selectSketchEntity({}, false); return;
        case Task::sketchEdit: case Task::sketch: case Task::none: return;
        case Task::cursor: case Task::reference: modelView.setCursorPlacing(false); closeConstructionTask(); setMessage("Closed.", 0); return;
        case Task::instance: case Task::joint: case Task::coupling: rebuildTaskPanel(false); setMessage("Changes reverted.", 0); return;
        case Task::ik: ikDraft.reset(); ikDirty = false; selectFeature({}); setMessage("IK panel closed. The pose shown stays until you reset the preview.", 0); return;
        default: break;
    }
    selectFeature(selectedId);
    setMessage("Command cancelled; the model is unchanged.", 0);
}

void CadWorkspacePanel::enterSketch(const juce::String& sketchId)
{
    if (service->document().findSketch(sketchId) == nullptr) { showError("Select an existing sketch to edit."); return; }
    editingSketchId = selectedId = sketchId; sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchConstraintId.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    task = Task::sketchEdit; commandMessage.clear(); validationMessage.clear();
    modelView.setVisible(false); sketchCanvas->setVisible(true);
    sketchCanvas->setSketch(sketchId); sketchCanvas->setSelection({}, {}); sketchCanvas->setTool("select");
    sketchCanvas->grabKeyboardFocus();
    syncTreeSelection(); updateHighlights(); updateToolbar();
    rebuildTaskPanel(false);resized();
    repaint();
}

void CadWorkspacePanel::finishSketch()
{
    if (editingSketchId.isEmpty()) return;
    const auto sketchId = editingSketchId;
    sketchCanvas->cancelGesture(); sketchCanvas->setTool("select");
    editingSketchId.clear(); sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchConstraintId.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    sketchCanvas->setVisible(false); modelView.setVisible(true); modelView.setSnapshot(service->snapshot());
    selectedId = sketchId; task = Task::sketch;
    commandMessage = "Sketch finished. Use Extrude or Cut Sketch with this profile."; commandSeverity = 0; validationMessage.clear();
    syncTreeSelection(); updateHighlights(); updateToolbar();
    rebuildTaskPanel(false);resized();
    repaint();
}

void CadWorkspacePanel::setSketchTool(const juce::String& tool)
{
    sketchCanvas->setTool(tool);
    if (juce::StringArray{"line","rectangle","circle","ellipse","curve","point","arc","polygon","slot","spline"}.contains(tool)) { sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchConstraintId.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear(); sketchCanvas->setSelection({}, {}); task = Task::sketchEdit; }
    sketchCanvas->grabKeyboardFocus();
    syncTreeSelection();updateToolbar();
    rebuildTaskPanel(false);
}

void CadWorkspacePanel::chooseConstraint()
{
    if (sketchEntityId.isEmpty()) { setMessage("Select a sketch entity first (Select tool, click the entity), then choose a constraint.", 1); return; }
    juce::PopupMenu menu;
    const auto types = juce::StringArray::fromTokens(applicableConstraintTypes(), ",", {});
    for (int i = 0; i < types.size(); ++i) menu.addItem(i + 1, types[i]);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&constrainButton), [safe = juce::Component::SafePointer<CadWorkspacePanel>(this)](int result)
    {
        if (safe == nullptr || result <= 0 || safe->form == nullptr) return;
        if (auto* box = dynamic_cast<juce::ComboBox*>(safe->form->control("constraintType"))) box->setSelectedItemIndex(result - 1, juce::sendNotificationSync);
        safe->setMessage("Set the value if needed, then press Add Constraint.", 0);
    });
}

void CadWorkspacePanel::addConstraint()
{
    if (form == nullptr || sketchEntityId.isEmpty()) return;
    const auto type = form->choiceText("constraintType").toLowerCase();
    const bool dimensional = type == "length" || type == "radius" || type == "diameter";
    if (type == "coincident" && sketchSecondEntityId.isEmpty()) { showError("Coincident needs a second entity: Shift-click another entity in the sketch."); return; }
    if (dimensional && (!form->numberValid("constraintValue") || form->number("constraintValue") <= 0.0)) { showError("The constraint value must be a number greater than zero."); return; }
    juce::String id, e;
    if (!service->addSketchConstraint(editingSketchId, type == "fixed" ? "fixed" : type, sketchEntityId, sketchSecondEntityId, dimensional ? form->number("constraintValue") : 0.0, id, e)) { showError(e); return; }
    refreshFromDocument(true);
    rebuildTaskPanel(false);
    setMessage(type.substring(0, 1).toUpperCase() + type.substring(1) + " constraint added.", 0);
}

// ---- Order 3: geometric constraints from the picked geometry -------------------------------------------------------------------------------------
namespace
{
juce::String constraintTitle(const juce::String& type)
{
    if (type == "hdistance") return "Horizontal distance";
    if (type == "vdistance") return "Vertical distance";
    if (type == "pdistance") return "Aligned distance";
    if (type == "linedistance") return "Distance to line";
    if (type == "equalLength") return "Equal length";
    if (type == "equalRadius") return "Equal radius";
    if (type == "pointOn") return "Point on";
    return type.substring(0, 1).toUpperCase() + type.substring(1);
}
}

double CadWorkspacePanel::measuredRelationAngle() const
{
    const auto* sketch = service->document().findSketch(editingSketchId); if (sketch == nullptr) return 0.0;
    const djehuti::cad::CadSketchEntity* a = nullptr; const djehuti::cad::CadSketchEntity* b = nullptr;
    for (const auto& e : sketch->entities) { if (sketchPicks.size() > 0 && e.id == sketchPicks[0]) a = &e; if (sketchPicks.size() > 1 && e.id == sketchPicks[1]) b = &e; }
    const double pi = juce::MathConstants<double>::pi;
    double degrees = 0.0;
    if (a != nullptr && b == nullptr && a->type == "line") degrees = std::atan2(a->y2 - a->y1, a->x2 - a->x1) * 180.0 / pi;
    else if (a != nullptr && b == nullptr && a->type == "arc") degrees = djehuti::cad::sketchgeom::arcSweep(*a) * 180.0 / pi;
    else if (a != nullptr && b != nullptr && a->type == "line" && b->type == "line")
    {
        const double ax = a->x2 - a->x1, ay = a->y2 - a->y1, bx = b->x2 - b->x1, by = b->y2 - b->y1;
        degrees = std::atan2(ax * by - ay * bx, ax * bx + ay * by) * 180.0 / pi;
    }
    return std::round(degrees * 1000.0) / 1000.0;
}

// Reads the picked geometry (entities in click order; selected vertices) as the tokens a constraint needs, or says what to pick.
bool CadWorkspacePanel::constraintTokens(const juce::String& type, juce::String& first, juce::String& second, juce::String& third, double& value, juce::String& problem) const
{
    const auto* sketch = service->document().findSketch(editingSketchId);
    if (sketch == nullptr) { problem = "No sketch is open."; return false; }
    const auto typeOf = [&](const juce::String& id) { for (const auto& e : sketch->entities) if (e.id == id) return e.type; return juce::String(); };
    const auto& picks = sketchPicks;
    first = second = third = {}; value = 0.0;
    const auto pickTwo = [&](const char* what)
    {
        if (picks.size() < 2) { problem = juce::String("Pick two ") + what + ": click the first, Shift-click the second. The first stays where it is and the second moves."; return false; }
        first = picks[0]; second = picks[1]; return true;
    };
    if (type == "parallel" || type == "perpendicular" || type == "collinear" || type == "equalLength") return pickTwo("lines");
    if (type == "equalRadius" || type == "concentric") return pickTwo("circles or arcs");
    if (type == "tangent") return pickTwo("curves (line, circle, arc or spline end)");
    if (type == "angle")
    {
        if (picks.isEmpty()) { problem = "Pick a line (angle to the horizontal), two lines (angle from the first to the second) or an arc (its sweep)."; return false; }
        first = picks[0]; if (picks.size() > 1) second = picks[1];
        if (form == nullptr || !form->numberValid("relAngle")) { problem = "The angle must be a number in degrees."; return false; }
        value = form->number("relAngle"); return true;
    }
    // Relations that name points: vertices picked on the canvas, then point entities, circle/ellipse centres and arc centres.
    juce::StringArray points;
    for (const auto& ref : sketchVertexRefs) points.add(ref);
    for (const auto& id : picks)
    {
        const auto t = typeOf(id);
        if (t == "point" || t == "circle" || t == "ellipse") points.add(id);
        else if (t == "arc" && type == "symmetric") points.add(id + ":c1");
    }
    const auto ownerOf = [](const juce::String& token) { return token.upToFirstOccurrenceOf(":", false, false); };
    if (type == "midpoint" || type == "pointOn")
    {
        if (points.isEmpty()) { problem = "Pick a point (Shift-click a vertex, or pick a sketch point or circle) and then the " + juce::String(type == "midpoint" ? "line" : "line or curve") + " it relates to."; return false; }
        first = points[0];
        for (const auto& id : picks)
        {
            if (id == ownerOf(first)) continue;
            const auto t = typeOf(id);
            if (type == "midpoint" ? t == "line" : (t == "line" || t == "circle" || t == "arc" || t == "ellipse" || t == "bezier" || t == "spline")) { second = id; break; }
        }
        if (second.isEmpty()) { problem = type == "midpoint" ? "Also pick the line whose midpoint it is (Shift-click it)." : "Also pick the line or curve it lies on (Shift-click it)."; return false; }
        return true;
    }
    if (type == "symmetric")
    {
        if (points.size() < 2) { problem = "Pick two points (Shift-click vertices, or pick sketch points or circle centres), then choose the mirror line below or pick a line."; return false; }
        first = points[0]; second = points[1];
        const int axis = form != nullptr ? form->choice("symAxis") : 0;
        if (axis == 1) third = "axis:x";
        else if (axis == 2) third = "axis:y";
        else
        {
            for (const auto& id : picks) if (typeOf(id) == "line" && id != ownerOf(first) && id != ownerOf(second)) { third = id; break; }
            if (third.isEmpty()) { problem = "Pick the mirror line (Shift-click it), or choose Horizontal axis or Vertical axis."; return false; }
        }
        return true;
    }
    problem = "Unknown constraint: " + type; return false;
}

void CadWorkspacePanel::addGeometricConstraint(const juce::String& type)
{
    juce::String first, second, third, problem, id, e; double value = 0.0;
    if (!constraintTokens(type, first, second, third, value, problem)) { showError(problem); return; }
    if (!service->addSketchConstraint(editingSketchId, type, first, second, value, id, e, third)) { showError(e); return; }
    sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchVertexRef.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    sketchCanvas->setSelectedPoint({}); sketchCanvas->setSelection({}, {});
    task = Task::sketchEdit;
    sketchConstraintId = id;
    refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
    juce::var status; juce::String ignored; service->sketchSolveStatus(editingSketchId, status, ignored);
    setMessage(constraintTitle(type) + " added. " + status["summary"].toString(), 0);
}

void CadWorkspacePanel::selectSketchConstraint(const juce::String& id)
{
    // One thing is selected at a time: choosing a constraint releases the geometry, so Delete removes the constraint and never the geometry.
    sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchVertexRef.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    sketchCanvas->setSelectedPoint({}); sketchCanvas->setSelection({}, {});
    task = Task::sketchEdit;
    sketchConstraintId = id;
    rebuildTaskPanel(true); sketchCanvas->repaint();
    juce::var list; juce::String err;
    if (service->document().sketchConstraintList(editingSketchId, list, err))
        if (auto* items = list["constraints"].getArray())
            for (const auto& c : *items) if (c["id"].toString() == id) { setMessage(c["description"].toString() + (c["state"].toString() == "ok" ? juce::String() : ": " + c["state"].toString()) + ". Delete removes it.", c["state"].toString() == "ok" ? 0 : 1); break; }
}

bool CadWorkspacePanel::deleteSelectedConstraint()
{
    if (sketchConstraintId.isEmpty()) return false;
    juce::String e; const auto id = sketchConstraintId;
    const bool ok = isReferenceDimension(id) ? service->deleteSketchDimension(editingSketchId, id, e) : service->deleteSketchConstraint(editingSketchId, id, e);
    if (!ok) { showError(e); return true; }
    sketchConstraintId.clear();
    refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
    setMessage("Constraint " + id + " deleted. Ctrl+Z restores it.", 0);
    return true;
}

void CadWorkspacePanel::addGeometricConstraintSection()
{
    if (form == nullptr || editingSketchId.isEmpty()) return;
    juce::var list; juce::String err;
    if (!service->document().sketchConstraintList(editingSketchId, list, err)) return;
    const auto status = list["status"]; const auto state = status["state"].toString();
    form->addHeader("Geometric constraints");
    {
        juce::String text = state == "fullyConstrained" ? "Fully constrained." : state == "underConstrained" ? "Under-constrained: " + status["summary"].toString()
                          : state == "redundant" ? "Redundant: " + status["summary"].toString() : "Conflicting: " + status["summary"].toString();
        if (state == "underConstrained")
            if (auto* freeList = status["freeEntities"].getArray())
            {
                juce::StringArray names; for (const auto& v : *freeList) if (names.size() < 4) names.add(friendlyEntity(v.toString()));
                if (!names.isEmpty()) text << " Free: " << names.joinIntoString(", ") << (freeList->size() > names.size() ? ", ..." : "") << ".";
            }
        form->addNote("constraintState", text, 3);
    }
    form->addNumber("relAngle", "Angle value", measuredRelationAngle(), "deg", "Value used by the Angle button; it starts at the angle the picked geometry has now.", 3);
    form->addChoice("symAxis", "Symmetric about", { "Picked line", "Horizontal axis", "Vertical axis" }, 0, "The mirror for the Symmetric button: a line you picked, or the sketch's own horizontal or vertical axis.");
    struct Relation { const char* type; const char* label; const char* tip; };
    static const Relation relations[] = {
        { "parallel", "Parallel", "Pick two lines (click one, Shift-click the other). The second turns parallel to the first." },
        { "perpendicular", "Perpendicular", "Pick two lines. The second turns square to the first." },
        { "collinear", "Collinear", "Pick two lines. The second lies on the first's line." },
        { "tangent", "Tangent", "Pick a line, circle, arc or spline end and another curve (arc/circle pairs, line and circle/arc, spline end and line/circle/arc/spline end). The first stays where it is." },
        { "concentric", "Concentric", "Pick two circles or arcs. The second moves onto the first's centre." },
        { "equalLength", "Equal length", "Pick two lines. The second takes the first's length." },
        { "equalRadius", "Equal radius", "Pick two circles or arcs. The second takes the first's radius." },
        { "midpoint", "Midpoint", "Shift-click a vertex (or pick a point or circle centre), then Shift-click a line. The point moves to the line's midpoint." },
        { "symmetric", "Symmetric", "Pick two points (Shift-click vertices, or pick sketch points or circle centres) and a mirror line, or choose the horizontal or vertical axis below." },
        { "angle", "Angle", "Pick a line (angle to the horizontal), two lines (angle from the first to the second) or an arc (its sweep); set the value above." },
        { "pointOn", "Point on", "Shift-click a vertex (or pick a point or circle centre), then Shift-click a line, circle, arc, ellipse or Bezier. The point moves onto it." } };
    for (const auto& r : relations)
        form->addButton(juce::String("relation_") + r.type, r.label, [this, type = juce::String(r.type)] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), type] { if (safe != nullptr) safe->addGeometricConstraint(type); }); }, r.tip);

    addDimensionSection();
    const auto* items = list["constraints"].getArray();
    if (items == nullptr || items->isEmpty()) { form->addNote({}, "No constraints yet. Pick geometry, then choose a relation.", 2); addParameterSection(); return; }
    form->addHeader("Constraints (" + juce::String(items->size()) + ")");
    const juce::var* selected = nullptr;
    for (const auto& c : *items)
    {
        const auto id = c["id"].toString(), type = c["type"].toString(), cstate = c["state"].toString();
        if (type == "coincident") continue;   // joints are shown by the geometry; they are removed with it
        juce::String label = constraintTitle(type) + ": " + friendlyEntity(c["first"].toString().upToFirstOccurrenceOf(":", false, false));
        if (c["second"].toString().isNotEmpty()) label << " / " << friendlyEntity(c["second"].toString().upToFirstOccurrenceOf(":", false, false));
        const bool active = id == sketchConstraintId; if (active) selected = &c;
        form->addSlot("constraint_" + id, label, cstate == "ok" ? juce::String("OK") : cstate == "redundant" ? juce::String("Redundant") : juce::String("Conflict"),
                      cstate == "conflict" ? juce::Colour(0xffe5605a) : cstate == "redundant" ? juce::Colour(0xffe9ad62) : targetColour, active,
                      [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->selectSketchConstraint(id); }); },
                      c["description"].toString() + ". Click to select; its geometry is highlighted.");
    }
    if (selected == nullptr) { addParameterSection(); return; }
    const auto id = (*selected)["id"].toString(), type = (*selected)["type"].toString(), cstate = (*selected)["state"].toString();
    form->addHeader("Selected constraint");
    juce::String info = (*selected)["description"].toString() + ".";
    for (const auto* key : { "conflicts", "redundant" })
        if (auto* diagnostics = status[key].getArray())
            for (const auto& d : *diagnostics) if (auto* ids = d["constraints"].getArray()) for (const auto& v : *ids) if (v.toString() == id) info << " " << d["message"].toString();
    form->addNote("constraintInfo", info, 5);
    if (djehuti::cad::sketchsolver::isDimensionType(type))
    {
        const bool angle = type == "angle"; const double value = (double) (*selected)["value"]; const auto expression = (*selected)["expression"].toString();
        const auto plain = juce::String(value, 4).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + (angle ? " deg" : " mm");
        form->addText("constraintEdit", angle ? "Angle or formula" : "Value or formula", expression.isNotEmpty() ? expression : plain,
                      "A number with a unit (12 mm, 1.5 in, 45 deg) or a formula over the named parameters (wallThickness * 2, sin(30 deg) * armLength). A bare number uses the display unit.");
        form->addButton("constraintApply", "Apply value", [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id]
        {
            if (safe == nullptr || safe->form == nullptr) return;
            juce::String e;
            if (!safe->service->setDimensionExpression(safe->editingSketchId, id, safe->form->text("constraintEdit"), e)) { safe->showError(e); return; }
            safe->refreshFromDocument(true); safe->rebuildTaskPanel(true); safe->sketchCanvas->repaint(); safe->setMessage("Dimension changed.", 0);
        }); }, "Change the dimension's value or formula (one undo step). A value the other constraints cannot satisfy is refused and nothing changes.");
        form->addButton("dimensionMode", "Make reference (measure only)", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->toggleSelectedDimensionMode(); }); },
                        "Turn this driving dimension into a reference dimension: it keeps measuring but no longer controls the geometry, which stays where it is.");
    }
    form->addButton("constraintDelete", "Delete constraint", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->deleteSelectedConstraint(); }); }, "Remove this constraint (Delete key); Ctrl+Z restores it.");
    addParameterSection();
}

// ---- Order 4: dimensions and parameters --------------------------------------------------------------------------------------------------------------
namespace
{
juce::String dimensionTitle(const juce::String& type)
{
    if (type == "hdistance") return "Horizontal distance";
    if (type == "vdistance") return "Vertical distance";
    if (type == "pdistance") return "Aligned distance";
    if (type == "linedistance") return "Distance to line";
    if (type == "length" || type == "distance") return "Length";
    return type.substring(0, 1).toUpperCase() + type.substring(1);
}
}

bool CadWorkspacePanel::isReferenceDimension(const juce::String& id) const
{
    juce::var list; juce::String err;
    if (!service->document().sketchDimensionList(editingSketchId, list, err)) return false;
    if (auto* items = list["dimensions"].getArray()) for (const auto& d : *items) if (d["id"].toString() == id) return d["mode"].toString() == "reference";
    return false;
}

// Reads the picked geometry as the dimension it implies (or the one chosen in the panel), or says what to pick.
bool CadWorkspacePanel::dimensionTokens(juce::String& type, juce::String& first, juce::String& second, juce::String& problem) const
{
    const auto* sketch = service->document().findSketch(editingSketchId);
    if (sketch == nullptr) { problem = "No sketch is open."; return false; }
    const auto typeOf = [&](const juce::String& id) { for (const auto& e : sketch->entities) if (e.id == id) return e.type; return juce::String(); };
    const auto ownerOf = [](const juce::String& token) { return token.upToFirstOccurrenceOf(":", false, false); };
    juce::StringArray points, lines, curves, arcs;
    for (const auto& ref : sketchVertexRefs) points.add(ref);
    for (const auto& id : sketchPicks)
    {
        const auto t = typeOf(id);
        if (t == "line") lines.add(id); else if (t == "circle" || t == "arc") curves.add(id);
        if (t == "arc") arcs.add(id + ":c1");
        if (t == "point" || t == "circle" || t == "ellipse") points.add(id);
    }
    static const char* const kinds[] = { "", "length", "radius", "diameter", "angle", "hdistance", "vdistance", "pdistance", "linedistance" };
    type = kinds[juce::jlimit(0, 8, form != nullptr ? juce::jmax(0, form->choice("dimType")) : 0)];
    const auto lineApart = [&]() -> juce::String { for (const auto& l : lines) { bool owns = false; for (const auto& p : points) if (ownerOf(p) == l) owns = true; if (!owns) return l; } return {}; };
    if (type.isEmpty())
    {
        if (points.size() >= 2) type = "pdistance";
        else if (points.size() == 1 && lineApart().isNotEmpty()) type = "linedistance";
        else if (lines.size() >= 2) type = "angle";
        else if (lines.size() == 1) type = "length";
        else if (!curves.isEmpty()) type = "radius";
        else { problem = "Pick what to dimension: a line (length), a circle or arc (radius), two lines (angle), two points (Shift-click vertices) or a point and a line."; return false; }
    }
    first = second = {};
    if (type == "length") { if (lines.isEmpty()) { problem = "Pick a line to dimension its length."; return false; } first = lines[0]; return true; }
    if (type == "radius" || type == "diameter") { if (curves.isEmpty()) { problem = "Pick a circle or an arc."; return false; } first = curves[0]; return true; }
    if (type == "angle")
    {
        if (lines.size() >= 2) { first = lines[0]; second = lines[1]; return true; }
        if (lines.size() == 1) { first = lines[0]; return true; }
        for (const auto& id : curves) if (typeOf(id) == "arc") { first = id; return true; }
        problem = "Pick a line (angle to the horizontal), two lines or an arc (its sweep)."; return false;
    }
    if (type == "linedistance")
    {
        const auto line = lineApart();
        if (points.isEmpty() || line.isEmpty()) { problem = "Pick a point (Shift-click a vertex, or pick a point or circle) and a line that does not own it."; return false; }
        first = points[0]; second = line; return true;
    }
    for (const auto& a : arcs) if (points.size() < 2) points.add(a);
    if (points.size() < 2) { problem = "Pick two points: Shift-click two vertices, or pick points, circles or arcs (their centres)."; return false; }
    first = points[0]; second = points[1]; return true;
}

void CadWorkspacePanel::placeDimension(bool reference)
{
    juce::String type, first, second, problem, id, e;
    if (!dimensionTokens(type, first, second, problem)) { showError(problem); return; }
    const auto text = form != nullptr ? form->text("dimExpr") : juce::String();
    if (!service->addSketchDimension(editingSketchId, type, first, second, reference ? juce::String() : text, reference, id, e)) { showError(e); return; }
    sketchSelection.clear(); sketchPicks.clear(); sketchVertexRefs.clear(); sketchVertexRef.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    sketchCanvas->setSelectedPoint({}); sketchCanvas->setSelection({}, {});
    task = Task::sketchEdit; sketchConstraintId = id;
    refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
    juce::var status; juce::String ignored; service->sketchSolveStatus(editingSketchId, status, ignored);
    setMessage(dimensionTitle(type) + (reference ? " reference dimension added (it only measures). " : " dimension added. ") + status["summary"].toString(), 0);
}

void CadWorkspacePanel::toggleSelectedDimensionMode()
{
    if (sketchConstraintId.isEmpty()) return;
    const bool makeDriving = isReferenceDimension(sketchConstraintId); juce::String e;
    if (!service->setDimensionMode(editingSketchId, sketchConstraintId, makeDriving, e)) { showError(e); return; }
    refreshFromDocument(true); rebuildTaskPanel(false); sketchCanvas->repaint();
    setMessage(makeDriving ? "The dimension now drives the geometry." : "The dimension now only measures; the geometry stayed where it was.", 0);
}

void CadWorkspacePanel::setDimensionLabelFromCanvas(const juce::String& id, double u, double v)
{
    juce::String e;
    if (!service->setDimensionLabel(editingSketchId, id, u, v, e)) { showError(e); return; }
    refreshFromDocument(true); sketchCanvas->repaint();
}

void CadWorkspacePanel::addDimensionSection()
{
    if (form == nullptr || editingSketchId.isEmpty()) return;
    juce::var list; juce::String err;
    if (!service->document().sketchDimensionList(editingSketchId, list, err)) return;
    form->addHeader("Dimensions");
    form->addChoice("dimType", "Dimension", { "Auto (from selection)", "Length", "Radius", "Diameter", "Angle", "Horizontal distance", "Vertical distance", "Aligned distance", "Distance to line" }, 0,
                    "Auto picks the dimension from what is selected: a line gives its length, a circle or arc its radius, two lines an angle, two vertices a distance, a vertex and a line a perpendicular distance.");
    form->addText("dimExpr", "Value or formula", "", "Leave empty to dimension the current size. A number with a unit (12 mm, 1.5 in, 45 deg) or a formula over the named parameters (wallThickness * 2, holeDiameter / 2).");
    {
        juce::String type, a, b, problem;
        const bool ok = dimensionTokens(type, a, b, problem);
        form->addNote("dimensionHint", ok ? "Ready: " + dimensionTitle(type) + (b.isNotEmpty() ? " between " + friendlyEntity(a.upToFirstOccurrenceOf(":", false, false)) + " and " + friendlyEntity(b.upToFirstOccurrenceOf(":", false, false)) : " of " + friendlyEntity(a.upToFirstOccurrenceOf(":", false, false))) + "."
                                         : problem, 3);
    }
    form->addButton("dimPlace", "Dimension (driving)", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->placeDimension(false); }); },
                    "Add a driving dimension for the selected geometry. It takes part in the solve; type another value or a formula later to change it.");
    form->addButton("dimReference", "Reference dimension (measure only)", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->placeDimension(true); }); },
                    "Add a dimension that only measures the selected geometry. It follows the geometry, is shown in parentheses and never moves anything.");
    const auto* items = list["dimensions"].getArray(); if (items == nullptr) return;
    int references = 0; for (const auto& d : *items) if (d["mode"].toString() == "reference") ++references;
    if (references > 0) form->addHeader("Reference dimensions (" + juce::String(references) + ")");
    for (const auto& d : *items)
    {
        if (d["mode"].toString() != "reference") continue;
        const auto id = d["id"].toString(); const bool active = id == sketchConstraintId;
        juce::String label = dimensionTitle(d["type"].toString()) + ": " + friendlyEntity(d["first"].toString().upToFirstOccurrenceOf(":", false, false));
        if (d["second"].toString().isNotEmpty()) label << " / " << friendlyEntity(d["second"].toString().upToFirstOccurrenceOf(":", false, false));
        form->addSlot("dimension_" + id, label, d["text"].toString(), d["state"].toString() == "ok" ? juce::Colour(0xff9aa7ad) : juce::Colour(0xffe5605a), active,
                      [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) safe->selectSketchConstraint(id); }); },
                      "A reference dimension: it measures the geometry and never changes it. Click to select.");
        if (active)
        {
            form->addNote("dimensionInfo", "Reference dimension " + id + ": " + d["text"].toString() + ". It measures only; make it driving to control the geometry with it.", 3);
            form->addButton("dimensionMode", "Make driving", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->toggleSelectedDimensionMode(); }); },
                            "Let this dimension control the geometry at its current value. Refused when the sketch is already fully constrained there.");
            form->addButton("dimensionDelete", "Delete dimension", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->deleteSelectedConstraint(); }); }, "Remove this reference dimension (Delete key); Ctrl+Z restores it.");
        }
    }
}

void CadWorkspacePanel::selectParameter(const juce::String& name)
{
    selectedParameter = name; rebuildTaskPanel(false);
}

void CadWorkspacePanel::applyDisplaySettings()
{
    if (form == nullptr) return;
    djehuti::cad::CadDisplaySettings settings = service->displaySettings(); juce::String e;
    static const char* const lengthUnits[] = { "mm", "cm", "m", "in", "ft" };
    settings.lengthUnit = lengthUnits[juce::jlimit(0, 4, juce::jmax(0, form->choice("dispLength")))];
    settings.angleUnit = form->choice("dispAngle") == 1 ? "rad" : "deg";
    if (!form->numberValid("dispLenDec") || !form->numberValid("dispAngDec")) { showError("The number of decimals must be a whole number from 0 to 9."); return; }
    settings.lengthDecimals = (int) form->number("dispLenDec"); settings.angleDecimals = (int) form->number("dispAngDec");
    if (!service->setDisplaySettings(settings, e)) { showError(e); return; }
    refreshFromDocument(true); rebuildTaskPanel(false); if (sketchCanvas != nullptr) sketchCanvas->repaint();
    setMessage("Display units changed. The geometry and every formula keep their meaning.", 0);
}

void CadWorkspacePanel::parameterAction(const juce::String& action)
{
    if (form == nullptr) return;
    const auto name = form->text("paramName"), expression = form->text("paramExpr"), description = form->text("paramDesc");
    juce::String e;
    const auto finished = [&](const juce::String& message)
    {
        refreshFromDocument(true); rebuildTaskPanel(false); if (sketchCanvas != nullptr) sketchCanvas->repaint(); setMessage(message, 0);
    };
    if (action == "check")
    {
        const auto result = service->evaluateExpression(expression);
        form->setCaption("paramResult", (bool) result["ok"] ? "= " + result["text"].toString() + " (" + result["kind"].toString() + ")" : result["error"].toString());
        return;
    }
    if (action == "add") { if (!service->addParameter(name, expression, description, e)) { showError(e); return; } selectedParameter = name; finished("Parameter " + name + " added."); return; }
    if (action == "clear") { selectedParameter.clear(); rebuildTaskPanel(false); return; }
    if (selectedParameter.isEmpty()) { showError("Select a parameter in the list first."); return; }
    if (action == "delete")
    {
        const auto old = selectedParameter;
        if (!service->deleteParameter(old, e)) { showError(e); return; }
        selectedParameter.clear(); finished("Parameter " + old + " deleted. Ctrl+Z restores it."); return;
    }
    if (action == "update")
    {
        bool renamed = false;
        if (name != selectedParameter)
        {
            if (!service->renameParameter(selectedParameter, name, e)) { showError(e); return; }
            renamed = true;
        }
        if (!service->setParameter(name, expression, description, e))
        {
            if (renamed) { juce::String ignored; service->undo(ignored); }   // the rename and the edit are one change: neither stays
            showError(e); return;
        }
        selectedParameter = name; finished("Parameter " + name + " updated; everything that uses it was recalculated."); return;
    }
}

// Feature parameters (Order 5): each parameterizable property of the selected feature shows its formula (or its current value), the evaluated result and
// accepts a number, a formula or a named parameter. Only fields that were edited are applied.
void CadWorkspacePanel::addFeatureExpressionSection(const juce::String& featureId)
{
    juce::String err; const auto list = service->featurePropertyList(featureId, err);
    const auto* props = list.getArray(); if (form == nullptr || props == nullptr || props->isEmpty()) return;
    featureExpressionInitial.clear();
    form->addHeader("Parameters");
    form->addNote({}, "Type a number, a formula such as plateThickness / 2, or a parameter name. Units: mm cm m in ft deg rad. Clear a field to turn it back into a plain number.", 2);
    for (const auto& p : *props)
    {
        const auto key = "fx_" + p["property"].toString(); const auto expression = p["expression"].toString();
        const auto shown = expression.isNotEmpty() ? expression : p["text"].toString();
        featureExpressionInitial[key] = shown;
        form->addText(key, p["label"].toString() + (expression.isNotEmpty() ? "  = " + p["text"].toString() + "  (fx)" : juce::String()), shown, "A number, or a formula using named parameters; counts must come out whole.");
    }
    form->addButton("fxApply", "Apply parameters", [this, featureId] { applyFeatureExpressionFields(featureId); }, "Apply the edited fields; the feature and everything that depends on it is rebuilt. An invalid formula changes nothing.");
}

void CadWorkspacePanel::applyFeatureExpressionFields(const juce::String& featureId)
{
    if (form == nullptr) return;
    juce::String err; const auto list = service->featurePropertyList(featureId, err); const auto* props = list.getArray(); if (props == nullptr) { showError(err); return; }
    std::vector<std::pair<juce::String, juce::String>> edits; std::vector<juce::String> labels;
    for (const auto& p : *props)
    {
        const auto key = "fx_" + p["property"].toString(); const auto text = form->text(key).trim();
        const auto before = featureExpressionInitial.find(key);
        if (before == featureExpressionInitial.end() || text == before->second) continue;
        const bool numericShown = p["expression"].toString().isEmpty();
        // a field that was showing the plain value and is cleared simply stays a number
        if (text.isEmpty() && numericShown) continue;
        edits.push_back({ p["property"].toString(), text }); labels.push_back(p["label"].toString());
    }
    const int applied = (int) edits.size();
    // One transaction for every edited field: one undo step, and any invalid field rejects the whole apply.
    if (applied > 0 && !service->setFeatureExpressions(featureId, edits, err)) { showError(err + " Nothing was changed."); refreshFromDocument(true); rebuildTaskPanel(false); return; }
    refreshFromDocument(true); rebuildTaskPanel(false);
    setMessage(applied == 0 ? juce::String("No parameter fields were changed.") : "Applied " + juce::String(applied) + " parameter field(s); dependent geometry was rebuilt.", 0);
}

void CadWorkspacePanel::addParameterSection()
{
    if (form == nullptr) return;
    const auto report = service->parameterReport();
    const auto* items = report["parameters"].getArray();
    form->addHeader("Parameters (" + juce::String(items != nullptr ? items->size() : 0) + ")");
    const auto& display = service->displaySettings();
    form->addChoice("dispLength", "Display length in", { "mm", "cm", "m", "in", "ft" }, juce::StringArray { "mm", "cm", "m", "in", "ft" }.indexOf(display.lengthUnit),
                    "How lengths are shown. The stored geometry is always millimetres; changing this changes no dimension.");
    form->addChoice("dispAngle", "Display angles in", { "deg", "rad" }, display.angleUnit == "rad" ? 1 : 0, "How angles are shown.");
    form->addText("dispLenDec", "Length decimals", juce::String(display.lengthDecimals), "Displayed precision only; values are stored in full precision.");
    form->addText("dispAngDec", "Angle decimals", juce::String(display.angleDecimals), "Displayed precision only.");
    form->addButton("dispApply", "Apply display settings", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->applyDisplaySettings(); }); }, "Change how quantities are displayed (one undo step).");
    juce::var selected;
    if (items != nullptr)
        for (const auto& p : *items)
        {
            const auto name = p["name"].toString(); const bool active = name == selectedParameter; if (active) selected = p;
            form->addSlot("param_" + name, name, (bool) p["ok"] ? p["text"].toString() : juce::String("Error"), (bool) p["ok"] ? targetColour : juce::Colour(0xffe5605a), active,
                          [this, name] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), name] { if (safe != nullptr) safe->selectParameter(name); }); },
                          p["expression"].toString() + (p["description"].toString().isNotEmpty() ? "  -  " + p["description"].toString() : juce::String()) + ". Click to edit.");
        }
    form->addText("paramName", "Name", selected.isObject() ? selected["name"].toString() : juce::String(), "Letters, digits and underscores, starting with a letter: wallThickness.");
    form->addText("paramExpr", "Value or formula", selected.isObject() ? selected["expression"].toString() : juce::String(), "3 mm, 45 deg, or a formula such as wallThickness * 2 or sin(30 deg) * armLength. Functions: sin cos tan asin acos atan atan2 sqrt abs min max round floor ceil pow exp ln log10 hypot; constants pi, e.");
    form->addText("paramDesc", "Description", selected.isObject() ? selected["description"].toString() : juce::String(), "What the parameter is for (optional).");
    juce::String note = "Type a name and a value such as 3 mm, or a formula such as wallThickness * 2, then Add parameter.";
    if (selected.isObject())
    {
        note = (bool) selected["ok"] ? "= " + selected["text"].toString() + " (" + selected["kind"].toString() + ")" : "Error: " + selected["error"].toString();
        juce::StringArray users; if (auto* u = selected["usedBy"].getArray()) for (const auto& v : *u) users.add(v.toString());
        note << (users.isEmpty() ? juce::String(". Nothing uses it yet.") : ". Used by " + users.joinIntoString(", ") + ".");
    }
    form->addNote("paramResult", note, 4);
    form->addButton("paramAdd", "Add parameter", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->parameterAction("add"); }); }, "Create a named parameter from the fields above (one undo step).");
    form->addButton("paramCheck", "Check expression", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->parameterAction("check"); }); }, "Evaluate the expression without storing it, and show its value or what is wrong.");
    if (selected.isObject())
    {
        form->addButton("paramUpdate", "Update selected (rename / edit)", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->parameterAction("update"); }); }, "Apply the name, formula and description to the selected parameter. Renaming rewrites every formula that uses it; every dependent dimension, sketch and solid is recalculated, or nothing changes.");
        form->addButton("paramDelete", "Delete selected", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->parameterAction("delete"); }); }, "Remove the selected parameter. Refused while a formula or dimension still uses it.");
        form->addButton("paramClear", "Clear selection", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->parameterAction("clear"); }); }, "Deselect the parameter to enter a new one.");
    }
}

void CadWorkspacePanel::sketchGeometryAdded(const juce::String& what,const juce::String& entityOrGroup)
{
    refreshFromDocument(true);
    if(const auto* sketch=service->document().findSketch(editingSketchId))
        for(const auto& e:sketch->entities)if(e.id==entityOrGroup||e.groupId==entityOrGroup){selectSketchEntity(e.id,false);break;}
    setMessage(what.substring(0, 1).toUpperCase() + what.substring(1) + " added. The " + what + " tool stays active; press Esc or Select to stop.", 0);
}

void CadWorkspacePanel::updateToolbar()
{
    const bool sketching = editingSketchId.isNotEmpty();
    const bool shown = !presentationMode;
    modelSelectionPalette->setAvailable(!sketching && shown);
    modelSelectionPalette->refresh([this](const auto& c){return uiCommandEnabled(c);},[this](const auto& c){return uiToolActive(c);});
    selectionPalette->setAvailable(sketching && shown);
    selectionPalette->refresh([this](const auto& c){return uiCommandEnabled(c);},[this](const auto& c){return uiToolActive(c);});
    sketchPalette->setAvailable(sketching && shown);
    sketchPalette->refresh([this](const auto& c){return uiCommandEnabled(c);},[this](const auto& c){return uiToolActive(c);});
    if (modifyPalette)
    {
        modifyPalette->setAvailable(!sketching && shown);
        modifyPalette->refresh([this](const auto& c){return uiCommandEnabled(c);},[this](const auto& c){return uiToolActive(c);});
    }
    for (auto* b : { &sketchButton, &boxButton, &cylinderButton, &extrudeButton, &revolveButton, &latheButton, &cutButton, &filletButton, &chamferButton, &holeButton, &subtractButton, &unionButton, &intersectButton, &fitButton, &resetViewButton, &viewsButton, &instanceButton, &jointButton, &couplingButton, &linkButton, &ikButton, &bodyModeButton, &faceModeButton, &edgeModeButton }) b->setVisible(!sketching);
    {
        const auto mode = selection != nullptr ? selection->mode() : djehuti::cad::CadSelection::Mode::body;
        bodyModeButton.setToggleState(mode == djehuti::cad::CadSelection::Mode::body, juce::dontSendNotification);
        faceModeButton.setToggleState(mode == djehuti::cad::CadSelection::Mode::face, juce::dontSendNotification);
        edgeModeButton.setToggleState(mode == djehuti::cad::CadSelection::Mode::edge, juce::dontSendNotification);
    }
    couplingButton.setToggleState(task == Task::newCoupling, juce::dontSendNotification);
    instanceButton.setToggleState(task == Task::newInstance, juce::dontSendNotification); jointButton.setToggleState(task == Task::newJoint, juce::dontSendNotification); linkButton.setToggleState(task == Task::link, juce::dontSendNotification); ikButton.setToggleState(task == Task::ik, juce::dontSendNotification);
    for (auto* b : { &selectToolButton, &lineButton, &rectangleButton, &circleButton, &curveButton, &constrainButton, &fitSketchButton, &finishSketchButton }) b->setVisible(sketching);
    undoButton.setVisible(true); redoButton.setVisible(true);
    const auto tool = sketchCanvas->tool();
    selectToolButton.setToggleState(tool == "select", juce::dontSendNotification); lineButton.setToggleState(tool == "line", juce::dontSendNotification);
    rectangleButton.setToggleState(tool == "rectangle", juce::dontSendNotification); circleButton.setToggleState(tool == "circle", juce::dontSendNotification); curveButton.setToggleState(tool == "curve", juce::dontSendNotification);
    subtractButton.setToggleState(task == Task::boolean && booleanKind == "subtract", juce::dontSendNotification);
    unionButton.setToggleState(task == Task::boolean && booleanKind == "union", juce::dontSendNotification);
    intersectButton.setToggleState(task == Task::boolean && booleanKind == "intersect", juce::dontSendNotification);
    extrudeButton.setToggleState(task == Task::extrude, juce::dontSendNotification); cutButton.setToggleState(task == Task::cut, juce::dontSendNotification);
    revolveButton.setToggleState(task == Task::revolve, juce::dontSendNotification);
    filletButton.setToggleState(task == Task::fillet, juce::dontSendNotification);
    sketchButton.setToggleState(task == Task::createSketch, juce::dontSendNotification);
    boxButton.setToggleState(task == Task::newBox, juce::dontSendNotification); cylinderButton.setToggleState(task == Task::newCylinder, juce::dontSendNotification);
    if (const auto* sketch = service->document().findSketch(editingSketchId)) modeLabel.setText("Sketch  |  " + featureName(editingSketchId) + "  |  " + (sketch->onFace() ? "on " + supportText(*sketch) : sketch->plane + " plane"), juce::dontSendNotification);
    else modeLabel.setText("Model", juce::dontSendNotification);
    modeLabel.setColour(juce::Label::textColourId, sketching ? juce::Colour(0xff8fe3d6) : textColour);
    for (auto* b : { &sketchButton,&boxButton,&cylinderButton,&extrudeButton, &revolveButton,&latheButton,&cutButton,&filletButton,&chamferButton,&holeButton,&subtractButton,&unionButton,&intersectButton,&undoButton,&redoButton,&fitButton,&resetViewButton,&viewsButton,&selectToolButton,&lineButton,&rectangleButton,&circleButton,&curveButton,&constrainButton,&fitSketchButton,&instanceButton,&jointButton,&couplingButton,&linkButton,&ikButton,&bodyModeButton,&faceModeButton,&edgeModeButton }) b->setVisible(false);
    updateFloatingTools();resized(); repaint();
}

void CadWorkspacePanel::updateHighlights()
{
    {
        // Appearance colours of bodies, shared by their instances. Highlights below still take precedence.
        std::vector<std::pair<juce::String, juce::Colour>> bases;
        const auto& document = service->document();
        for (const auto& [featureId, argb] : document.manufacturingData().appearance)
        {
            bases.push_back({ featureId, juce::Colour(argb) });
            for (const auto& instance : document.mechanicsData().instances) if (instance.featureId == featureId) bases.push_back({ instance.id, juce::Colour(argb) });
        }
        modelView.setBaseColours(std::move(bases));
    }
    std::vector<std::pair<juce::String, juce::Colour>> highlights;
    const bool command = isCommandTask();
    // While a face or edge is picked, the body is not highlighted, so the picked subshape stands out.
    const bool subshapePicked = selection != nullptr && selection->selected().valid() && (selection->selected().face >= 0 || selection->selected().edge >= 0);
    if (!command && !subshapePicked && selectedId.isNotEmpty()) highlights.push_back({ selectedId, selectedColour });
    if (!command && isJoint(selectedId)) if (const auto* joint = service->document().mechanicsData().findJoint(selectedId)) { if (joint->parentInstance.isNotEmpty()) highlights.push_back({ joint->parentInstance, targetColour }); highlights.push_back({ joint->childInstance, toolColour }); }
    if (command && targetId.isNotEmpty()) highlights.push_back({ targetId, targetColour });
    if (interferenceActive && !interferenceStale)
        for (const auto& pair : interferenceReport.interferences) { highlights.push_back({ pair.firstId, interferenceColour }); highlights.push_back({ pair.secondId, interferenceColour }); }
    if (command && toolId.isNotEmpty()) highlights.push_back({ toolId, toolColour });
    if (command && instanceBodyId.isNotEmpty()) highlights.push_back({ instanceBodyId, selectedColour });
    if (command && jointParentId.isNotEmpty()) highlights.push_back({ jointParentId, targetColour });
    if (command && jointChildId.isNotEmpty()) highlights.push_back({ jointChildId, toolColour });
    modelView.setHighlights(std::move(highlights));
    tree.repaint();
}

juce::Colour CadWorkspacePanel::colourFor(const juce::String& id) const
{
    if (isCommandTask()) { if (id == targetId || id == jointParentId) return targetColour; if (id == toolId || id == jointChildId) return toolColour; if (id == profileId || id == instanceBodyId) return selectedColour; return {}; }
    return id == selectedId ? selectedColour : juce::Colour();
}

void CadWorkspacePanel::showExportDialog()
{
    showCadExportDialog(service, isSolid(selectedId) || isInstance(selectedId) ? juce::StringArray { selectedId } : juce::StringArray());
}

void CadWorkspacePanel::showFeatureMenu(const juce::String& id)
{
    if(isReference(id)){showReferenceMenu(id);return;}
    if(editingSketchId.isNotEmpty()&&id!=editingSketchId)
    {
        featureClicked(id);
        sketchReferenceMenu(id).showMenuAsync(juce::PopupMenu::Options(),[safe=juce::Component::SafePointer<CadWorkspacePanel>(this),sketch=editingSketchId,id](int result)
        {if(safe!=nullptr)safe->runSketchReferenceMenu(sketch,id,result);});
        return;
    }
    const auto* f = service->document().find(id);
    if (f == nullptr)
    {
        if (!isInstance(id)) return;
        juce::PopupMenu instanceMenu;
        instanceMenu.addItem(1, "Export...");
        instanceMenu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id](int result)
        {
            if (safe != nullptr && result == 1) showCadExportDialog(safe->service, { id });
        });
        return;
    }
    juce::PopupMenu menu;
    if (f->type == "sketch") { menu.addItem(1, "Edit Sketch"); menu.addItem(2, "Extrude..."); menu.addItem(12, "Revolve..."); menu.addItem(3, "Cut Sketch..."); }
    if (isSolid(id))
    {
        menu.addItem(4, "Subtract from this body...");
        menu.addItem(10, "Fillet...");
        if (task == Task::boolean) { menu.addItem(5, "Use as Target"); menu.addItem(6, "Use as Tool"); }
        if (task == Task::fillet) { menu.addItem(11, "Use as Fillet Target"); }
    }
    menu.addItem(7, f->visible ? "Hide" : "Show");
    if (isSolid(id)) menu.addItem(13, "Colour...");
    if (isSolid(id) && f->visible) menu.addItem(9, "Export...");
    if (isSolid(id)) menu.addItem(14, "Drawing (SVG)...");
    menu.addSeparator(); menu.addItem(8, "Delete");
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id](int result)
    {
        if (safe == nullptr || result == 0) return;
        switch (result)
        {
            case 1: safe->selectFeature(id); safe->enterSketch(id); break;
            case 2: safe->selectFeature(id); safe->startTask(Task::extrude); break;
            case 3: safe->selectFeature(id); safe->startTask(Task::cut); break;
            case 4: safe->selectFeature(id); safe->startTask(Task::boolean, "subtract"); break;
            case 5: safe->activeRole = 0; safe->assignRole(id); break;
            case 6: safe->activeRole = 1; safe->assignRole(id); break;
            case 7: safe->toggleVisibility(id); break;
            case 8: safe->deleteFeature(id); break;
            case 9: showCadExportDialog(safe->service, { id }); break;
            case 14:
            {
                auto chooser = std::make_shared<juce::FileChooser>("Save a 1:1 drawing (front, top, right)", juce::File(), "*.svg");
                chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                    [safe, id, chooser](const juce::FileChooser& fc)
                    {
                        if (safe == nullptr || fc.getResult() == juce::File()) return;
                        juce::String error;
                        const auto file = fc.getResult().withFileExtension("svg");
                        if (djehuti::cad::writePartDrawing(*safe->service, id, file, error)) safe->setMessage("Drawing saved: " + file.getFileName(), 0);
                        else safe->setMessage("Drawing failed: " + error, 2);
                    });
                break;
            }
            case 13: showCadColourDialog(safe->service, id, [safe] { if (safe != nullptr) safe->updateHighlights(); }); break;
            case 12: safe->selectFeature(id); safe->startTask(Task::revolve); break;
            case 10: safe->selectFeature(id); safe->startTask(Task::fillet); break;
            case 11: safe->targetId = id; safe->filletEdges.clear(); safe->updateHighlights(); safe->rebuildTaskPanel(true); break;
            default: break;
        }
    });
}

//==============================================================================
// Motion workflow: assembly instances, joints, preview and the DEWB motion link.
bool CadWorkspacePanel::jointReferenceFrame(const juce::String& jointId, gp_Trsf& world) const
{
    const auto& model = service->document().mechanicsData();
    const auto* joint = model.findJoint(jointId);
    if (joint == nullptr) return false;
    const auto* parentInstance = model.findInstance(joint->parentInstance);
    const auto parent = parentInstance == nullptr ? gp_Trsf() : parentInstance->placement.toTrsf();
    world = parent.Multiplied(joint->parentToJoint.toTrsf());
    return true;
}

void CadWorkspacePanel::addMotionPanels(juce::String& title, juce::String& instruction, juce::String& accept, bool& showAccept, bool& showCancel)
{
    using namespace djehuti;
    const auto& document = service->document();
    const auto& model = document.mechanicsData();
    const auto async = [this](std::function<void(CadWorkspacePanel&)> fn) { return [this, fn] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), fn] { if (safe != nullptr) fn(*safe); }); }; };
    const bool simulationOwns = motionRuntime != nullptr && motionRuntime->driver() == cad::CadMotionRuntime::Driver::simulation;

    if (task == Task::instance)
    {
        const auto* instance = model.findInstance(selectedId);
        title = instance->name; instruction = "An assembly instance of " + featureName(instance->featureId) + ". It moves as one rigid body.";
        form->addHeader("Instance");
        form->addText("name", "Name", instance->name, "Display name; renaming keeps every connection.");
        form->addNote({}, "Body: " + featureName(instance->featureId) + "  |  id " + instance->id, 1);
        form->addToggle("grounded", "Grounded (fixed to the world)", instance->grounded, "A grounded instance stays at its placement; the mechanism is solved relative to it and the world.");
        form->addHeader("Reference placement (world)");
        if (!instance->grounded && model.instanceHasJoints(selectedId)) form->addNote({}, "Positioned by its joints. Ground it, or edit the joint frames, to move it.", 2);
        else
        {
            double rx = 0.0, ry = 0.0, rz = 0.0;
            cad::mech::eulerDegreesFromFrame(instance->placement, rx, ry, rz);
            form->addNumber("x", "Origin X", instance->placement.x, "mm", "Instance frame origin in world millimetres.");
            form->addNumber("y", "Origin Y", instance->placement.y, "mm", "Instance frame origin in world millimetres.");
            form->addNumber("z", "Origin Z", instance->placement.z, "mm", "Instance frame origin in world millimetres.");
            form->addNumber("rx", "Rotate X", rx, "deg", "Orientation: rotation about world X, applied first (extrinsic X, Y, Z).");
            form->addNumber("ry", "Rotate Y", ry, "deg", "Orientation: rotation about world Y, applied second.");
            form->addNumber("rz", "Rotate Z", rz, "deg", "Orientation: rotation about world Z, applied last.");
        }
        addMechanismStatus();
        form->addHeader("Actions");
        const auto id = selectedId;
        form->addButton("addJoint", "Add joint for this instance...", async([id](CadWorkspacePanel& p) { p.selectedId = id; p.startTask(Task::newJoint); }), "Create a joint with this instance as the child.");
        form->addButton("delete", "Delete instance", async([id](CadWorkspacePanel& p) { juce::String e; if (!p.service->removeInstance(id, e)) p.showError(e); else { p.refreshFromDocument(true); p.selectFeature({}); p.setMessage("Instance deleted. Undo restores it.", 0); } }), "Delete this instance (its body stays).");
        accept = "Apply"; showCancel = true;
        return;
    }

    if (task == Task::joint)
    {
        const auto* joint = model.findJoint(selectedId);
        title = joint->name; instruction = "Edit the relationship, preview its motion, or map a DEWB signal to it.";
        gp_Trsf frame; jointReferenceFrame(selectedId, frame);
        const auto origin = frame.TranslationPart(); const auto axis = gp_Dir(0, 0, 1).Transformed(frame);
        form->addHeader("Relationship");
        form->addText("name", "Name", joint->name, "Display name; renaming keeps identity and the binding.");
        form->addChoice("type", "Type", { "fixed", "revolute", "prismatic" }, joint->type == "fixed" ? 0 : joint->type == "revolute" ? 1 : 2, "Fixed, revolute (angle about +Z) or prismatic (travel along +Z).");
        form->addNote({}, "Parent: " + (joint->parentInstance.isEmpty() ? juce::String("World") : featureName(joint->parentInstance)) + "\nChild: " + featureName(joint->childInstance), 2);
        form->addHeader("Joint frame at reference (world)");
        form->addNumber("ox", "Origin X", origin.X(), "mm", "Joint origin in world millimetres at the reference pose.");
        form->addNumber("oy", "Origin Y", origin.Y(), "mm", "Joint origin in world millimetres at the reference pose.");
        form->addNumber("oz", "Origin Z", origin.Z(), "mm", "Joint origin in world millimetres at the reference pose.");
        form->addNumber("ax", "Axis X", axis.X(), "", "Direction of the joint +Z (motion) axis in world coordinates.");
        form->addNumber("ay", "Axis Y", axis.Y(), "", "Direction of the joint +Z (motion) axis in world coordinates.");
        form->addNumber("az", "Axis Z", axis.Z(), "", "Direction of the joint +Z (motion) axis in world coordinates.");
        if (joint->type != "fixed")
        {
            const auto unit = uiUnit(joint->type);
            form->addHeader("Coordinate (" + cad::mech::coordinateQuantity(joint->type) + ")");
            form->addNumber("reference", "Reference", toUi(joint->type, joint->reference), unit, "Coordinate at which the authored placement holds.");
            form->addToggle("limits", "Engineering limits", joint->hasLimits, "Report coordinates outside these limits (values are never clamped).");
            form->addNumber("lower", "Lower", toUi(joint->type, joint->lower), unit, "Lower engineering limit.");
            form->addNumber("upper", "Upper", toUi(joint->type, joint->upper), unit, "Upper engineering limit.");
            form->addToggle("hardBounds", "Enforce limits as hard bounds", joint->enforceLimits, "When on, the solver refuses poses outside the limits; when off, limits only produce warnings.");
            form->addHeader("Mechanism role");
            auto& roleBox = form->addChoice("role", "Role", { "driver", "dependent", "locked" }, joint->role == "driver" ? 0 : joint->role == "dependent" ? 1 : 2,
                                            "Driver: an input you or DEWB prescribe. Dependent: solved from the constraints. Locked: held at the lock value.");
            form->addNumber("lockValue", "Lock value", toUi(joint->type, joint->lockValue), unit, "Coordinate held while the role is locked.");
            roleBox.onChange = [this] { if (form == nullptr) return; form->setRowVisible("lockValue", form->choiceText("role") == "locked"); resized(); validateTask(); };
            form->setRowVisible("lockValue", joint->role == "locked");
            const auto current = motionRuntime != nullptr ? motionRuntime->coordinate(joint->id) : joint->reference;
            if (joint->role == "driver")
            {
                form->addHeader("Preview");
                form->addNumber("preview", "Value", toUi(joint->type, current), unit, "Temporary driver input; dependent joints follow. Never saved and never added to undo.");
                form->addButton("previewApply", simulationOwns ? "Preview (DEWB is driving)" : "Preview", async([](CadWorkspacePanel& p) { p.previewJoint(false); }), "Solve the mechanism with this driver value.");
                form->addButton("previewReset", "Reset all to reference", async([](CadWorkspacePanel& p) { p.previewJoint(true); }), "Return every driver to its reference coordinate.");
            }
            else form->addNote({}, (joint->role == "dependent" ? "Solved value: " : "Locked at: ") + juce::String(toUi(joint->type, current), 4) + " " + unit + ". Drive the mechanism through its driver joints.", 2);
            if (std::abs(current - joint->reference) > 1.0e-12)
                form->addNote({}, "Current coordinate: " + juce::String(toUi(joint->type, current), 3) + " " + unit + (joint->type == "revolute" ? " (" + juce::String(current / (2.0 * juce::MathConstants<double>::pi), 3) + " rev)" : juce::String()), 1);

            // Signal mapping: part of the authored connection profile; DEWB validates it during binding.
            const auto* mapping = model.mappingForJoint(joint->id);
            const auto status = motionLink != nullptr ? motionLink->snapshot() : djehuti::motion::LinkSnapshot {};
            form->addHeader("DEWB signal mapping");
            juce::StringArray quantities { joint->type == "revolute" ? "angle" : "position", joint->type == "revolute" ? "angular_velocity" : "linear_velocity" };
            const auto quantity = mapping != nullptr ? mapping->sourceQuantity : quantities[0];
            if (!status.signals.empty())
            {
                juce::StringArray ids; int selected = 0;
                for (const auto& s : status.signals) { if (mapping != nullptr && s.id == mapping->signalId) selected = ids.size(); ids.add(s.id); }
                if (mapping != nullptr && !ids.contains(mapping->signalId)) { selected = 0; ids.insert(0, mapping->signalId); }
                form->addChoice("signal", "Signal", ids, selected, "Signal advertised by DEWB.");
            }
            else form->addText("signal", "Signal id", mapping != nullptr ? mapping->signalId : juce::String(), "Stable DEWB signal id (connect the link to choose from the advertised list).");
            auto& quantityBox = form->addChoice("quantity", "Quantity", quantities, juce::jmax(0, quantities.indexOf(quantity)), "Physical quantity of the source signal.");
            const auto units = cad::mech::unitsFor(quantity);
            form->addChoice("unit", "Unit", units, juce::jmax(0, units.indexOf(mapping != nullptr ? mapping->sourceUnit : units[0])), "Unit the DEWB signal is expressed in.");
            form->addNumber("scale", "Scale", mapping != nullptr ? mapping->scale : 1.0, "", "Gear ratio: joint coordinate per source unit after unit conversion.");
            form->addNumber("offset", "Offset", toUi(joint->type, mapping != nullptr ? mapping->offset : 0.0), unit, "Added to state sources (angle/position).");
            form->addNumber("initial", "Initial", toUi(joint->type, mapping != nullptr ? mapping->initialCoordinate : joint->reference), unit, "Start coordinate DEWB integrates a velocity source from.");
            form->addButton("saveMapping", "Save mapping", async([](CadWorkspacePanel& p) { p.saveMapping(); }), "Store this mapping in the document's connection profile.");
            if (mapping != nullptr)
            {
                const auto jointId = joint->id;
                form->addButton("removeMapping", "Remove mapping", async([jointId](CadWorkspacePanel& p) { juce::String e; if (!p.service->removeJointMapping(jointId, e)) p.showError(e); else { p.refreshFromDocument(true); p.rebuildTaskPanel(false); p.setMessage("Mapping removed.", 0); } }), "Remove this joint from the connection profile.");
                juce::StringArray problems;
                if (motionLink != nullptr) for (const auto& problem : motionLink->validateProfileAgainstSignals()) if (problem.startsWith(joint->name + ":")) problems.add(problem);
                form->addNote({}, problems.isEmpty() ? (status.signals.empty() ? juce::String("Saved. Validated against DEWB when the link connects.") : juce::String("Matches the advertised DEWB signal.")) : problems.joinIntoString("\n"), problems.isEmpty() ? 1 : juce::jmin(4, problems.size() + 1));
            }
            const auto syncRows = [this]
            {
                if (form == nullptr) return;
                const auto q = form->choiceText("quantity");
                if (auto* unitBox = dynamic_cast<juce::ComboBox*>(form->control("unit"))) { const auto keep = unitBox->getText(); unitBox->clear(juce::dontSendNotification); const auto list = djehuti::cad::mech::unitsFor(q); unitBox->addItemList(list, 1); unitBox->setSelectedItemIndex(juce::jmax(0, list.indexOf(keep)), juce::dontSendNotification); }
                const bool rate = djehuti::cad::mech::isRateQuantity(q);
                form->setRowVisible("initial", rate); form->setRowVisible("offset", !rate);
                resized(); validateTask();
            };
            quantityBox.onChange = syncRows;
            form->setRowVisible("initial", cad::mech::isRateQuantity(quantity)); form->setRowVisible("offset", !cad::mech::isRateQuantity(quantity));
        }
        addMechanismStatus();
        form->addHeader("Actions");
        const auto id = selectedId;
        form->addButton("delete", "Delete joint", async([id](CadWorkspacePanel& p) { juce::String e; if (!p.service->removeJoint(id, e)) p.showError(e); else { p.refreshFromDocument(true); p.selectFeature({}); p.setMessage("Joint deleted. Undo restores it.", 0); } }), "Delete this joint and its mapping.");
        accept = "Apply"; showCancel = true;
        return;
    }

    if (task == Task::newInstance)
    {
        title = "New Instance"; instruction = "Pick the solid body to instance in the tree or the model view, then press Create Instance."; accept = "Create Instance";
        form->addHeader("Body");
        form->addSlot("body", "Body", instanceBodyId.isEmpty() ? juce::String("Select a solid body") : featureName(instanceBodyId), selectedColour, true, [] {}, "Solid body this instance shows.");
        form->addText("name", "Name", instanceBodyId.isEmpty() ? juce::String() : featureName(instanceBodyId) + " instance", "Display name of the new instance.");
        form->addNote({}, "The first instance appears exactly where the body is modelled. Set a different origin afterwards to place further instances of the same body.", 3);
        return;
    }

    if (task == Task::newJoint)
    {
        title = "New Joint"; instruction = "Choose the parent (or World) and the child instance, then the joint frame. The child keeps its current position at the reference coordinate."; accept = "Create Joint";
        gp_Trsf childWorld;
        if (const auto* child = model.findInstance(jointChildId)) childWorld = child->placement.toTrsf();
        const auto childOrigin = childWorld.TranslationPart();
        form->addHeader("Instances");
        form->addSlot("parent", "Parent", jointParentId.isEmpty() ? juce::String("World") : featureName(jointParentId), targetColour, activeRole == 0,
                      async([](CadWorkspacePanel& p) { p.activeRole = 0; p.rebuildTaskPanel(true); }), "Click, then pick the parent instance. Leave as World for a root joint.");
        form->addSlot("child", "Child", jointChildId.isEmpty() ? juce::String("Select the moving instance") : featureName(jointChildId), toolColour, activeRole == 1,
                      async([](CadWorkspacePanel& p) { p.activeRole = 1; p.rebuildTaskPanel(true); }), "Click, then pick the child instance that the joint moves.");
        form->addButton("world", "Use World as parent", async([](CadWorkspacePanel& p) { p.jointParentId.clear(); p.activeRole = 1; p.updateHighlights(); p.rebuildTaskPanel(true); }), "Attach the child to the assembly/world frame.");
        form->addHeader("Relationship");
        form->addText("name", "Name", {}, "Optional display name.");
        auto& typeBox = form->addChoice("type", "Type", { "revolute", "prismatic", "fixed" }, 0, "Revolute rotates about the joint +Z axis; prismatic travels along it; fixed welds the child to the parent.");
        form->addHeader("Joint frame at reference (world)");
        form->addNumber("ox", "Origin X", childOrigin.X(), "mm", "Joint origin in world millimetres.");
        form->addNumber("oy", "Origin Y", childOrigin.Y(), "mm", "Joint origin in world millimetres.");
        form->addNumber("oz", "Origin Z", childOrigin.Z(), "mm", "Joint origin in world millimetres.");
        form->addNumber("ax", "Axis X", 0.0, "", "Joint +Z (motion) axis direction in world coordinates.");
        form->addNumber("ay", "Axis Y", 0.0, "", "Joint +Z (motion) axis direction in world coordinates.");
        form->addNumber("az", "Axis Z", 1.0, "", "Joint +Z (motion) axis direction in world coordinates.");
        form->addHeader("Coordinate");
        form->addNumber("reference", "Reference", 0.0, "", "Coordinate at which the current placement holds.");
        form->addToggle("limits", "Engineering limits", false, "Report coordinates outside these limits.");
        form->addNumber("lower", "Lower", -180.0, "", "Lower engineering limit.");
        form->addNumber("upper", "Upper", 180.0, "", "Upper engineering limit.");
        const auto syncUnits = [this]
        {
            if (form == nullptr) return;
            const auto type = form->choiceText("type");
            const auto unit = type == "fixed" ? juce::String() : uiUnit(type);
            for (const auto* key : { "reference", "lower", "upper" }) { form->setRowVisible(key, type != "fixed"); form->setCaption(key, juce::String(key) == "reference" ? "Reference (" + unit + ")" : juce::String(key) == "lower" ? "Lower (" + unit + ")" : "Upper (" + unit + ")"); }
            form->setRowVisible("limits", type != "fixed");
            resized(); validateTask();
        };
        typeBox.onChange = syncUnits;
        syncUnits();
        return;
    }

    if (task == Task::newCoupling || task == Task::coupling)
    {
        const auto* existing = task == Task::coupling ? model.findCoupling(selectedId) : nullptr;
        title = existing != nullptr ? existing->name : juce::String("New Coupling");
        instruction = "Couple two joint coordinates: (qB - refB) = k (qA - refA) + offset. Pick joints in the Assembly group of the tree.";
        accept = existing != nullptr ? "Apply" : "Create Coupling";
        addCouplingFields(existing);
        addMechanismStatus();
        if (existing != nullptr)
        {
            const auto id = selectedId;
            form->addHeader("Actions");
            form->addButton("delete", "Delete coupling", async([id](CadWorkspacePanel& p) { juce::String e; if (!p.service->removeCoupling(id, e)) p.showError(e); else { p.refreshFromDocument(true); p.selectFeature({}); p.setMessage("Coupling deleted. Undo restores it.", 0); } }), "Delete this coupling.");
        }
        return;
    }

    // Task::link
    title = "Motion Link"; showAccept = false; showCancel = true;
    addMechanismStatus();
    const auto status = motionLink != nullptr ? motionLink->snapshot() : djehuti::motion::LinkSnapshot {};
    instruction = "DEWB connects to this named pipe, advertises its signals, accepts the connection profile, then streams motion.";
    form->addHeader("Status");
    form->addNote({}, motion::stateName(status.state) + (status.message.isNotEmpty() ? "\n" + status.message : juce::String()), 3);
    form->addNote({}, "Endpoint: " + (status.pipePath.isEmpty() ? juce::String("not listening") : status.pipePath), 2);
    if (status.peerName.isNotEmpty() || status.simulationId.isNotEmpty())
        form->addNote({}, "Peer: " + status.peerName + "\nSimulation: " + status.simulationId + "\nAccepted profile: " + (status.acceptedProfileRevision < 0 ? juce::String("none") : juce::String(status.acceptedProfileRevision))
                          + "  |  document profile " + juce::String(model.profileRevision), 3);
    if (status.lastSequence.isNotEmpty())
        form->addNote({}, "Timeline " + juce::String(status.timelineGeneration) + "  |  sequence " + status.lastSequence + "\nSimulation time " + juce::String(status.simTimePs.getLargeIntValue() / 1.0e12, 6) + " s  |  " + status.lifecycle, 2);
    if (!status.problems.isEmpty()) form->addNote({}, status.problems.joinIntoString("\n"), juce::jmin(8, status.problems.size() + 1));
    if (!status.limitWarnings.isEmpty()) form->addNote({}, status.limitWarnings.joinIntoString("\n"), juce::jmin(4, status.limitWarnings.size() + 1));
    // Simulation lifecycle requests: DEWB decides; the panel shows its confirmed state and the request outcome.
    form->addHeader("Simulation");
    const auto confirmed = status.lifecycle.isEmpty() ? juce::String("unknown") : status.lifecycle;
    form->addNote({}, "Confirmed by DEWB: " + confirmed + (status.simTimePs.isNotEmpty() ? "  |  t = " + juce::String(status.simTimePs.getLargeIntValue() / 1.0e12, 6) + " s  |  timeline " + juce::String(status.timelineGeneration) : juce::String()), 2);
    if (!status.lifecycleAvailable) form->addNote({}, status.lifecycleUnavailableReason, 3);
    const bool ready = status.lifecycleAvailable && !status.commandPending;
    const bool running = status.lifecycle == "running", pausedNow = status.lifecycle == "paused", stoppedNow = status.lifecycle == "stopped";
    auto command = [&](const char* key, const juce::String& text, const juce::String& name, const juce::String& tip, bool enabled)
    {
        auto& button = form->addButton(key, text, async([name](CadWorkspacePanel& p) { p.sendLifecycle(name); }), tip);
        button.setEnabled(enabled);
    };
    command("play", pausedNow ? "Resume" : "Start", "play", "Start from a stopped or initial state, or resume a paused simulation.", ready && (pausedNow || stoppedNow));
    command("pause", "Pause", "pause", "Suspend the simulation, keeping its state and time.", ready && running);
    command("stopSim", "Stop Simulation", "stop", "End the simulation run and keep its final state (the link stays connected).", ready && (running || pausedNow));
    command("reset", "Reset", "reset", "Restore the initial simulation state on a new timeline; the pose changes when DEWB synchronizes it.", ready);
    form->addNumber("stepMs", "Step interval", 10.0, "ms", "Simulation time advanced by Single Step (sent as integer picoseconds).");
    command("step", "Single Step", "step", "Advance the simulation by the step interval and remain paused.", ready && (pausedNow || stoppedNow));
    if (status.commandText.isNotEmpty()) form->addNote({}, (status.commandPending ? "Pending: " : juce::String()) + status.commandText, 3);
    if (status.canRetry) form->addButton("retry", "Retry same request", async([](CadWorkspacePanel& p) { juce::String e; if (p.motionLink != nullptr && !p.motionLink->retryLifecycle(e)) p.showError(e); p.rebuildTaskPanel(true); }), "Resend the unconfirmed request with the same request id so DEWB can deduplicate it.");
    form->addHeader("Endpoint");
    const bool listening = motionLink != nullptr && motionLink->isListening();
    form->addButton("listen", listening ? "Stop Listening" : "Start Listening", async([listening](CadWorkspacePanel& p) { if (p.motionLink == nullptr) return; juce::String e; if (listening) p.motionLink->stopListening(); else if (!p.motionLink->startListening(e)) p.showError(e); p.rebuildTaskPanel(false); }), "Open or close the DCAD motion endpoint.");
    if (listening)
    {
        form->addButton("disconnect", "Disconnect DEWB", async([](CadWorkspacePanel& p) { if (p.motionLink != nullptr) p.motionLink->disconnectPeer(); p.rebuildTaskPanel(false); }), "Drop the current DEWB connection; the endpoint keeps listening.");
        const auto path = status.pipePath;
        form->addButton("copy", "Copy pipe path", [path] { juce::SystemClipboard::copyTextToClipboard(path); }, "Copy the pipe path for DEWB.");
    }
    form->addHeader("Connection profile (" + juce::String((int) model.mappings.size()) + " mapped joints)");
    juce::StringArray lines;
    for (const auto& m : model.mappings) lines.add(featureName(m.jointId) + " <- " + m.signalId + " (" + m.sourceQuantity + ", " + m.sourceUnit + ")");
    form->addNote({}, lines.isEmpty() ? juce::String("No joints are mapped yet. Select a joint and set its DEWB signal.") : lines.joinIntoString("\n"), juce::jmin(8, lines.size() + 1));
    if (!status.signals.empty())
    {
        juce::StringArray signalLines;
        for (const auto& s : status.signals) signalLines.add(s.id + "  (" + s.quantity + ", " + s.unit + ", " + s.kind + ")");
        form->addHeader("DEWB signals");
        form->addNote({}, signalLines.joinIntoString("\n"), juce::jmin(10, signalLines.size() + 1));
    }
}

void CadWorkspacePanel::validateMotionTask(juce::String& problem, int& severity)
{
    if (task == Task::ik) { validateIkPanel(problem, severity); return; }
    auto requireNumber = [&](const juce::String& key, const juce::String& label) { if (problem.isEmpty() && form->rowVisible(key) && !form->numberValid(key)) { problem = label + " must be a number."; severity = 2; } };
    if (task == Task::instance)
    {
        if (form->text("name").isEmpty()) { problem = "Name cannot be empty."; severity = 2; }
        for (const auto* key : { "x", "y", "z", "rx", "ry", "rz" }) requireNumber(key, "Placement");
    }
    else if (task == Task::newInstance) { if (instanceBodyId.isEmpty()) problem = "Select the solid body to instance."; }
    else if (task == Task::newCoupling || task == Task::coupling)
    {
        djehuti::cad::CadCoupling c; juce::String error;
        if (task == Task::newCoupling && (couplingJointA.isEmpty() || couplingJointB.isEmpty())) problem = couplingJointA.isEmpty() ? "Select joint A (the input side) in the tree." : "Select joint B (the coupled side) in the tree.";
        else if (!readCoupling(c, error)) { problem = error; severity = 2; }
        else if (!djehuti::cad::mech::validateCoupling(service->document().mechanicsData(), c, error)) { problem = error; severity = 2; }
    }
    else if (task == Task::joint || task == Task::newJoint)
    {
        if (task == Task::joint && form->text("name").isEmpty()) { problem = "Name cannot be empty."; severity = 2; }
        if (task == Task::newJoint && jointChildId.isEmpty()) problem = "Select the child instance that the joint moves.";
        for (const auto* key : { "ox", "oy", "oz", "ax", "ay", "az", "reference", "lower", "upper", "lockValue" }) requireNumber(key, "Joint values");
        if (problem.isEmpty() && form->toggle("hardBounds") && !form->toggle("limits")) { problem = "Hard bounds need engineering limits; switch limits on or bounds off."; severity = 2; }
        if (problem.isEmpty() && std::abs(form->number("ax")) + std::abs(form->number("ay")) + std::abs(form->number("az")) < 1.0e-9) { problem = "The joint axis must be a non-zero direction."; severity = 2; }
        if (problem.isEmpty() && form->toggle("limits") && form->rowVisible("lower") && form->number("lower") > form->number("upper")) { problem = "The lower limit must not exceed the upper limit."; severity = 2; }
    }
}

bool CadWorkspacePanel::acceptMotionTask()
{
    using namespace djehuti::cad;
    if (task == Task::ik) return saveIkDraft();
    juce::String e, id;
    const auto& model = service->document().mechanicsData();
    if (task == Task::newInstance)
    {
        if (!service->createInstance(instanceBodyId, form->text("name"), id, e)) { showError(e); return false; }
        refreshFromDocument(true); selectFeature(id);
        setMessage(featureName(id) + " created. Add a joint to make it move.", 0);
        return true;
    }
    if (task == Task::instance)
    {
        const auto* instance = model.findInstance(selectedId);
        if (instance == nullptr) return false;
        bool ok = true;
        if (form->text("name") != instance->name) ok = service->renameMechanical(selectedId, form->text("name"), e);
        if (ok && form->toggle("grounded") != instance->grounded) ok = service->setInstanceGrounded(selectedId, form->toggle("grounded"), e);
        if (ok && form->control("x") != nullptr && (instance = service->document().mechanicsData().findInstance(selectedId)) != nullptr)
        {
            const auto placement = mech::frameFromEulerDegrees(form->number("x"), form->number("y"), form->number("z"), form->number("rx"), form->number("ry"), form->number("rz"));
            const auto& old = instance->placement;
            const bool changed = std::abs(placement.x - old.x) > 1.0e-9 || std::abs(placement.y - old.y) > 1.0e-9 || std::abs(placement.z - old.z) > 1.0e-9
                              || std::abs(std::abs(placement.qw * old.qw + placement.qx * old.qx + placement.qy * old.qy + placement.qz * old.qz) - 1.0) > 1.0e-12;
            if (changed) ok = service->setInstancePlacement(selectedId, placement, e);
        }
        refreshFromDocument(true); rebuildTaskPanel(false);
        if (!ok) showError(e); else setMessage("Instance updated.", 0);
        return ok;
    }
    if (task == Task::newJoint || task == Task::joint)
    {
        CadJointRequest request;
        request.name = form->text("name"); request.type = form->choiceText("type");
        const auto* existing = task == Task::joint ? model.findJoint(selectedId) : nullptr;
        request.parentInstance = existing != nullptr ? existing->parentInstance : jointParentId;
        request.childInstance = existing != nullptr ? existing->childInstance : jointChildId;
        request.originX = form->number("ox"); request.originY = form->number("oy"); request.originZ = form->number("oz");
        request.axisX = form->number("ax"); request.axisY = form->number("ay"); request.axisZ = form->number("az");
        if (request.type != "fixed")
        {
            request.reference = fromUi(request.type, form->number("reference"));
            request.hasLimits = form->toggle("limits");
            request.lower = fromUi(request.type, form->number("lower")); request.upper = fromUi(request.type, form->number("upper"));
        }
        bool frameChanged = existing == nullptr;
        if (existing != nullptr)
        {
            gp_Trsf frame; jointReferenceFrame(selectedId, frame);
            const auto o = frame.TranslationPart(); const gp_Dir a = gp_Dir(0, 0, 1).Transformed(frame);
            const gp_Vec requested(request.axisX, request.axisY, request.axisZ);
            frameChanged = request.type != existing->type || std::abs(request.originX - o.X()) > 1.0e-9 || std::abs(request.originY - o.Y()) > 1.0e-9 || std::abs(request.originZ - o.Z()) > 1.0e-9
                        || (requested.Magnitude() > 0.0 && gp_Vec(a).Angle(requested) > 1.0e-9) || std::abs(request.reference - existing->reference) > 1.0e-12
                        || request.hasLimits != existing->hasLimits || std::abs(request.lower - existing->lower) > 1.0e-12 || std::abs(request.upper - existing->upper) > 1.0e-12;
        }
        bool ok = true;
        if (existing != nullptr && request.name != existing->name && !frameChanged) ok = service->renameMechanical(selectedId, request.name, e);
        if (ok && frameChanged) ok = existing != nullptr ? service->updateJoint(selectedId, request, e) : service->createJoint(request, id, e);
        if (ok && existing != nullptr && request.type != "fixed" && form->control("role") != nullptr)
        {
            const auto* now = service->document().mechanicsData().findJoint(selectedId);
            const auto role = form->choiceText("role");
            const auto lockValue = form->rowVisible("lockValue") ? fromUi(request.type, form->number("lockValue")) : now->lockValue;
            const auto hard = form->toggle("hardBounds") && request.hasLimits;
            if (role != now->role || std::abs(lockValue - now->lockValue) > 1.0e-12 || hard != now->enforceLimits) ok = service->setJointRole(selectedId, role, lockValue, hard, e);
        }
        if (!ok) { refreshFromDocument(true); rebuildTaskPanel(false); showError(e); return false; }
        refreshFromDocument(true);
        selectFeature(existing != nullptr ? selectedId : id);
        setMessage(existing != nullptr ? "Joint updated." : featureName(id) + " created. Set its mechanism role, preview it, or map a DEWB signal.", 0);
        return true;
    }
    if (task == Task::newCoupling || task == Task::coupling)
    {
        CadCoupling coupling;
        if (!readCoupling(coupling, e)) { showError(e); return false; }
        const bool ok = task == Task::coupling ? service->updateCoupling(selectedId, coupling, e) : service->createCoupling(coupling, id, e);
        if (!ok) { showError(e); return false; }
        refreshFromDocument(true);
        selectFeature(task == Task::coupling ? selectedId : id);
        setMessage("Coupling saved. Make the coupled joint dependent so the solver computes it from the input joint.", 0);
        return true;
    }
    return false;
}

// Coupling fields: the units follow the type (gear phase in degrees; linear, rack and screw offsets in mm).
void CadWorkspacePanel::addCouplingFields(const djehuti::cad::CadCoupling* existing)
{
    using namespace djehuti;
    const auto pi = juce::MathConstants<double>::pi;
    const juce::StringArray types { "gear", "linear", "rackPinion", "screw" };
    const auto type = existing != nullptr ? existing->type : juce::String("gear");
    const auto a = existing != nullptr ? existing->jointA : couplingJointA, b = existing != nullptr ? existing->jointB : couplingJointB;
    form->addHeader("Joints");
    if (existing != nullptr) form->addNote({}, "A (input): " + featureName(a) + "\nB (coupled): " + featureName(b), 2);
    else
    {
        const auto async = [this](std::function<void(CadWorkspacePanel&)> fn) { return [this, fn] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), fn] { if (safe != nullptr) fn(*safe); }); }; };
        form->addSlot("jointA", "Joint A", a.isEmpty() ? juce::String("Select the input joint") : featureName(a), targetColour, activeRole == 0, async([](CadWorkspacePanel& p) { p.activeRole = 0; p.rebuildTaskPanel(true); }), "Input side of the coupling.");
        form->addSlot("jointB", "Joint B", b.isEmpty() ? juce::String("Select the coupled joint") : featureName(b), toolColour, activeRole == 1, async([](CadWorkspacePanel& p) { p.activeRole = 1; p.rebuildTaskPanel(true); }), "Coupled side of the coupling.");
    }
    form->addHeader("Relationship");
    form->addText("name", "Name", existing != nullptr ? existing->name : juce::String(), "Optional display name.");
    auto& typeBox = form->addChoice("couplingType", "Type", { "Gear (rotation : rotation)", "Linear (travel : travel)", "Rack and pinion", "Screw" }, juce::jmax(0, types.indexOf(type)),
                                    "Gear: both revolute. Linear: both prismatic. Rack and pinion and screw: A revolute, B prismatic.");
    form->addNumber("ratio", "Ratio", existing != nullptr ? existing->ratio : -1.0, "", "Signed ratio dB/dA. External gears turn in opposite directions (negative).");
    form->addNumber("pitchRadius", "Pitch radius", (existing != nullptr ? existing->pitchRadius : 0.01) * 1000.0, "mm", "Rack travel per radian of pinion rotation (signed).");
    form->addNumber("lead", "Lead", (existing != nullptr ? existing->lead : 0.001) * 1000.0, "mm/rev", "Screw travel per revolution (signed; negative for left-hand threads).");
    const auto offsetUi = existing == nullptr ? 0.0 : (existing->type == "gear" ? existing->offset * 180.0 / pi : existing->offset * 1000.0);
    form->addNumber("offset", "Offset", offsetUi, "", "Phase (gear, degrees) or offset (linear, rack, screw, millimetres) of B at the reference of A.");
    const auto sync = [this]
    {
        if (form == nullptr) return;
        const auto index = dynamic_cast<juce::ComboBox*>(form->control("couplingType"))->getSelectedItemIndex();
        form->setRowVisible("ratio", index <= 1); form->setRowVisible("pitchRadius", index == 2); form->setRowVisible("lead", index == 3);
        form->setCaption("offset", index == 0 ? "Phase (deg)" : "Offset (mm)");
        resized(); validateTask();
    };
    typeBox.onChange = sync;
    sync();
}

bool CadWorkspacePanel::readCoupling(djehuti::cad::CadCoupling& c, juce::String& error) const
{
    if (form == nullptr) return false;
    const juce::StringArray types { "gear", "linear", "rackPinion", "screw" };
    const auto* box = dynamic_cast<juce::ComboBox*>(form->control("couplingType"));
    if (box == nullptr) return false;
    const auto* existing = task == Task::coupling ? service->document().mechanicsData().findCoupling(selectedId) : nullptr;
    c.type = types[juce::jmax(0, box->getSelectedItemIndex())];
    c.name = form->text("name");
    c.jointA = existing != nullptr ? existing->jointA : couplingJointA;
    c.jointB = existing != nullptr ? existing->jointB : couplingJointB;
    for (const auto* key : { "ratio", "pitchRadius", "lead", "offset" })
        if (form->rowVisible(key) && !form->numberValid(key)) { error = "Coupling values must be numbers."; return false; }
    c.ratio = form->number("ratio"); c.pitchRadius = form->number("pitchRadius") / 1000.0; c.lead = form->number("lead") / 1000.0;
    c.offset = c.type == "gear" ? form->number("offset") * juce::MathConstants<double>::pi / 180.0 : form->number("offset") / 1000.0;
    return true;
}

// Solve status of the whole mechanism, shown wherever mechanism data is edited.
void CadWorkspacePanel::addMechanismStatus()
{
    if (motionRuntime == nullptr || service->document().mechanicsData().joints.empty()) return;
    const auto& r = motionRuntime->lastAttempt();
    form->addHeader("Mechanism");
    juce::String text = (r.valid ? juce::String("Solved: ") : juce::String("Not solved: ")) + djehuti::cad::kin::statusName(r.status) + ". " + r.message;
    if (motionRuntime->showingLastValidPose()) text << " The view shows the last valid pose.";
    text << "\nUnknowns " << r.unknowns << ", equations " << r.equations << ", rank " << r.rank << ", closure " << juce::String(r.positionResidualMm, 8) << " mm / " << juce::String(r.angleResidualRad, 10) << " rad";
    if (r.freeCoordinates > 0) text << "\nFree: " << r.freeJoints.joinIntoString(", ");
    if (r.rigidBodyFreedom > 0) text << "\nUngrounded: " << r.floatingInstances.joinIntoString(", ");
    for (const auto& p : r.problems) text << "\n" << p;
    for (const auto& w : r.warnings) text << "\n" << w;
    form->addNote({}, text, juce::jmin(10, 3 + r.problems.size() + r.warnings.size() + (r.freeCoordinates > 0 ? 1 : 0) + (r.rigidBodyFreedom > 0 ? 1 : 0)));
}

void CadWorkspacePanel::mechanismChanged()
{
    if (motionRuntime == nullptr) return;
    if (interferenceActive && !interferenceStale) if (const auto pose = motionRuntime->pose(); pose != nullptr && pose->serial != interferenceReport.poseSerial) markInterferenceStale();
    wakeFrames();   // a new pose was published (preview, IK, DEWB): draw it without waiting for a slow tick
    linkChanged();
    // Rebuild the panel only when the solve outcome changes, not for every streamed pose.
    const auto summary = motionRuntime->lastAttempt().summary() + (motionRuntime->showingLastValidPose() ? "|stale" : "");
    if (summary != shownMechanismSummary)
    {
        shownMechanismSummary = summary;
        if (task == Task::joint || task == Task::coupling || task == Task::instance || task == Task::newCoupling) requestRebuild(true);
    }
}

void CadWorkspacePanel::saveMapping()
{
    if (form == nullptr || !isJoint(selectedId)) return;
    const auto* joint = service->document().mechanicsData().findJoint(selectedId);
    djehuti::cad::CadSignalMapping mapping;
    mapping.jointId = selectedId;
    mapping.signalId = dynamic_cast<juce::ComboBox*>(form->control("signal")) != nullptr ? form->choiceText("signal") : form->text("signal");
    mapping.sourceQuantity = form->choiceText("quantity"); mapping.sourceUnit = form->choiceText("unit");
    if (!form->numberValid("scale") || !form->numberValid("offset") || !form->numberValid("initial")) { showError("Scale, offset and initial coordinate must be numbers."); return; }
    mapping.scale = form->number("scale");
    mapping.offset = fromUi(joint->type, form->number("offset"));
    mapping.initialCoordinate = fromUi(joint->type, form->number("initial"));
    juce::String e;
    if (!service->setJointMapping(mapping, e)) { showError(e); return; }
    refreshFromDocument(true); rebuildTaskPanel(false);
    setMessage("Mapping saved (profile revision " + juce::String(service->document().mechanicsData().profileRevision) + "). A connected DEWB revalidates it.", 0);
}

void CadWorkspacePanel::sendLifecycle(const juce::String& command)
{
    if (motionLink == nullptr || form == nullptr) return;
    if (command == "step" && (!form->numberValid("stepMs") || form->number("stepMs") <= 0.0)) { showError("The step interval must be a number of milliseconds greater than zero."); return; }
    const auto stepPs = command == "step" ? (std::int64_t) std::llround(form->number("stepMs") * 1.0e9) : (std::int64_t) 0;
    juce::String e;
    if (!motionLink->requestLifecycle(command, stepPs, e)) showError(e);
    rebuildTaskPanel(true);
}

void CadWorkspacePanel::previewJoint(bool reset)
{
    if (motionRuntime == nullptr) return;
    if (reset)
    {
        if (motionRuntime->driver() == djehuti::cad::CadMotionRuntime::Driver::simulation) { showError("DEWB drives the joints while the motion link is bound; disconnect to preview."); return; }
        motionRuntime->resetToReference(); rebuildTaskPanel(false); setMessage("All joints returned to their reference coordinates.", 0); return;
    }
    const auto* joint = service->document().mechanicsData().findJoint(selectedId);
    if (joint == nullptr || form == nullptr || !form->numberValid("preview")) { showError("Enter a preview value."); return; }
    juce::String e;
    if (!motionRuntime->setPreviewCoordinate(selectedId, fromUi(joint->type, form->number("preview")), e)) { showError(e); return; }
    rebuildTaskPanel(true);
    setMessage("Previewing " + joint->name + " at " + juce::String(form->number("preview"), 3) + " " + uiUnit(joint->type) + ". The document is unchanged.", 0);
}

// The objects the visibility commands act on: the multi-selection if there is one, otherwise the selected feature. Whole features only (not faces or edges).
juce::StringArray CadWorkspacePanel::visibilityTargets() const
{
    juce::StringArray ids;
    if(selection!=nullptr)for(const auto& p:selection->items())if(p.face<0&&p.edge<0&&p.drawId.isNotEmpty()&&service->document().find(p.drawId)!=nullptr)ids.addIfNotAlreadyThere(p.drawId);
    if(ids.isEmpty()&&selectedId.isNotEmpty()&&service->document().find(selectedId)!=nullptr)ids.add(selectedId);
    return ids;
}
// Hide, show, isolate or show everything. Visibility is display state only: nothing is suppressed or rebuilt, hidden objects stay in the document
// and stay available to modeling operations, and each command is one undoable step.
bool CadWorkspacePanel::applyVisibilityCommand(const juce::String& command)
{
    if(editingSketchId.isNotEmpty()){setMessage("Finish the sketch to hide or show objects.",1);return false;}
    const auto& document=service->document();const auto targets=visibilityTargets();juce::StringArray ids;bool visible=true;juce::String error,message;
    if(command=="showAllObjects"){for(const auto& f:document.features())if(!f.visible)ids.add(f.id);message=juce::String(ids.size())+(ids.size()==1?" object is":" objects are")+" shown.";}
    else
    {
        if(targets.isEmpty()){setMessage("Select an object first.",1);return false;}
        if(command=="toggleSelectedVisibility"){bool anyShown=false;for(const auto& id:targets)if(document.find(id)->visible)anyShown=true;visible=!anyShown;}
        else visible=command!="hideSelected";
        ids=targets;message=juce::String(targets.size())+(targets.size()==1?" object is ":" objects are ")+(visible?"shown.":"hidden. Nothing is deleted or suppressed; Show brings them back.");
        if(command=="isolateSelected")
        {
            int others=0;for(const auto& f:document.features())if(!targets.contains(f.id)&&f.visible)++others;
            if(!service->isolateFeatures(targets,error)){showError(error);return false;}
            refreshFromDocument(true);modelView.markDirty();tree.repaint();if(task==Task::body||task==Task::sketch)rebuildTaskPanel(false);
            setMessage(juce::String(others)+" other objects are hidden; the selection is shown. Show All Objects restores them.",0);return true;
        }
    }
    if(!service->setVisibility(ids,visible,error)){showError(error);return false;}
    refreshFromDocument(true);modelView.markDirty();tree.repaint();
    if(task==Task::body||task==Task::sketch)rebuildTaskPanel(false);
    setMessage(message,0);return true;
}

void CadWorkspacePanel::toggleVisibility(const juce::String& id)
{
    if(isReference(id)){toggleReferenceVisible(id);return;}
    if(editingSketchId.isNotEmpty()&&sketchReferenceApplicable(id)){toggleSketchReference(id);tree.repaint();return;}
    const auto* f = service->document().find(id);
    if (f == nullptr) return;
    const bool sketch=f->type=="sketch";juce::String e; const auto name = f->name; const bool nowVisible = !f->visible;
    if(!service->setVisible(id, nowVisible, e)) { showError(e); return; }
    if(sketch)referencePreferencesChanged();
    refreshFromDocument(true);
    if (task == Task::body && selectedId == id) rebuildTaskPanel(false);
    setMessage(name + (nowVisible ? " is shown." : " is hidden."), 0);
}

void CadWorkspacePanel::deleteFeature(const juce::String& id)
{
    const auto* f = service->document().find(id);
    const auto fallbackSelect = f != nullptr ? (f->targetFeatureId.isNotEmpty() ? f->targetFeatureId : f->firstOperand) : juce::String();
    juce::String e; const auto name = featureName(id);
    if (!service->remove(id, e)) { showError(e); return; }
    if (selectedId == id) selectedId = fallbackSelect;
    refreshFromDocument(true);
    selectFeature(selectedId);
    setMessage(name + " deleted. Undo restores it.", 0);
}

bool CadWorkspacePanel::isSolid(const juce::String& id) const { const auto* f = service->document().find(id); return f != nullptr && isSolidType(f->type) && !f->shape.IsNull() && TopExp_Explorer(f->shape,TopAbs_SOLID).More(); }
juce::String CadWorkspacePanel::featureName(const juce::String& id) const { if (const auto* f = service->document().find(id)) return f->name; if (const auto* r = service->document().findConstruction(id)) return r->name; const auto& model = service->document().mechanicsData(); if (const auto* i = model.findInstance(id)) return i->name; if (const auto* j = model.findJoint(id)) return j->name; if (const auto* c = model.findCoupling(id)) return c->name; return id; }

void CadWorkspacePanel::newDocument(bool discardConfirmed)
{
    if(!discardConfirmed&&service->document().modified()){
        confirmClose([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)](bool proceed){if(safe!=nullptr&&proceed)safe->newDocument(true);});return;
    }
    service->newDocument();
    if (editingSketchId.isNotEmpty()) { editingSketchId.clear(); sketchCanvas->setVisible(false); modelView.setVisible(true); }
    selectedId.clear(); targetId.clear(); toolId.clear(); profileId.clear(); sketchEntityId.clear(); sketchSecondEntityId.clear();
    task = Task::none;
    refreshFromDocument(true); selectFeature({});
    setMessage("New CAD document.", 0);
}
void CadWorkspacePanel::confirmClose(djehuti::cad::saveprotection::Completion complete)
{
    if(closePending||fileChooser){complete(false);return;}
    closePending=true;const juce::Component::SafePointer<CadWorkspacePanel> safe(this);
    const auto instance=service->document().documentInstance();
    auto prompt=unsavedPrompt;if(!prompt)prompt=[safe](const auto& name,auto answer){if(safe!=nullptr)djehuti::cad::saveprotection::showPrompt(safe.getComponent(),name,std::move(answer));};
    auto name=service->document().file().getFileName();if(name.isEmpty())name="Untitled CAD document";
    djehuti::cad::saveprotection::confirm(service->document().modified(),name,std::move(prompt),
        [safe](auto saved){if(safe!=nullptr)safe->saveWithCompletion(false,std::move(saved));},
        [safe,instance,complete=std::move(complete)](bool proceed){if(safe==nullptr)return;safe->closePending=false;complete(proceed&&safe->service->document().documentInstance()==instance);});
}
void CadWorkspacePanel::openDocument()
{
    confirmClose([safe=juce::Component::SafePointer<CadWorkspacePanel>(this)](bool proceed){
        if(safe==nullptr||!proceed)return;
        safe->fileChooser=std::make_unique<juce::FileChooser>("Open CAD document",juce::File(),"*.djo;*.djc");
        safe->fileChooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[safe](const juce::FileChooser& chooser){
            if(safe==nullptr)return;const auto file=chooser.getResult();safe->fileChooser.reset();if(!file.existsAsFile())return;
            juce::String e;if(!safe->service->load(file,e))safe->showError(e);else{if(safe->editingSketchId.isNotEmpty()){safe->editingSketchId.clear();safe->sketchCanvas->setVisible(false);safe->modelView.setVisible(true);}safe->refreshFromDocument(true);safe->selectFeature({});safe->modelView.fitAll();}
        });
    });
}
void CadWorkspacePanel::saveWithCompletion(bool saveAs,djehuti::cad::saveprotection::Completion complete)
{
    if(fileChooser){complete(false);return;}
    const auto file=service->document().file();
    if(!saveAs&&file!=juce::File()){juce::String e;const bool ok=service->save(file,e);if(!ok)showError(e);complete(ok&&!service->document().modified());return;}
    fileChooser=std::make_unique<juce::FileChooser>("Save native CAD document",file,"*.djo");
    const juce::Component::SafePointer<CadWorkspacePanel> safe(this);const auto instance=service->document().documentInstance();
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,[safe,instance,complete=std::move(complete)](const juce::FileChooser& chooser){
        if(safe==nullptr)return;const auto chosen=chooser.getResult();safe->fileChooser.reset();
        safe->finishSaveAs(chosen,instance,std::move(complete));
    });
}
void CadWorkspacePanel::finishSaveAs(const juce::File& chosen,std::uint64_t instance,djehuti::cad::saveprotection::Completion complete)
{
    if(chosen==juce::File()||service->document().documentInstance()!=instance){complete(false);return;}
    juce::String e;const bool ok=service->save(chosen.withFileExtension("djo"),e);if(!ok)showError(e);complete(ok&&!service->document().modified());
}
void CadWorkspacePanel::saveDocument(){saveWithCompletion(false,[](bool){});}
void CadWorkspacePanel::saveDocumentAs(){saveWithCompletion(true,[](bool){});}


//==============================================================================
// Inverse kinematics task panel. The draft is the edited task; the form is rebuilt from it, and every edit is
// read back into it. Solving and dragging only change the runtime pose; Save stores the definition (undoable).
namespace
{
const double kRadToDegUi = 180.0 / juce::MathConstants<double>::pi;
juce::String formatError(const djehuti::cad::kin::TargetReport& r)
{
    juce::StringArray parts;
    if (r.mode != "orientation") parts.add(juce::String(r.positionErrorMm, 4) + " mm");
    if (r.mode != "position") parts.add(juce::String(r.angleErrorRad * kRadToDegUi, 4) + " deg");
    return parts.joinIntoString(", ");
}
}

void CadWorkspacePanel::loadIkDraft(const juce::String& taskId)
{
    using namespace djehuti::cad;
    const auto& model = service->document().mechanicsData();
    const auto* stored = model.findIkTask(taskId);
    ikDraft = std::make_unique<CadIkTask>(stored != nullptr ? *stored : CadIkTask {});
    ikDocument = service->document().documentInstance();
    ikTargetIndex = 0; ikFormStale = true; ikDirty = stored == nullptr;
    if (stored != nullptr) return;
    // A new task starts with one pose target on the last instance at its current pose, so nothing moves until
    // the desired pose is changed.
    ikDraft->name = "IK task";
    if (!model.instances.empty())
    {
        CadIkTarget target;
        target.id = "draft-" + juce::Uuid().toDashedString().substring(0, 8);
        target.name = "Target 1";
        target.instanceId = model.instances.back().id;
        juce::String ignored;
        if (motionRuntime != nullptr) motionRuntime->captureTarget(target, ignored);
        ikDraft->targets.push_back(target);
    }
}

void CadWorkspacePanel::readIkForm()
{
    using namespace djehuti::cad;
    if (form == nullptr || task != Task::ik || ikDraft == nullptr || ikFormStale || form->control("ikName") == nullptr) return;
    const auto before = juce::JSON::toString(mech::ikTaskToJson(*ikDraft));
    auto& draft = *ikDraft;
    const auto& model = service->document().mechanicsData();
    draft.name = form->text("ikName");
    if (form->numberValid("ikPosTol")) draft.positionToleranceMm = form->number("ikPosTol");
    if (form->numberValid("ikAngTol")) draft.angleToleranceRad = form->number("ikAngTol") / kRadToDegUi;
    for (const auto& joint : model.joints)
    {
        if (form->control("adj:" + joint.id) == nullptr) continue;
        const bool on = form->toggle("adj:" + joint.id);
        if (on && !draft.adjustableJoints.contains(joint.id)) draft.adjustableJoints.add(joint.id);
        if (!on) draft.adjustableJoints.removeString(joint.id);
    }
    if (juce::isPositiveAndBelow(ikTargetIndex, (int) draft.targets.size()) && form->control("tName") != nullptr)
    {
        auto& t = draft.targets[(size_t) ikTargetIndex];
        t.name = form->text("tName");
        t.enabled = form->toggle("tEnabled");
        if (const auto i = form->choice("tInstance"); juce::isPositiveAndBelow(i, (int) model.instances.size())) t.instanceId = model.instances[(size_t) i].id;
        if (const auto i = form->choice("tReference"); i == 0) t.referenceInstance.clear(); else if (juce::isPositiveAndBelow(i - 1, (int) model.instances.size())) t.referenceInstance = model.instances[(size_t) i - 1].id;
        const juce::StringArray modes { "pose", "position", "orientation" };
        if (const auto i = form->choice("tMode"); juce::isPositiveAndBelow(i, 3)) t.mode = modes[i];
        auto readFrame = [&](const char* x, const char* y, const char* z, const char* rx, const char* ry, const char* rz, CadFrame& frame)
        {
            double ox = frame.x, oy = frame.y, oz = frame.z, ax = 0, ay = 0, az = 0;
            mech::eulerDegreesFromFrame(frame, ax, ay, az);
            const bool positionShown = form->rowVisible(x), rotationShown = form->rowVisible(rx);
            for (const auto* key : { x, y, z }) if (positionShown && !form->numberValid(key)) return;
            for (const auto* key : { rx, ry, rz }) if (rotationShown && !form->numberValid(key)) return;
            if (positionShown) { ox = form->number(x); oy = form->number(y); oz = form->number(z); }
            if (rotationShown) { ax = form->number(rx); ay = form->number(ry); az = form->number(rz); }
            if (!positionShown && !rotationShown) return;
            frame = mech::frameFromEulerDegrees(ox, oy, oz, ax, ay, az);
        };
        readFrame("tox", "toy", "toz", "trx", "try", "trz", t.toolFrame);
        // Only rewrite the desired frame when its shown numbers changed, so hidden components keep full precision.
        CadFrame edited = t.desired;
        readFrame("dx", "dy", "dz", "drx", "dry", "drz", edited);
        double ex = 0, ey = 0, ez = 0, cx = 0, cy = 0, cz = 0;
        mech::eulerDegreesFromFrame(edited, ex, ey, ez); mech::eulerDegreesFromFrame(t.desired, cx, cy, cz);
        auto shown = [](double v) { return juce::String(v, 4).trimCharactersAtEnd("0").trimCharactersAtEnd(".").getDoubleValue(); };
        const bool changed = shown(edited.x) != shown(t.desired.x) || shown(edited.y) != shown(t.desired.y) || shown(edited.z) != shown(t.desired.z)
                          || shown(ex) != shown(cx) || shown(ey) != shown(cy) || shown(ez) != shown(cz);
        if (changed) t.desired = edited;
    }
    ikDragEnabled = form->toggle("ikDrag");
    const juce::StringArray planes { "XY", "XZ", "YZ" };
    if (const auto i = form->choice("ikPlane"); juce::isPositiveAndBelow(i, 3)) ikDragPlane = planes[i];
    if (juce::JSON::toString(mech::ikTaskToJson(draft)) != before) ikDirty = true;
    showIkMarkers();
}

// Markers follow the draft; the drag handle is the edited target's desired point.
void CadWorkspacePanel::showIkMarkers()
{
    const bool simulationOwns = motionRuntime != nullptr && motionRuntime->driver() == djehuti::cad::CadMotionRuntime::Driver::simulation;
    modelView.setTargetDragEnabled(task == Task::ik && ikDragEnabled && !simulationOwns);
    if (motionRuntime == nullptr || task != Task::ik || ikDraft == nullptr) return;
    const auto dragTarget = ikDragEnabled && juce::isPositiveAndBelow(ikTargetIndex, (int) ikDraft->targets.size()) ? ikDraft->targets[(size_t) ikTargetIndex].id : juce::String();
    motionRuntime->setIkDisplay(ikDraft.get(), dragTarget, ikDragPlane);
    ikMarkersShown = true;
}

void CadWorkspacePanel::addIkPanel(juce::String& title, juce::String& instruction, juce::String& accept, bool& showAccept, bool& showCancel)
{
    using namespace djehuti;
    if (ikDraft == nullptr) loadIkDraft({});
    auto& draft = *ikDraft;
    const auto& model = service->document().mechanicsData();
    const auto async = [this](std::function<void(CadWorkspacePanel&)> fn) { return [this, fn] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), fn] { if (safe != nullptr) fn(*safe); }); }; };
    const bool simulationOwns = motionRuntime != nullptr && motionRuntime->driver() == cad::CadMotionRuntime::Driver::simulation;
    title = "Inverse Kinematics";
    instruction = "Choose the driver joints the solve may move and the endpoint targets, then Solve. A pose is shown only if the mechanism and every target hold.";
    accept = draft.id.isEmpty() ? "Save Task" : "Save Changes"; showAccept = true; showCancel = true;

    form->addHeader("Task");
    juce::StringArray taskNames { "New task" };
    int selectedTask = 0;
    for (size_t i = 0; i < model.ikTasks.size(); ++i) { taskNames.add(model.ikTasks[i].name); if (model.ikTasks[i].id == draft.id) selectedTask = (int) i + 1; }
    auto& taskBox = form->addChoice("ikTask", "Task", taskNames, selectedTask, "Saved IK tasks of this document, or a new task.");
    // The handlers below rebuild the form, which deletes the drop-down that is calling them, so the rebuild is
    // deferred until the drop-down's callback has returned.
    taskBox.onChange = async([](CadWorkspacePanel& p)
    {
        if (p.form == nullptr || p.task != Task::ik) return;
        const auto index = p.form->choice("ikTask");
        const auto& tasks = p.service->document().mechanicsData().ikTasks;
        p.loadIkDraft(index > 0 && index <= (int) tasks.size() ? tasks[(size_t) index - 1].id : juce::String());
        p.rebuildTaskPanel(false); p.showIkMarkers();
    });
    form->addText("ikName", "Name", draft.name, "Task name shown in the Assembly tree.");
    form->addNote({}, draft.id.isEmpty() ? juce::String("Not saved yet.") : "id " + draft.id + (ikDirty ? "  |  unsaved changes" : "  |  saved"), 1);
    if (simulationOwns)
        form->addNote({}, "DEWB drives the mechanism through the motion link. Its driver coordinates stay prescribed, so local solving and dragging are off; the task can still be edited and saved.", 3);

    form->addHeader("Adjustable joints");
    juce::StringArray others;
    for (const auto& joint : model.joints)
    {
        if (joint.type == "fixed") continue;
        const bool listed = draft.adjustableJoints.contains(joint.id);
        if (joint.role == "driver" || listed)
            form->addToggle("adj:" + joint.id, joint.name + "  (" + joint.type + (joint.role != "driver" ? ", " + joint.role + " - not adjustable" : juce::String()) + (joint.enforceLimits ? ", hard bounds" : juce::String()) + ")", listed,
                            "Let this solve move this driver. Unselected drivers keep their current value; saved roles never change.");
        else others.add(joint.name + " (" + joint.role + ")");
    }
    if (!others.isEmpty()) form->addNote({}, "Follow the mechanism or stay locked: " + others.joinIntoString(", "), 2);

    form->addHeader("Tolerances");
    form->addNumber("ikPosTol", "Position", draft.positionToleranceMm, "mm", "Largest accepted distance between the endpoint and its desired position.");
    form->addNumber("ikAngTol", "Angle", draft.angleToleranceRad * kRadToDegUi, "deg", "Largest accepted rotation between the endpoint frame and its desired orientation.");

    form->addHeader("Targets");
    if (!draft.targets.empty())
    {
        juce::StringArray names;
        for (const auto& t : draft.targets) names.add(t.name + (t.enabled ? juce::String() : juce::String(" (off)")));
        ikTargetIndex = juce::jlimit(0, (int) draft.targets.size() - 1, ikTargetIndex);
        auto& targetBox = form->addChoice("ikTarget", "Edit target", names, ikTargetIndex, "Target whose fields are shown below.");
        targetBox.onChange = async([](CadWorkspacePanel& p)
        {
            if (p.form == nullptr || p.task != Task::ik) return;
            p.readIkForm(); p.ikTargetIndex = p.form->choice("ikTarget"); p.ikFormStale = true; p.rebuildTaskPanel(false); p.showIkMarkers();
        });
    }
    form->addButton("ikAddTarget", "Add target", async([](CadWorkspacePanel& p)
    {
        p.readIkForm();
        cad::CadIkTarget t;
        t.id = "draft-" + juce::Uuid().toDashedString().substring(0, 8);
        t.name = "Target " + juce::String((int) p.ikDraft->targets.size() + 1);
        const auto& instances = p.service->document().mechanicsData().instances;
        if (!instances.empty()) t.instanceId = instances.back().id;
        juce::String ignored;
        if (p.motionRuntime != nullptr) p.motionRuntime->captureTarget(t, ignored);
        p.ikDraft->targets.push_back(t);
        p.ikTargetIndex = (int) p.ikDraft->targets.size() - 1; p.ikDirty = true; p.ikFormStale = true;
        p.rebuildTaskPanel(false); p.showIkMarkers();
    }), "Add an endpoint target at the endpoint's current pose.");
    if (juce::isPositiveAndBelow(ikTargetIndex, (int) draft.targets.size()))
    {
        const auto& t = draft.targets[(size_t) ikTargetIndex];
        juce::StringArray instanceNames, referenceNames { "World" };
        int instanceIndex = -1, referenceIndex = 0;
        for (size_t i = 0; i < model.instances.size(); ++i)
        {
            instanceNames.add(model.instances[i].name); referenceNames.add(model.instances[i].name);
            if (model.instances[i].id == t.instanceId) instanceIndex = (int) i;
            if (model.instances[i].id == t.referenceInstance) referenceIndex = (int) i + 1;
        }
        form->addText("tName", "Name", t.name, "Target name.");
        form->addToggle("tEnabled", "Enabled", t.enabled, "Disabled targets are kept but not solved.");
        auto& instanceBox = form->addChoice("tInstance", "Endpoint on", instanceNames, instanceIndex, "Instance that carries the endpoint (you can also click it in the model view).");
        auto& referenceBox = form->addChoice("tReference", "Reference", referenceNames, referenceIndex, "Frame the desired pose is expressed in: the world or another instance (evaluated in the same configuration).");
        auto& modeBox = form->addChoice("tMode", "Mode", { "Full pose", "Position only", "Orientation only" }, t.mode == "position" ? 1 : t.mode == "orientation" ? 2 : 0, "Which part of the endpoint pose must match.");
        for (auto* box : { &instanceBox, &referenceBox, &modeBox })
            box->onChange = async([](CadWorkspacePanel& p) { if (p.form == nullptr || p.task != Task::ik) return; p.readIkForm(); p.rebuildTaskPanel(false); p.showIkMarkers(); });
        double rx = 0, ry = 0, rz = 0;
        cad::mech::eulerDegreesFromFrame(t.toolFrame, rx, ry, rz);
        form->addHeader("Tool frame on the endpoint instance");
        form->addNumber("tox", "Origin X", t.toolFrame.x, "mm", "Endpoint origin in the instance frame (an engineering frame, not the body centre).");
        form->addNumber("toy", "Origin Y", t.toolFrame.y, "mm", "Endpoint origin in the instance frame.");
        form->addNumber("toz", "Origin Z", t.toolFrame.z, "mm", "Endpoint origin in the instance frame.");
        form->addNumber("trx", "Rotate X", rx, "deg", "Endpoint orientation in the instance frame (extrinsic X, Y, Z).");
        form->addNumber("try", "Rotate Y", ry, "deg", "Endpoint orientation in the instance frame.");
        form->addNumber("trz", "Rotate Z", rz, "deg", "Endpoint orientation in the instance frame.");
        cad::mech::eulerDegreesFromFrame(t.desired, rx, ry, rz);
        form->addHeader("Desired pose in " + referenceNames[referenceIndex]);
        form->addNumber("dx", "X", t.desired.x, "mm", "Desired endpoint position in the reference frame.");
        form->addNumber("dy", "Y", t.desired.y, "mm", "Desired endpoint position in the reference frame.");
        form->addNumber("dz", "Z", t.desired.z, "mm", "Desired endpoint position in the reference frame.");
        form->addNumber("drx", "Rotate X", rx, "deg", "Desired endpoint orientation in the reference frame (extrinsic X, Y, Z).");
        form->addNumber("dry", "Rotate Y", ry, "deg", "Desired endpoint orientation in the reference frame.");
        form->addNumber("drz", "Rotate Z", rz, "deg", "Desired endpoint orientation in the reference frame.");
        for (const auto* key : { "dx", "dy", "dz" }) form->setRowVisible(key, t.mode != "orientation");
        for (const auto* key : { "drx", "dry", "drz" }) form->setRowVisible(key, t.mode != "position");
        form->addButton("ikCapture", "Capture Current Pose", async([](CadWorkspacePanel& p) { p.captureIkTarget(); }), "Set the desired pose to where the endpoint is now. Nothing moves.");
        form->addButton("ikRemoveTarget", "Remove this target", async([](CadWorkspacePanel& p)
        {
            p.readIkForm();
            p.ikDraft->targets.erase(p.ikDraft->targets.begin() + p.ikTargetIndex);
            p.ikTargetIndex = juce::jmax(0, p.ikTargetIndex - 1); p.ikDirty = true; p.ikFormStale = true;
            p.rebuildTaskPanel(false); p.showIkMarkers();
        }), "Remove this target from the task.");
    }

    form->addHeader("Drag target");
    form->addToggle("ikDrag", "Drag the target handle in the model view", ikDragEnabled, "When on, pressing the yellow diamond drags the desired position on the blue plane; elsewhere the view orbits as usual.");
    form->addChoice("ikPlane", "Drag plane", { "XY", "XZ", "YZ" }, ikDragPlane == "XZ" ? 1 : ikDragPlane == "YZ" ? 2 : 0, "Plane of the target's reference frame, through the desired point, that the handle moves in.");

    form->addHeader("Solve");
    form->addButton("ikSolve", simulationOwns ? "Solve (DEWB is driving)" : "Solve", async([](CadWorkspacePanel& p) { p.solveIkDraft(); }), "Solve the selected drivers from the current pose. The document is not changed.");
    form->addButton("ikReset", "Reset Preview", async([](CadWorkspacePanel& p) { p.previewJoint(true); }), "Return every driver to its reference coordinate (runtime only).");
    if (draft.id.isNotEmpty())
    {
        const auto id = draft.id;
        form->addButton("ikDelete", "Delete task", async([id](CadWorkspacePanel& p)
        {
            juce::String e;
            if (!p.service->removeIkTask(id, e)) { p.showError(e); return; }
            p.ikDraft.reset(); p.ikDirty = false;
            p.refreshFromDocument(true); p.selectFeature({});
            p.setMessage("IK task deleted. Undo restores it.", 0);
        }), "Delete this saved task (undoable).");
    }

    // Result: the last solve (accepted, or a rejected candidate) and the errors of the pose actually shown.
    form->addHeader("Result");
    juce::String text;
    int lines = 1;
    if (motionRuntime != nullptr && motionRuntime->hasIkResult() && motionRuntime->lastIkTaskId() == draft.id)
    {
        const auto& r = motionRuntime->lastIkResult();
        text << (r.valid ? "Solved and shown: " : "Not applied: ") << cad::kin::statusName(r.status) << ". " << r.message;
        lines += 3;
        if (!r.valid && !r.targets.empty())
        {
            text << "\n" << (r.candidateConsistent ? "Rejected candidate (closest consistent configuration found):" : "Rejected candidate:");
            for (const auto& t : r.targets) { text << "\n  " << t.name << ": " << formatError(t) << (t.reached ? "  (within tolerance)" : "  (outside tolerance)"); ++lines; }
            ++lines;
        }
        if (!r.limitedJoints.isEmpty()) { text << "\nAt hard bounds: " << r.limitedJoints.joinIntoString(", "); ++lines; }
        if (r.valid && r.freeCoordinates > 0) { text << "\nRemaining freedom: " << r.freeJoints.joinIntoString(", "); ++lines; }
    }
    else text << "Not solved in this session yet.";
    // Evaluate this panel's task, not whichever task the runtime displayed before this rebuild.
    const auto shown = motionRuntime != nullptr ? motionRuntime->shownTargetReports(draft) : std::vector<cad::kin::TargetReport> {};
    if (!shown.empty())
    {
        text << "\nShown pose:";
        for (const auto& t : shown) { text << "\n  " << t.name << ": " << formatError(t) << (t.reached ? "  reached" : "  not reached"); ++lines; }
        ++lines;
    }
    form->addNote("ikResult", text, juce::jlimit(2, 14, lines + 1));
    ikFormStale = false;
    showIkMarkers();
}

void CadWorkspacePanel::validateIkPanel(juce::String& problem, int& severity)
{
    readIkForm();
    if (ikDraft == nullptr) return;
    for (const auto* key : { "ikPosTol", "ikAngTol", "tox", "toy", "toz", "trx", "try", "trz", "dx", "dy", "dz", "drx", "dry", "drz" })
        if (problem.isEmpty() && form->control(key) != nullptr && form->rowVisible(key) && !form->numberValid(key)) { problem = "IK values must be numbers."; severity = 2; }
    if (problem.isEmpty() && ikDraft->name.trim().isEmpty()) { problem = "Name the task."; severity = 2; }
    juce::String error;
    if (problem.isEmpty() && !djehuti::cad::mech::validateIkTask(service->document().mechanicsData(), *ikDraft, error, false)) { problem = error; severity = 2; }
    if (problem.isEmpty() && ikDraft->adjustableJoints.isEmpty()) problem = "Select the driver joints the solve may adjust.";
    if (problem.isEmpty() && ikDraft->targets.empty()) problem = "Add a target.";
}

void CadWorkspacePanel::captureIkTarget()
{
    readIkForm();
    if (ikDraft == nullptr || motionRuntime == nullptr || !juce::isPositiveAndBelow(ikTargetIndex, (int) ikDraft->targets.size())) return;
    juce::String e;
    if (!motionRuntime->captureTarget(ikDraft->targets[(size_t) ikTargetIndex], e)) { showError(e); return; }
    ikDirty = true; ikFormStale = true;
    rebuildTaskPanel(false);
    setMessage("Desired pose set to the current endpoint pose. Nothing moved.", 0);
}

void CadWorkspacePanel::solveIkDraft()
{
    readIkForm();
    if (ikDraft == nullptr || motionRuntime == nullptr) return;
    juce::String error;
    if (!motionRuntime->requestIkAsync(*ikDraft, error, 2000.0)) { showError(error); return; }
    ikSolvePending = true;
    setMessage("Solving the IK task. The document is unchanged; the Result section will show the outcome.", 0);
}

bool CadWorkspacePanel::saveIkDraft()
{
    readIkForm();
    if (ikDraft == nullptr) return false;
    auto toSave = *ikDraft;
    for (auto& t : toSave.targets) if (t.id.startsWith("draft-")) t.id.clear();   // the document assigns stable ids
    juce::String e, id;
    const bool creating = toSave.id.isEmpty();
    if (!(creating ? service->createIkTask(toSave, id, e) : service->updateIkTask(toSave.id, toSave, e))) { showError(e); return false; }
    const auto savedId = creating ? id : toSave.id;
    ikDirty = false;
    refreshFromDocument(true);
    selectedId = savedId;
    loadIkDraft(savedId);
    syncTreeSelection();
    rebuildTaskPanel(false);
    setMessage(creating ? "IK task saved. Undo removes it." : "IK task updated. Undo restores the previous definition.", 0);
    return true;
}

// Dragging the handle moves the edited target's desired position within the drag plane and queues a solve;
// the worker keeps at most one active and one pending request.
void CadWorkspacePanel::ikTargetDragged(const juce::String& targetId, const std::array<float, 3>& point, bool finished)
{
    if (task != Task::ik || ikDraft == nullptr || motionRuntime == nullptr) return;
    for (auto& t : ikDraft->targets)
    {
        if (t.id != targetId) continue;
        gp_Trsf reference;
        if (t.referenceInstance.isNotEmpty())
        {
            // The reference frame of the shown pose: the same transforms the markers were drawn with.
            const auto reports = motionRuntime->shownTargetReports();
            for (const auto& r : reports) if (r.id == t.id) reference = r.desiredWorld.Multiplied(t.desired.toTrsf().Inverted());
        }
        const auto local = gp_Pnt(point[0], point[1], point[2]).Transformed(reference.Inverted());
        t.desired.x = local.X(); t.desired.y = local.Y(); t.desired.z = local.Z();
        ikDirty = true;
        if (form != nullptr)
            for (const auto& [key, value] : { std::pair<const char*, double> { "dx", local.X() }, { "dy", local.Y() }, { "dz", local.Z() } })
                if (auto* editor = dynamic_cast<juce::TextEditor*>(form->control(key))) editor->setText(juce::String(value, 4).trimCharactersAtEnd("0").trimCharactersAtEnd("."), false);
        showIkMarkers();
        juce::String e;
        if (!motionRuntime->requestIkAsync(*ikDraft, e)) showError(e);
        else { ikSolvePending = true; if (finished) setMessage("Target moved to " + juce::String(local.X(), 2) + ", " + juce::String(local.Y(), 2) + ", " + juce::String(local.Z(), 2) + " mm. Solving; the document is unchanged.", 0); }
        return;
    }
}

// Menus, Toolbox and view context actions use the same modeling handlers as before.
bool CadWorkspacePanel::executeUiCommand(const juce::String& command)
{
    if (!uiCommandEnabled(command)) return false;
    if(const auto method=surfaceCreationMethod(command);method.isNotEmpty()){startSurfaceCreation(method);return true;}
    if(command=="modifyToolbar"){modifyPalette->toggleVisible();return true;}
    if(command=="dockModifyToolbar"){modifyPalette->toggleDocked();return true;}
    if(command=="snapToolbar"){snapPalette->toggleVisible();return true;}
    if(command=="dockSnapToolbar"){snapPalette->toggleDocked();return true;}
    if(command=="references"){showReferenceControls();return true;}
    if(editingSketchId.isNotEmpty()&&juce::StringArray{"sketchBox","sketchCircleSelect","sketchFreehand","sketchMultiple","ellipse","sketchRotate","sketchMirror","sketchSplit","sketchPaste","sketchCopy","sketchPoint","sketchArc","sketchPolygon","sketchSlot","sketchSpline"}.contains(command))
    {if(command=="sketchCopy")return sketchCanvas->copySelection();setSketchTool(command=="sketchPoint"?"point":command=="sketchArc"?"arc":command=="sketchPolygon"?"polygon":command=="sketchSlot"?"slot":command=="sketchSpline"?"spline":command=="sketchBox"?"box_select":command=="sketchCircleSelect"?"circle_select":command=="sketchFreehand"?"freehand_select":command=="sketchMultiple"?"multi_select":command=="sketchRotate"?"rotate":command=="sketchMirror"?"mirror":command=="sketchSplit"?"split":command=="sketchPaste"?"paste":command);return true;}
    if(command=="deleteSketchEntities")return deleteSelectedSketchEntities();
    if(command=="selectionToolbox"){if(editingSketchId.isNotEmpty())selectionPalette->toggleVisible();else modelSelectionPalette->toggleVisible();return true;}
    if(command=="dockSelectionToolbox"){if(editingSketchId.isNotEmpty())selectionPalette->toggleDocked();else modelSelectionPalette->toggleDocked();return true;}
    if(command=="sketchToolbox"){sketchPalette->toggleVisible();return true;}
    if(command=="dockSketchToolbox"){sketchPalette->toggleDocked();return true;}
    if(command=="selectAll"||command=="clearSelection"){chooseAll(command=="clearSelection");return true;}
    if(command=="focusSelected"||command=="orbitSelected"){modelView.setFlyMode(false);if(!modelView.fitSelection())setMessage("Select an object to focus and establish its orbit centre.",1);return true;}
    if(command=="flyMode"){modelView.setFlyMode(!modelView.isFlyMode());modelView.grabKeyboardFocus();return true;}
    if(command=="orbitPoint"){modelView.chooseOrbitPoint();return true;}
    if(command=="showAllSketches"||command=="hideAllSketches"){showSketches(command=="showAllSketches");return true;}
    if(command=="hideSelected"||command=="showSelected"||command=="isolateSelected"||command=="showAllObjects"||command=="toggleSelectedVisibility")return applyVisibilityCommand(command);
    if (command == "pointer" || command == "boxSelect" || command == "circleSelect"||command=="multipleSelect")
    {
        if(selection&&(task==Task::fillet||task==Task::chamfer))selection->setMode(djehuti::cad::CadSelection::Mode::edge);
        if (selection != nullptr) selection->setTool(command == "pointer" ? djehuti::cad::CadSelection::Tool::pointer : command == "boxSelect" ? djehuti::cad::CadSelection::Tool::box : command=="multipleSelect"?djehuti::cad::CadSelection::Tool::multiple:djehuti::cad::CadSelection::Tool::circle);
        return true;
    }
    if(command=="cursor"){startTask(Task::cursor);return true;}
    if(command=="cursorPlace"){setCursorPlacing(editingSketchId.isNotEmpty()?sketchCanvas->tool()!="cursor":!modelView.isCursorPlacing());return true;}
    if(command=="cursorReset"){setCursor({0,0,0},"origin");setMessage("Cursor reset to the modeling origin.",0);return true;}
    if(command=="cursorToSelection"){juce::String note;if(cursorToSelection(note))setMessage(note,0);else showError(note);return true;}
    if(command=="referenceNew"){startTask(Task::reference,"new");return true;}
    if(command=="referenceTransform"){startTask(Task::referenceTransform);return true;}
    if(command=="gearPair"){startTask(Task::gearPair);return true;}
    if(command=="transform"||command=="transformLocal")
    {
        if(command=="transformLocal")transformLocal=!transformLocal;else transformTool=!transformTool;
        juce::String reason;if(transformTool&&(selectedId.isEmpty()||!manipulable(selectedId,reason)))setMessage(reason.isNotEmpty()?reason:"Move / Rotate: select a body or assembly component.",0);
        updateManipulator(true);updateToolbar();return true;
    }
    if(command.startsWith("view")&&juce::StringArray{"viewFront","viewBack","viewLeft","viewRight","viewTop","viewBottom","viewIsometric"}.contains(command))
    {modelView.setStandardView(command.substring(4).toLowerCase());wakeFrames();return true;}
    if(command=="insertComponent"){if(onOpenComponentLibrary)onOpenComponentLibrary();else setMessage("Open Window > Component Library to insert components.",0);return true;}
    if(djehuti::cad::isModelingType(command)){startTask(Task::modeling,command);return true;}
    if(djehuti::cad::isReplicationType(command)){startTask(Task::replication,command);return true;}
    if (command == "materials") { showMaterialsManager(); return true; }
    if (command == "layout") { if (onOpenLayout) onOpenLayout(); else setMessage("Open Window > Manufacturing Layout.", 0); return true; }
    if (command == "export") { showExportDialog(); return true; }
    if (command == "interference") { checkInterference(false); return true; }
    if (command == "clearInterference") { clearInterference(); return true; }
    const std::pair<const char*,juce::TextButton*> commands[] = {
        {"undo",&undoButton},{"redo",&redoButton},{"sketch",&sketchButton},{"box",&boxButton},{"cylinder",&cylinderButton},
        {"lathe",&latheButton},{"revolve",&revolveButton},{"extrude",&extrudeButton},{"cut",&cutButton},{"hole",&holeButton},{"chamfer",&chamferButton},{"fillet",&filletButton},{"subtract",&subtractButton},{"union",&unionButton},{"intersect",&intersectButton},
        {"sketchSelect",&selectToolButton},{"line",&lineButton},{"rectangle",&rectangleButton},{"circle",&circleButton},{"curve",&curveButton},{"constrain",&constrainButton},
        {"fitSketch",&fitSketchButton},{"finishSketch",&finishSketchButton},{"instance",&instanceButton},{"joint",&jointButton},{"coupling",&couplingButton},
        {"link",&linkButton},{"ik",&ikButton},{"fit",&fitButton},{"reset",&resetViewButton},{"views",&viewsButton},
        {"bodyMode",&bodyModeButton},{"faceMode",&faceModeButton},{"edgeMode",&edgeModeButton}
    };
    for (const auto& entry : commands) if (command == entry.first) { if (entry.second->onClick) entry.second->onClick(); return true; }
    return false;
}
bool CadWorkspacePanel::uiCommandEnabled(const juce::String& command) const
{
    const bool sketch = editingSketchId.isNotEmpty();
    if(surfaceCreationMethod(command).isNotEmpty())return !sketch;
    if(juce::StringArray{"sketchBox","sketchCircleSelect","sketchFreehand","sketchMultiple","ellipse","sketchRotate","sketchMirror","sketchSplit","sketchPaste","sketchCopy","sketchPoint","sketchArc","sketchPolygon","sketchSlot","sketchSpline"}.contains(command))return sketch;
    if(command=="deleteSketchEntities")return sketch&&sketchEntityId.isNotEmpty();
    if(command=="dockSketchToolbox"||command=="references")return sketch;
    if(command=="hideSelected"||command=="showSelected"||command=="isolateSelected"||command=="toggleSelectedVisibility")return !sketch&&!visibilityTargets().isEmpty();
    if(command=="showAllObjects"){if(sketch)return false;for(const auto& f:service->document().features())if(!f.visible)return true;return false;}
    if(juce::StringArray{"extrude","revolve","lathe","cut","fillet","chamfer","hole","subtract","union","intersect"}.contains(command))return !sketch;
    if(command=="cursor"||command=="cursorPlace"||command=="cursorReset"||command=="cursorToSelection"||command=="referenceNew")return true;
    if(command=="referenceTransform")return !sketch;
    if(command=="gearPair"||command=="transform"||command=="transformLocal"||command=="insertComponent"||command.startsWith("view")||djehuti::cad::isModelingType(command)||djehuti::cad::isReplicationType(command))return !sketch;
    if (juce::StringArray{"sketchSelect","line","rectangle","circle","curve","constrain","fitSketch","finishSketch"}.contains(command)) return sketch;
    if (juce::StringArray{"bodyMode","faceMode","edgeMode","pointer","boxSelect","circleSelect","multipleSelect","selectAll","clearSelection","focusSelected","orbitSelected","flyMode","orbitPoint","interference","materials","layout"}.contains(command)) return !sketch;
    if (command == "clearInterference") return interferenceActive;
    return true;
}
bool CadWorkspacePanel::uiToolActive(const juce::String& command) const
{
    if(editingSketchId.isNotEmpty())
    {
        const std::pair<const char*,const char*> modes[]{{"sketchBox","box_select"},{"sketchCircleSelect","circle_select"},{"sketchFreehand","freehand_select"},{"sketchMultiple","multi_select"},{"sketchRotate","rotate"},{"sketchMirror","mirror"},{"sketchSplit","split"},{"sketchPaste","paste"},{"sketchPoint","point"},{"sketchArc","arc"},{"sketchPolygon","polygon"},{"sketchSlot","slot"},{"sketchSpline","spline"}};
        for(const auto& mode:modes)if(command==mode.first)return sketchCanvas->tool()==mode.second;
    }

    if(selection&&editingSketchId.isEmpty()){
        if(command=="pointer"||command=="boxSelect"||command=="circleSelect"||command=="multipleSelect")return selection->tool()==(command=="pointer"?djehuti::cad::CadSelection::Tool::pointer:command=="boxSelect"?djehuti::cad::CadSelection::Tool::box:command=="circleSelect"?djehuti::cad::CadSelection::Tool::circle:djehuti::cad::CadSelection::Tool::multiple);
        if(command=="bodyMode"||command=="faceMode"||command=="edgeMode")return selection->mode()==(command=="bodyMode"?djehuti::cad::CadSelection::Mode::body:command=="faceMode"?djehuti::cad::CadSelection::Mode::face:djehuti::cad::CadSelection::Mode::edge);
    }
    if(command=="gearPair")return task==Task::gearPair;
    if(command=="transform")return transformTool;
    if(const auto method=surfaceCreationMethod(command);method.isNotEmpty())return task==Task::modeling&&modelingKind=="surface"&&modelingSettings["method"].toString()==method;
    if(command=="cursor")return task==Task::cursor;
    if(command=="cursorPlace")return editingSketchId.isNotEmpty()?sketchCanvas->tool()=="cursor":modelView.isCursorPlacing();
    if(command=="transformLocal")return transformLocal;
    if(djehuti::cad::isModelingType(command))return task==Task::modeling&&modelingKind==command;
    if(djehuti::cad::isReplicationType(command))return task==Task::replication&&replicationKind==command;
    if (editingSketchId.isNotEmpty()) return command == (sketchCanvas->tool() == "select" ? juce::String("sketchSelect") : sketchCanvas->tool());
    if(command=="extrude")return task==Task::extrude;if(command=="revolve")return task==Task::revolve;if(command=="lathe")return task==Task::lathe;
    if(command=="cut")return task==Task::cut;if(command=="fillet")return task==Task::fillet;if(command=="chamfer")return task==Task::chamfer;if(command=="hole")return task==Task::hole;
    if(juce::StringArray{"subtract","union","intersect"}.contains(command))return task==Task::boolean&&booleanKind==command;
    if (selection == nullptr) return false;
    using Sel = djehuti::cad::CadSelection;
    if (command == "pointer") return selection->tool() == Sel::Tool::pointer;
    if (command == "boxSelect") return selection->tool() == Sel::Tool::box;
    if (command == "circleSelect") return selection->tool() == Sel::Tool::circle;
    if (command == "bodyMode") return selection->mode() == Sel::Mode::body;
    if (command == "faceMode") return selection->mode() == Sel::Mode::face;
    if (command == "edgeMode") return selection->mode() == Sel::Mode::edge;
    return false;
}

void CadWorkspacePanel::viewContextCommand(const juce::String& command,const djehuti::cad::CadPick& pick)
{
    if((task==Task::fillet||task==Task::chamfer)&&(command=="inspect"||command=="inspectRegion"))return;
    if(task==Task::modeling&&(command=="inspect"||command=="inspectRegion")){pickModeling(pick);return;}
    if(task==Task::replication&&(command=="inspect"||command=="inspectRegion")){pickReplication(pick);return;}
    if (command == "inspectRegion" && !pick.valid()) { selectFeature({}); return; }
    if (pick.valid())
    {
        if (selection != nullptr && command != "inspectRegion") selection->setSelected(pick);
        if (pick.face < 0 && pick.edge < 0) selectFeature(pick.drawId);
    }
    if (command == "inspect" || command == "inspectRegion") return;
    if (command == "hide" && pick.valid()) toggleVisibility(pick.drawId);
    else if (command == "delete" && pick.valid()) deleteFeature(pick.drawId);
    else executeUiCommand(command);
}


juce::var CadWorkspacePanel::automationState()
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    refreshFromDocument(); handleUpdateNowIfNeeded();
    const auto& document = service->document();
    auto* state = new juce::DynamicObject();
    state->setProperty("symmetry",service->document().sketchSymmetryState(editingSketchId));
    state->setProperty("cursor",cursorState());state->setProperty("marker",markerState());state->setProperty("manipulator",modelView.manipulatorState());state->setProperty("transformTool",transformTool);{int shownPalettes=0;for(juce::Component* t:{(juce::Component*)modifyPalette.get(),(juce::Component*)snapPalette.get(),(juce::Component*)modelSelectionPalette.get(),(juce::Component*)selectionPalette.get(),(juce::Component*)sketchPalette.get()})if(t!=nullptr&&t->isVisible())++shownPalettes;state->setProperty("toolbarsOnScreen",shownPalettes);}state->setProperty("modifyToolbar",modifyPalette->state());state->setProperty("snapToolbar",snapPalette->state());state->setProperty("snapping",snapPreferences->state());state->setProperty("references",referenceState());
    state->setProperty("modelingPreview",modelingPreviewActive);
    state->setProperty("replicationPreview",replicationPreviewActive);
    state->setProperty("chamferPreview",chamferPreviewActive);
    state->setProperty("documentRevision", (juce::int64)document.revision());
    state->setProperty("documentInstance", (juce::int64)document.documentInstance());
    state->setProperty("modified", document.modified()); state->setProperty("file", document.file().getFullPathName());
    state->setProperty("showing", isShowing()); state->setProperty("mode", editingSketchId.isEmpty() ? "model" : "sketch");
    state->setProperty("task", taskTitle.getText()); state->setProperty("instruction", taskInstruction.getText());
    state->setProperty("message", messageLabel.getText()); state->setProperty("selected", selectedId);
    state->setProperty("editingSketch", editingSketchId); state->setProperty("selectedEntity", sketchEntityId);state->setProperty("secondEntity",sketchSecondEntityId);{juce::Array<juce::var> selected;for(const auto& id:sketchSelection)selected.add(id);state->setProperty("selectedEntities",selected);}state->setProperty("sketchToolbox",sketchPalette->state());state->setProperty("selectionToolbox",selectionPalette->state());state->setProperty("modelSelectionToolbox",modelSelectionPalette->state());
    state->setProperty("profile", profileId); state->setProperty("target", targetId); state->setProperty("tool", toolId);
    state->setProperty("fields", form ? form->describe() : juce::var());
    state->setProperty("applyLabel", acceptButton.getButtonText()); state->setProperty("canApply", acceptButton.isVisible() && acceptButton.isEnabled());
    state->setProperty("canCancel", cancelButton.isVisible() && cancelButton.isEnabled());
    state->setProperty("camera", modelView.cameraState()); state->setProperty("guides", modelView.viewState());
    state->setProperty("renderStatus", modelView.diagnostics()); state->setProperty("gesture", sketchCanvas->gestureState());
    {   // which component has keyboard focus (diagnostics for keyboard routing)
        const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        state->setProperty("keyboardFocus", focused == nullptr ? juce::String("none") : focused == sketchCanvas.get() ? juce::String("sketchCanvas") : focused == this ? juce::String("cadWorkspace")
                                            : isParentOf(focused) ? juce::String("inside cadWorkspace: ") + typeid(*focused).name() : juce::String("outside cadWorkspace: ") + typeid(*focused).name());
    }
    juce::Array<juce::var> commands;
    for (const auto& name : juce::StringArray{"undo","redo","sketch","box","cylinder","extrude","revolve","lathe","chamfer","hole","mirror","linearPattern","circularPattern","sweep","loft","mill","gear","gearPair","transform","transformLocal","insertComponent","cursor","cursorPlace","cursorReset","cursorToSelection","referenceNew","referenceTransform","viewFront","viewBack","viewLeft","viewRight","viewTop","viewBottom","viewIsometric","surfacePlanar","surfaceExtrude","surfaceRevolve","surfaceRuled","surface","surface_trim","surface_extend","surface_split","surface_sew","surface_solidify","surface_thicken","surface_offset","surface_hollow","cut","subtract","union","intersect","sketchSelect","line","rectangle","circle","curve","constrain","fitSketch","finishSketch","instance","joint","coupling","link","ik","fit","reset","views","pointer","boxSelect","circleSelect","bodyMode","faceMode","edgeMode","interference","clearInterference","materials","deleteSketchEntities","sketchToolbox","dockSketchToolbox","selectionToolbox","dockSelectionToolbox","selectAll","clearSelection","multipleSelect","focusSelected","flyMode","orbitPoint","showAllSketches","hideAllSketches","modifyToolbar","dockModifyToolbar","snapToolbar","dockSnapToolbar","references"})
    { auto* c = new juce::DynamicObject(); c->setProperty("name", name); c->setProperty("enabled", uiCommandEnabled(name)); c->setProperty("active", uiToolActive(name)); commands.add(c); }
    state->setProperty("commands", commands);
    juce::Array<juce::var> features;
    for (const auto& f : document.features())
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", f.id); o->setProperty("name", f.name); o->setProperty("type", f.type); o->setProperty("visible", f.visible);
        o->setProperty("width", f.width); o->setProperty("depth", f.depth); o->setProperty("height", f.height); o->setProperty("radius", f.radius);
        o->setProperty("x", f.x); o->setProperty("y", f.y); o->setProperty("z", f.z);
        if(djehuti::cad::isModelingType(f.type))o->setProperty("parameters",f.modeling);
        if(djehuti::cad::isReplicationType(f.type))o->setProperty("parameters",f.replication);
        if(f.type=="hole"){auto p=djehuti::cad::holeParametersToJson(f.hole);p.getDynamicObject()->setProperty("target",f.targetFeatureId);o->setProperty("parameters",p);}
        if(f.type=="chamfer"){auto* a=new juce::DynamicObject();a->setProperty("action","get");a->setProperty("id",f.id);o->setProperty("parameters",service->chamferCommand(a)["parameters"]);}
        if (f.type == "revolve")
        { auto p = djehuti::cad::revolveParametersToJson(f.revolve); p.getDynamicObject()->setProperty("sketch", f.sketchId); o->setProperty("parameters", p); if(f.lathe)o->setProperty("workflow","lathe"); }
        if (const auto* sketch = document.findSketch(f.id))
        {
            o->setProperty("plane", sketch->plane); o->setProperty("offset", sketch->offset);
            juce::Array<juce::var> entities;
            for (const auto& e : sketch->entities)
            { auto* item = new juce::DynamicObject(); item->setProperty("id", e.id); item->setProperty("type", e.type);item->setProperty("construction",e.construction);item->setProperty("mirrorOwner",e.mirrorOwner); item->setProperty("x1",e.x1); item->setProperty("y1",e.y1); item->setProperty("x2",e.x2); item->setProperty("y2",e.y2); item->setProperty("radius",e.radius);
              const auto row=entityTreeItems.find(f.id+"/"+e.id);item->setProperty("treeSelected",row!=entityTreeItems.end()&&row->second->isSelected());item->setProperty("treeName",friendlyEntity(e.id));
              if (e.type == "bezier") { item->setProperty("cx1",e.cx1); item->setProperty("cy1",e.cy1); item->setProperty("cx2",e.cx2); item->setProperty("cy2",e.cy2); }
              entities.add(item); }
            o->setProperty("entities", entities);
        }
        features.add(o);
    }
    state->setProperty("features", features);
    return state;
}

juce::var CadWorkspacePanel::automation(const juce::var& args)
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    const juce::ScopedValueSetter<bool> executing(automationInProgress, true);
    refreshFromDocument(); handleUpdateNowIfNeeded();
    juce::String error;
    const auto action = args.getProperty("action", "state").toString();
    if(juce::StringArray{"selectionToolbox","sketchToolbox","symmetry","toolbar","snapping","references","snap"}.contains(action)){commandMessage.clear();commandSeverity=0;}
    if (!args.isObject()) error = "Arguments must be an object.";
    else if (action == "state") {}
    else if (action == "command")
    {
        commandMessage.clear(); commandSeverity = 0;
        if (!executeUiCommand(args.getProperty("command", "").toString())) error = "Unknown or unavailable command.";
    }
    else if(action=="symmetry"){if(args.hasProperty("value"))symmetryOperation(args["value"]);}
    else if(action=="toolbar")
    {
        auto* palette=args["field"].toString()=="modify"?modifyPalette.get():args["field"].toString()=="snap"?snapPalette.get():args["field"].toString()=="selection"?modelSelectionPalette.get():nullptr;
        if(!palette)error="Choose modify, snap or selection toolbar.";
        else if(args.hasProperty("value"))palette->configure(args["value"],error);
        else if(args.hasProperty("command")&&!palette->invoke(args["command"].toString()))error="Toolbar command is absent or disabled.";
    }
    else if(action=="snapping"){if(args.hasProperty("value"))snapPreferences->configure(args["value"],error);sketchCanvas->referencesChanged();updateFloatingTools();}
    else if(action=="references"){if(args.hasProperty("value"))configureReferences(args["value"],error);}
    else if(action=="snap")
    {if(editingSketchId.isEmpty())error="Open a sketch to probe plane snapping.";else if(!(args["x"].isInt()||args["x"].isInt64()||args["x"].isDouble())||!(args["y"].isInt()||args["y"].isInt64()||args["y"].isDouble())||!std::isfinite((double)args["x"])||!std::isfinite((double)args["y"]))error="Snap coordinates must be finite numbers.";else sketchCanvas->probeSnap((double)args["x"],(double)args["y"]);}
    else if (action == "cursor") cursorCommand(args, error);
    else if (action == "set")
    {
        if (!form) error = "No task form is open.";
        else form->assign(args.getProperty("field", "").toString(), args.getProperty("value", {}), error);
    }
    else if (action == "click")
    {
        const auto key = args.getProperty("button", "").toString();
        juce::Button* button = key == "apply" ? &acceptButton : key == "cancel" ? &cancelButton : form ? dynamic_cast<juce::Button*>(form->control(key)) : nullptr;
        if (!button || !button->isEnabled() || !button->isVisible()) error = "Button is absent, hidden or disabled: " + key;
        else { auto click = button->onClick; commandMessage.clear(); commandSeverity = 0; if (click) click(); else error = "Button has no action."; }
    }
    else if (action == "select")
    {
        commandMessage.clear(); commandSeverity = 0;
        const auto id = args.getProperty("id", "").toString(), entity = args.getProperty("entity", "").toString();
        if (entity.isNotEmpty())
        {
            const auto* sketch = service->document().findSketch(id.isNotEmpty()?id:editingSketchId); bool found = false;
            if (sketch) for (const auto& e : sketch->entities) if (e.id == entity) found = true;
            if (!found) error = "Entity is not in the active sketch.";
            else if(id.isNotEmpty())sketchEntityClicked(id,entity,(bool)args.getProperty("second",false));
            else selectSketchEntity(entity, (bool)args.getProperty("second", false));
        }
        else if (id.isNotEmpty() && !service->document().find(id) && !isInstance(id) && !isJoint(id) && !isCoupling(id) && !isIkTask(id)) error = "Unknown model tree id.";
        else featureClicked(id);
    }
    else if(action=="sketchToolbox"&&args["operation"].toString()=="capture")
    {
        const auto path=args["path"].toString();
        if(editingSketchId.isEmpty()||!juce::File::isAbsolutePath(path))error="Open a sketch and provide an absolute PNG path.";
        else
        {
            const juce::File file(path);
            if(!file.hasFileExtension("png")||!file.getParentDirectory().isDirectory())error="Capture requires a PNG in an existing directory.";
            else if(file.existsAsFile()&&!(bool)args.getProperty("overwrite",false))error="Capture exists; explicitly set overwrite=true.";
            else if(auto stream=file.createOutputStream())
            {handleUpdateNowIfNeeded();stream->setPosition(0);stream->truncate();if(!juce::PNGImageFormat().writeImageToStream(createComponentSnapshot(getLocalBounds()),*stream))error="Unable to write sketch component capture.";}
            else error="Unable to open sketch capture file.";
        }
    }
    else if(action=="sketchToolbox"||action=="selectionToolbox")
    {
        auto value=args.getProperty("value",{});
        if(value.isObject())
        {
            auto* palette=action=="selectionToolbox"?selectionPalette.get():sketchPalette.get();
            auto next=palette->state();
            for(const auto* key:{"visible","docked","symmetryExpanded","collapsed"})if(value.hasProperty(key)){if(!value[key].isBool())error="Toolbox visibility/docking must be boolean.";else next.getDynamicObject()->setProperty(key,value[key]);}
            for(const auto* key:{"x","y"})if(value.hasProperty(key)){auto v=value[key];if(!(v.isDouble()||v.isInt()||v.isInt64())||!std::isfinite((double)v)||(double)v<0||(double)v>100000)error="Toolbox position must be finite and between 0 and 100000 pixels.";else next.getDynamicObject()->setProperty(key,(int)(double)v);}
            if(value.hasProperty("edge")){if(!juce::StringArray{"left","right","top","bottom"}.contains(value["edge"].toString()))error="Unknown toolbox docking edge.";else next.getDynamicObject()->setProperty("edge",value["edge"]);}
            if(error.isEmpty())palette->restore(next);
        }
        else if(!value.isVoid())error="Toolbox value must be an object.";
    }
    else if (action == "sketch")
    {
        if (editingSketchId.isEmpty()) error = "Open a sketch before drawing.";
        else { commandMessage.clear(); commandSeverity = 0; sketchCanvas->automateGesture(args, error); }
    }
    else if (action == "camera") { commandMessage.clear(); commandSeverity = 0; modelView.controlCamera(args, error); }
    else if (action == "presentation")
    {
        const auto shown = args["shown"], full = args.getProperty("value", {});
        if (!shown.isBool()) error = "Presentation needs shown true or false (value {fullScreen} is optional).";
        else if (!full.isVoid() && !(full.isObject() && (!full.hasProperty("fullScreen") || full["fullScreen"].isBool()))) error = "Presentation value must be {fullScreen: true|false}.";
        else { commandMessage.clear(); commandSeverity = 0; setPresentation((bool)shown, full.isObject() && (bool)full.getProperty("fullScreen", false), error); }
    }
    else if (action == "document")
    {
        commandMessage.clear(); commandSeverity = 0;
        const auto op = args.getProperty("operation", "").toString();
        const auto path = args.getProperty("path", "").toString();
        if ((op == "new" || op == "open") && service->document().modified() && !(bool)args.getProperty("discard", false)) error = "Save the modified document first, or explicitly set discard=true.";
        else if (op == "new") newDocument(true);
        else if (op == "open" || op == "save")
        {
            if (!juce::File::isAbsolutePath(path)) error = "An absolute document path is required.";
            else
            {
                const juce::File file(path);
                if (op == "save")
                {
                    if (!file.hasFileExtension("djo")) error = "Save native documents with a .djo extension.";
                    else if (file.existsAsFile() && !(bool)args.getProperty("overwrite", false)) error = "File exists; explicitly set overwrite=true.";
                    else if (service->save(file,error)) { service->document().setFile(file); service->document().markSaved(); }
                }
                else if (service->load(file,error))
                { editingSketchId.clear(); sketchCanvas->setVisible(false); modelView.setVisible(true); refreshFromDocument(true); selectFeature({}); modelView.fitAll(); }
            }
        }
        else error = "Document operation must be new, open or save.";
    }
    else error = "Unknown UI action.";
    handleUpdateNowIfNeeded();
    if (error.isEmpty() && commandSeverity == 2 && action != "state" && action != "set") error = commandMessage;
    if (error.isNotEmpty()) showError(error);
    auto* reply = new juce::DynamicObject(); reply->setProperty("ok", error.isEmpty()); if (error.isNotEmpty()) reply->setProperty("error", error);
    reply->setProperty("state", automationState()); wakeFrames(); repaint();
    return reply;
}

//==============================================================================
// Interference inspection: one shared operation for the Assembly menu, the toolbar command and automation.
juce::var CadWorkspacePanel::checkInterference(bool referencePose)
{
    if (motionRuntime != nullptr) motionRuntime->synchronize();   // the pose must belong to the current document state
    const auto pose = motionRuntime != nullptr ? motionRuntime->pose() : nullptr;
    const bool usePose = !referencePose && motionRuntime != nullptr;
    auto report = djehuti::cad::interference::check(service->document(), usePose ? &motionRuntime->shownInstanceWorld() : nullptr, pose != nullptr ? pose->serial : 0);
    if (usePose && pose != nullptr && (pose->documentRevision != service->document().revision() || pose->documentInstance != service->document().documentInstance()))
    { report = {}; report.pose = "shown"; report.error = "The mechanism pose does not match the current model yet (it may not be solved). Resolve the mechanism, then check again."; }
    if (!referencePose)
    {
        interferenceReport = report;
        interferenceActive = report.error.isEmpty();
        interferenceStale = false;
        std::vector<djehuti::cad::CadOverlayLine> lines;
        for (const auto& pair : report.interferences)
            for (const auto& s : pair.regionEdges) lines.push_back({ { s[0], s[1], s[2] }, { s[3], s[4], s[5] }, interferenceRegionArgb });
        modelView.setInspectionLines(std::move(lines));
        if (report.error.isNotEmpty()) showError("Interference check: " + report.error);
        else setMessage(!report.completed ? "Interference check incomplete: " + juce::String((int) report.failures.size()) + " pair(s) could not be evaluated."
                        : report.interferences.empty() ? "No interference: " + juce::String(report.components) + " components, no overlapping solid volume."
                        : juce::String((int) report.interferences.size()) + " interfering pair(s) found.", report.error.isNotEmpty() || !report.completed ? 2 : report.interferences.empty() ? 0 : 1);
        if (interferenceActive) { if (editingSketchId.isEmpty()) task = Task::interference; }
        rebuildTaskPanel(false);
        updateHighlights();
        wakeFrames();
    }
    return report.toVar();
}

void CadWorkspacePanel::clearInterference()
{
    interferenceActive = false; interferenceStale = false; interferenceReport = {};
    modelView.setInspectionLines({});
    if (task == Task::interference) task = Task::none;
    rebuildTaskPanel(false);
    updateHighlights();
    wakeFrames();
}

void CadWorkspacePanel::markInterferenceStale()
{
    interferenceStale = true;
    modelView.setInspectionLines({});
    updateHighlights();
    if (task == Task::interference) rebuildTaskPanel(true);
}

void CadWorkspacePanel::addInterferencePanel(juce::String& title, juce::String& instruction)
{
    const auto& r = interferenceReport;
    title = "Interference Check";
    instruction = "Solid overlap between assembly parts in the pose shown. Shared faces (contact) are not interference.";
    if (interferenceStale) form->addNote({}, "Out of date: the pose or the model changed after this check. Press Check again.", 2);
    form->addHeader("Result");
    juce::String summary = juce::String(r.components) + " components, " + juce::String(r.pairs) + " pairs (" + juce::String(r.candidatePairs) + " with overlapping bounds) at pose " + juce::String((juce::int64) r.poseSerial) + ".\n";
    summary += !r.completed ? "Incomplete: some pairs could not be evaluated."
             : r.interferences.empty() ? "No interference found." : juce::String((int) r.interferences.size()) + " interfering pair(s).";
    form->addNote({}, summary, 2);
    int index = 0;
    for (const auto& pair : r.interferences)
    {
        form->addHeader(pair.firstName + "  /  " + pair.secondName);
        form->addNote({}, "Common volume " + juce::String(pair.volumeMm3, 2) + " mm3" + (pair.detail.isNotEmpty() ? "\n" + pair.detail : juce::String()), pair.detail.isNotEmpty() ? 2 : 1);
        for (int side = 0; side < 2; ++side)
        {
            const auto id = side == 0 ? pair.firstId : pair.secondId;
            form->addButton("pair" + juce::String(index) + (side == 0 ? "a" : "b"), "Select " + (side == 0 ? pair.firstName : pair.secondName),
                            [this, id] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this), id] { if (safe != nullptr) { safe->selectedId = id; safe->updateHighlights(); } }); },
                            "Highlight this part (the check stays open).");
        }
        ++index;
    }
    for (const auto& pair : r.failures) form->addNote({}, pair.firstName + " / " + pair.secondName + ": " + pair.detail, 2);
    for (const auto& s : r.skipped) form->addNote({}, "Not inspected: " + s, 1);
    form->addHeader("Actions");
    form->addButton("recheck", "Check again", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->checkInterference(false); }); }, "Inspect the pose shown now.");
    form->addButton("clearInterference", "Clear", [this] { postUiAction([safe = juce::Component::SafePointer<CadWorkspacePanel>(this)] { if (safe != nullptr) safe->clearInterference(); }); }, "Remove the highlights and close the check.");
}

void CadWorkspacePanel::showMaterialsManager()
{
    if (materialsManager != nullptr) { materialsManager->toFront(true); return; }
    const auto* instance = service->document().mechanicsData().findInstance(selectedId);
    materialsManager = showCadMaterialsManager(service, instance ? instance->featureId : selectedId);
}

// Focused component/service checks. Mouse/key objects below invoke real callbacks;
// they are not native pointer interaction.
bool runSketchUsabilityCheck(juce::var& report)
{
    using namespace djehuti::cad;juce::Array<juce::var> checks;int failures=0;juce::String error;
    const auto check=[&](bool ok,const juce::String& name){auto* item=new juce::DynamicObject();item->setProperty("name",name);item->setProperty("ok",ok);checks.add(item);if(!ok)++failures;};
    const auto folder=juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-usability-check");folder.createDirectory();
    const auto json=[&](const std::shared_ptr<CadCommandService>& source){const auto file=folder.getChildFile("state.djc");source->document().exportJson(file,error);return file.loadFileAsString();};
    auto service=std::make_shared<CadCommandService>();CadWorkspacePanel panel(service);panel.setSize(1400,850);
    const auto call=[&](const juce::String& json){return panel.automation(juce::JSON::parse(json));};
    const auto draw=[&](double radius){call(R"({"action":"command","command":"circle"})");call(R"({"action":"sketch","phase":"begin","x":0,"y":0})");return call("{\"action\":\"sketch\",\"phase\":\"commit\",\"x\":"+juce::String(radius,9)+",\"y\":0}");};
    juce::String sketch;check(service->createSketch("XY",0,sketch,error),"Create XY sketch through the existing command");panel.refreshFromDocument(true);panel.enterSketch(sketch);
    check(panel.sketchPalette->isVisible()&&panel.sketchPalette->isDocked(),"Sketch toolbox appears automatically and docks within CAD");
    auto result=draw(50);auto state=result["state"];const auto first=state["selectedEntity"].toString();
    check((bool)result["ok"]&&first.isNotEmpty()&&state["task"].toString().startsWith("Circle"),"50 mm circle is automatically selected with immediate properties");
    check(panel.entityTreeItems.size()==1&&panel.entityTreeItems.at(sketch+"/"+first)->isSelected(),"Creation synchronizes the actual entity tree row");
    check(panel.form!=nullptr&&std::abs(panel.form->number("dimension")-50)<1e-8,"Radius and coordinates are exposed in the existing properties form");
    auto second=draw(30)["state"]["selectedEntity"].toString();auto third=draw(10)["state"]["selectedEntity"].toString();
    check(service->document().findSketch(sketch)->entities.size()==3&&panel.entityTreeItems.size()==3,"All three concentric circles exist in the expandable sketch tree");
    auto* sketchRow=panel.entityTreeItems.at(sketch+"/"+first)->getParentItem();sketchRow->setOpen(false);panel.refreshFromDocument(true);
    check(!panel.entityTreeItems.at(sketch+"/"+first)->getParentItem()->isOpen(),"Tree collapse survives a document refresh");
    const auto event=[&](juce::Component& component,juce::Point<float> position,int mods,juce::Point<float> down=juce::Point<float>())
    {return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),position,juce::ModifierKeys(mods),1,0,0,0,0,&component,&component,juce::Time::getCurrentTime(),down,juce::Time::getCurrentTime(),1,true);};
    {
        auto lines=std::make_shared<CadCommandService>();CadWorkspacePanel drawing(lines);drawing.setSize(1400,850);
        juce::String id;lines->createSketch("XY",0,id,error);drawing.refreshFromDocument(true);drawing.enterSketch(id);drawing.setSketchTool("line");
        auto& canvas=*drawing.sketchCanvas;
        const auto count=[&]{return lines->document().findSketch(id)->entities.size();};
        const auto click=[&](double x,double y){const auto p=canvas.toPoint(x,y);canvas.mouseDown(event(canvas,p,juce::ModifierKeys::leftButtonModifier));canvas.mouseUp(event(canvas,p,0));};
        const auto move=[&](double x,double y){canvas.mouseMove(event(canvas,canvas.toPoint(x,y),0));};
        check(!drawing.lineClickAndDrag&&drawing.form->control("lineInteraction"),"Click-click defaults and exposes a Sketch line preference");
        click(0,0);check(count()==0&&canvas.hasActiveGesture(),"First click and release starts preview without geometry");
        move(20,0);check(std::abs((double)canvas.gestureState()["x"]-20)<0.01&&count()==0,"Unpressed mouse movement updates snapped live preview");
        click(20,0);check(count()==1&&canvas.hasActiveGesture()&&canvas.tool()=="line","Second click commits once and continues line tool");
        click(20,20);click(0,20);click(0,0);
        const auto entities=lines->document().findSketch(id)->entities;
        bool joined=entities.size()==4;for(size_t i=1;i<entities.size();++i)joined=joined&&entities[i].x1==entities[i-1].x2&&entities[i].y1==entities[i-1].y2;
        check(joined&&entities.back().x2==entities.front().x1&&entities.back().y2==entities.front().y1,"Connected clicks create a precisely closed four-segment profile");
        click(0,0);check(count()==4,"Repeated endpoint click creates no zero length segment");
        move(-20,10);drawing.handleSketchKey(juce::KeyPress(juce::KeyPress::escapeKey));check(count()==4&&!canvas.hasActiveGesture()&&canvas.tool()=="line","Escape drops only preview and stays in Sketch Line");
        click(30,30);move(40,40);drawing.handleSketchKey(juce::KeyPress(juce::KeyPress::returnKey));check(count()==4&&!canvas.hasActiveGesture(),"Enter finishes without unintended geometry");
        check(lines->undo(error)&&count()==3&&lines->redo(error)&&count()==4,"Completed connected segments retain individual undo and redo");drawing.refreshFromDocument(true);
        const auto saved=folder.getChildFile("connected-lines.djc");CadCommandService reopened;
        check(lines->save(saved,error)&&reopened.load(saved,error)&&reopened.document().findSketch(id)->entities.size()==4,"Connected profile persists through existing save and load");
        drawing.setSketchTool("line");auto* choice=dynamic_cast<juce::ComboBox*>(drawing.form->control("lineInteraction"));choice->setSelectedItemIndex(1,juce::sendNotificationSync);
        check(drawing.lineClickAndDrag&&!canvas.hasActiveGesture(),"Preference control selects drag mode without adding geometry");
        {CadWorkspacePanel restored(lines);restored.restoreViewState(drawing.viewState());check(restored.lineClickAndDrag,"Drag preference round-trips through session settings");}
        const auto start=canvas.toPoint(40,40),end=canvas.toPoint(60,40);
        canvas.mouseDown(event(canvas,start,juce::ModifierKeys::leftButtonModifier));canvas.mouseDrag(event(canvas,end,juce::ModifierKeys::leftButtonModifier,start));check(count()==4,"Drag mode previews before release");canvas.mouseUp(event(canvas,end,0,start));
        check(count()==5&&!canvas.hasActiveGesture(),"Drag release commits one segment using legacy semantics");click(60,40);check(count()==5,"Stationary drag-mode click creates no geometry");
        drawing.setSketchTool("line");choice=dynamic_cast<juce::ComboBox*>(drawing.form->control("lineInteraction"));choice->setSelectedItemIndex(0,juce::sendNotificationSync);
        {CadWorkspacePanel restored(lines);restored.restoreViewState(drawing.viewState());check(!restored.lineClickAndDrag,"Click-click preference round-trips through session settings");}
        click(70,40);move(80,40);auto* finish=dynamic_cast<juce::TextButton*>(drawing.form->control("finishLineSequence"));finish->onClick();check(count()==5&&!canvas.hasActiveGesture(),"End sequence button keeps completed geometry");
        click(60.1,40.1);check(std::abs((double)canvas.gestureState()["startX"]-60)<0.01&&std::abs((double)canvas.gestureState()["startY"]-40)<0.01,"Click-click start snaps to an existing endpoint");
        canvas.mouseMove(event(canvas,canvas.toPoint(80,50),juce::ModifierKeys::shiftModifier));
        const auto guide=canvas.gestureState();check(std::abs(((double)guide["x"]-60)-((double)guide["y"]-40))<0.01,"Unpressed preview retains Shift direction guide");
        drawing.handleSketchKey(juce::KeyPress(juce::KeyPress::escapeKey));check(count()==5,"Guide cancellation leaves only committed segments");

    }
    panel.entityTreeItems.at(sketch+"/"+first)->itemClicked(event(panel.tree,{},juce::ModifierKeys::leftButtonModifier));panel.handleUpdateNowIfNeeded();
    check(panel.sketchEntityId==first&&panel.sketchCanvas->tool()=="select"&&panel.entityTreeItems.at(sketch+"/"+first)->getParentItem()->isOpen(),"Tree click selects the entity, expands it and opens the shared properties");
    auto pixel=panel.sketchCanvas->toPoint(0,30);panel.sketchCanvas->mouseDown(event(*panel.sketchCanvas,pixel,juce::ModifierKeys::leftButtonModifier));panel.sketchCanvas->mouseUp(event(*panel.sketchCanvas,pixel,0));panel.handleUpdateNowIfNeeded();
    check(panel.sketchEntityId==second&&panel.entityTreeItems.at(sketch+"/"+second)->isSelected(),"Viewport click highlights the same entity row and properties");
    panel.entityTreeItems.at(sketch+"/"+first)->itemClicked(event(panel.tree,{},juce::ModifierKeys::leftButtonModifier|juce::ModifierKeys::shiftModifier));panel.handleUpdateNowIfNeeded();
    check(panel.sketchEntityId==second&&panel.sketchSecondEntityId==first&&panel.entityTreeItems.at(sketch+"/"+first)->isSelected()&&panel.entityTreeItems.at(sketch+"/"+second)->isSelected(),"Tree preserves the existing two-entity Shift selection");
    panel.selectSketchEntity(first,false);call(R"({"action":"set","field":"dimension","value":55})");result=call(R"({"action":"click","button":"apply"})");
    check((bool)result["ok"]&&std::abs(service->document().findSketch(sketch)->entities.front().radius-55)<1e-8,"Circle radius edits through properties as one transaction");
    const auto before=service->document().revision();panel.handleSketchKey(juce::KeyPress(juce::KeyPress::deleteKey));
    check(service->document().revision()==before+1&&panel.entityTreeItems.size()==2&&panel.sketchEntityId.isEmpty(),"Delete key removes tree/canvas geometry and clears the properties selection");
    call(R"({"action":"command","command":"undo"})");check(panel.entityTreeItems.count(sketch+"/"+first)==1&&service->document().findSketch(sketch)->constraints.size()==1,"Undo restores entity identity and its radius constraint");
    call(R"({"action":"command","command":"redo"})");check(panel.entityTreeItems.size()==2&&service->document().findSketch(sketch)->constraints.empty(),"Redo removes the entity and associated constraints again");
    const auto serialized=json(service);const auto revision=service->document().revision();result=draw(0);
    check(!(bool)result["ok"]&&service->document().revision()==revision&&json(service)==serialized,"Zero-radius gesture is rejected without a document edit or allocated identifier");
    result=draw(minimumSketchCircleRadius*.1);check(!(bool)result["ok"],"Near-zero radius is rejected at the documented geometric tolerance");
    check((bool)call(R"({"action":"sketchToolbox"})")["ok"],"Toolbox presentation can recover normally after a rejected gesture");
    juce::String rejected;check(!service->addSketchCircle(sketch,std::numeric_limits<double>::infinity(),0,1,rejected,error),"Nonfinite circle centres fail through the same model command");
    draw(5);const auto fourth=panel.sketchEntityId;
    check(fourth.fromLastOccurrenceOf("-",false,false).getIntValue()>third.fromLastOccurrenceOf("-",false,false).getIntValue()+1,"Constraint allocation/deletion explains identifier gaps without hidden entities");
    panel.setSketchTool("circle");call(R"({"action":"sketch","phase":"begin","x":5,"y":5})");const auto count=service->document().findSketch(sketch)->entities.size();
    check(panel.handleSketchKey(juce::KeyPress(juce::KeyPress::escapeKey))&&!panel.sketchCanvas->hasActiveGesture(),"First Escape cancels an unfinished gesture");
    check(panel.handleSketchKey(juce::KeyPress(juce::KeyPress::escapeKey))&&panel.sketchCanvas->tool()=="select","Next Escape returns a drawing tool to Select");
    panel.selectSketchEntity(fourth,false);check(panel.handleSketchKey(juce::KeyPress(juce::KeyPress::escapeKey))&&panel.sketchEntityId.isEmpty()&&service->document().findSketch(sketch)->entities.size()==count,"Escape in Select clears selection without deleting completed geometry");
    panel.setSketchTool("circle");pixel=panel.sketchCanvas->toPoint(0,0);panel.sketchCanvas->mouseDown(event(*panel.sketchCanvas,pixel,juce::ModifierKeys::leftButtonModifier));panel.sketchCanvas->mouseUp(event(*panel.sketchCanvas,pixel,0));
    check(service->document().findSketch(sketch)->entities.size()==count&&panel.commandMessage.contains("3 pixels"),"Accidental pointer click cancels with visible feedback rather than creating geometry");
    auto paletteState=juce::JSON::parse(R"({"visible":true,"docked":false,"x":130,"y":45})");panel.sketchPalette->restore(paletteState);
    check(panel.sketchPalette->getX()==130&&panel.sketchCanvas->getX()==0,"Floating toolbox overlays the drawing area");
    panel.sketchPalette->mouseDown(event(*panel.sketchPalette,{18,10},juce::ModifierKeys::leftButtonModifier,{18,10}));panel.sketchPalette->mouseDrag(event(*panel.sketchPalette,{48,40},juce::ModifierKeys::leftButtonModifier,{18,10}));panel.sketchPalette->mouseUp(event(*panel.sketchPalette,{48,40},0,{18,10}));
    check(!panel.sketchPalette->isDocked()&&panel.sketchPalette->getX()>130,"Toolbox header drag invokes movable overlay behavior");
    panel.executeUiCommand("dockSketchToolbox");check(panel.sketchPalette->isDocked()&&panel.sketchCanvas->getX()>0,"Dock command reserves sketch space");
    panel.executeUiCommand("sketchToolbox");check(!panel.sketchPalette->isVisible()&&panel.sketchCanvas->getX()==0,"View command hides the toolbox without reserving canvas space");
    const auto preferences=panel.viewState();{CadWorkspacePanel restored(service);restored.setSize(1400,850);restored.restoreViewState(preferences);restored.enterSketch(sketch);check(!restored.sketchPalette->isVisible()&&restored.sketchPalette->isDocked(),"Toolbox visibility/docking/position persist in existing workspace preferences");}
    panel.executeUiCommand("sketchToolbox");panel.executeUiCommand("dockSketchToolbox");panel.setSketchTool("select");panel.selectSketchEntity(second,false);panel.handleUpdateNowIfNeeded();
    {auto snapshot=panel.createComponentSnapshot(panel.getLocalBounds());if(auto stream=folder.getChildFile("sketch-workflow.png").createOutputStream()){stream->setPosition(0);stream->truncate();juce::PNGImageFormat().writeImageToStream(snapshot,*stream);}}
    for(const auto* extension:{"djo","djc"})
    {const auto path=folder.getChildFile(juce::String("circles.")+extension);CadCommandService reopened;check(service->save(path,error)&&reopened.load(path,error)&&reopened.document().findSketch(sketch)->entities.size()==count,juce::String("Geometry and stable ids survive save/reopen: ")+extension);}
    // Legacy degenerate circles are deliberately still loadable and discoverable.
    auto legacy=juce::JSON::parse(json(service));auto& legacySketch=legacy["sketches"].getArray()->getReference(0);const auto legacyId=legacySketch["entities"][0]["id"].toString();legacySketch["entities"].getArray()->getReference(0).getDynamicObject()->setProperty("radius",0);
    auto legacyService=std::make_shared<CadCommandService>();const auto legacyFile=folder.getChildFile("legacy.djc");legacyFile.replaceWithText(juce::JSON::toString(legacy));check(legacyService->load(legacyFile,error),"Legacy zero-radius entity remains loadable");
    {CadWorkspacePanel legacyPanel(legacyService);legacyPanel.setSize(1400,850);legacyPanel.enterSketch(sketch);check(legacyPanel.entityTreeItems.count(sketch+"/"+legacyId)==1,"Legacy invisible entity appears in the actual tree");legacyPanel.sketchEntityClicked(sketch,legacyId,false);check(legacyPanel.deleteSelectedSketchEntities(),"Legacy invisible entity can be selected in the tree and deleted");}
    juce::String rect,group;service->createSketch("XY",0,rect,error);service->addSketchRectangle(rect,0,0,10,10,group,error);const auto edge=service->document().findSketch(rect)->entities.front().id;
    check(service->deleteSketchEntities(rect,{edge},error)&&service->document().findSketch(rect)->entities.size()==3,"Deleting one rectangle edge removes endpoint constraints and dissolves its rectangle group");
    const auto prior=json(service);check(!service->deleteSketchEntities(rect,{"missing",edge},error)&&json(service)==prior,"Invalid multi-delete fails atomically");
    juce::String dependency,entity,solid;service->createSketch("XY",0,dependency,error);service->addSketchCircle(dependency,0,0,2,entity,error);service->createExtrude(dependency,5,false,solid,error);const auto dependentState=json(service);
    check(!service->deleteSketchEntities(dependency,{entity},error)&&json(service)==dependentState,"Deletion that invalidates an existing solid rolls back through the existing dependency rebuild");
    auto* summary=new juce::DynamicObject();summary->setProperty("ok",failures==0);summary->setProperty("passed",checks.size()-failures);summary->setProperty("failed",failures);summary->setProperty("checks",checks);report=summary;return failures==0;
}

// Focused integration check: real property widgets/callbacks and native JUCE popup peers.
// Synthetic mouse events exercise the production callbacks; this is not a pointer-driven test.
bool runSketchLineRepairCheck(juce::var& report)
{
    using namespace djehuti::cad;
    juce::Array<juce::var> checks; int failures=0; juce::String error;
    const auto check=[&](bool ok,const juce::String& name)
    {auto* row=new juce::DynamicObject();row->setProperty("name",name);row->setProperty("ok",ok);if(!ok)row->setProperty("detail",error);checks.add(row);if(!ok)++failures;};
    const auto folder=juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-line-repair-check");folder.createDirectory();
    auto service=std::make_shared<CadCommandService>();CadWorkspacePanel panel(service);panel.setSize(1400,900);
    const auto call=[&](const juce::String& json){return panel.automation(juce::JSON::parse(json));};
    const auto set=[&](const char* key,const juce::var& value)
    {juce::DynamicObject::Ptr args=new juce::DynamicObject();args->setProperty("action","set");args->setProperty("field",key);args->setProperty("value",value);return panel.automation(juce::var(args.get()));};
    const auto line=[&](const juce::String& sketch,const juce::String& id)->CadSketchEntity
    {if(const auto* s=service->document().findSketch(sketch))for(const auto& e:s->entities)if(e.id==id)return e;return {};};
    const auto approximately=[](double a,double b){return std::abs(a-b)<1e-7;};
    juce::String firstSketch,firstLine;
    for(const auto* plane:{"XY","XZ","YZ"})
    {
        juce::String sketch,id;check(service->createSketch(plane,0,sketch,error)&&service->addSketchLine(sketch,1,2,11,2,id,error),juce::String(plane)+": create line");
        if(firstSketch.isEmpty()){firstSketch=sketch;firstLine=id;}
        panel.finishSketch();panel.refreshFromDocument(true);panel.sketchEntityClicked(sketch,id,false);panel.handleUpdateNowIfNeeded();
        check(panel.form->control("endU")&&panel.form->control("endV")&&panel.form->control("direction"),juce::String(plane)+": both numeric methods available");
        set("angleUnit","Degrees");set("u",0);set("v",0);set("endU",50);set("endV",0);
        check(approximately(panel.form->number("dimension"),50)&&approximately(panel.form->number("direction"),0),juce::String(plane)+": endpoints derive 50 mm / 0 degrees");
        auto revision=service->document().revision();call(R"({"action":"click","button":"apply"})");auto e=line(sketch,id);
        check(approximately(e.x1,0)&&approximately(e.y1,0)&&approximately(e.x2,50)&&approximately(e.y2,0)&&service->document().revision()==revision+1,juce::String(plane)+": endpoint Apply is one transaction");
        set("direction",90);check(approximately(panel.form->number("endU"),0)&&approximately(panel.form->number("endV"),50),juce::String(plane)+": 90 degrees computes endpoint before Apply");
        call(R"({"action":"click","button":"apply"})");set("dimension",25);call(R"({"action":"click","button":"apply"})");e=line(sketch,id);
        check(approximately(e.x1,0)&&approximately(e.y1,0)&&approximately(e.x2,0)&&approximately(e.y2,25),juce::String(plane)+": length edit preserves start and direction");
        set("angleUnit","Radians");check(approximately(panel.form->number("direction"),juce::MathConstants<double>::halfPi),juce::String(plane)+": degree to radian conversion");
        set("direction",juce::MathConstants<double>::pi);call(R"({"action":"click","button":"apply"})");e=line(sketch,id);
        check(approximately(e.x2,-25)&&approximately(e.y2,0),juce::String(plane)+": radians edit uses the sketch horizontal axis");
        set("angleUnit","Degrees");check(approximately(std::abs(panel.form->number("direction")),180),juce::String(plane)+": radian to degree conversion");
        call(R"({"action":"command","command":"undo"})");e=line(sketch,id);check(approximately(e.y2,25),juce::String(plane)+": Undo restores geometry and properties");
        call(R"({"action":"command","command":"redo"})");e=line(sketch,id);check(approximately(e.x2,-25)&&approximately(panel.form->number("endU"),-25),juce::String(plane)+": Redo synchronizes properties");
        set("endU",0);set("endV",0);check(!panel.acceptButton.isEnabled(),juce::String(plane)+": degenerate endpoints disable Apply");
        panel.rebuildTaskPanel(false);auto* editor=dynamic_cast<juce::TextEditor*>(panel.form->control("endU"));editor->setText("1..2",false);editor->onTextChange();
        check(!panel.acceptButton.isEnabled(),juce::String(plane)+": malformed native numeric input disables Apply");panel.rebuildTaskPanel(false);
    }
    const auto snapshot=[&]{const auto file=folder.getChildFile("state.djc");service->document().exportJson(file,error);return file.loadFileAsString();};
    const auto before=snapshot();const auto revision=service->document().revision();
    check(!service->setSketchLineGeometry(firstSketch,firstLine,0,0,0,0,error)&&snapshot()==before&&service->document().revision()==revision,"Degenerate command rolls back document and revision");
    check(!service->setSketchLineGeometry(firstSketch,firstLine,0,0,std::numeric_limits<double>::infinity(),1,error)&&snapshot()==before,"Nonfinite command leaves document unchanged");
    panel.finishSketch();panel.sketchEntityClicked(firstSketch,firstLine,false);panel.handleUpdateNowIfNeeded();
    check(!(bool)set("endU","NaN")["ok"]&&!(bool)set("direction","1..2")["ok"],"Automation rejects nonfinite and malformed values");
    juce::String s,a,b,c;service->createSketch("XY",0,s,error);service->addSketchLine(s,0,0,50,0,a,error);service->addSketchLine(s,50,0,50,20,b,error,a+":p2");
    service->addSketchConstraint(s,"horizontal",a,{},0,c,error);service->setSketchEntityDimension(s,a,50,error);
    check(service->setSketchLineGeometry(s,a,0,0,25,0,error)&&approximately(line(s,b).x1,25),"Length driving dimension is updated and joined endpoints follow atomically");
    const auto constrained=snapshot();const auto rev=service->document().revision();
    check(!service->setSketchLineGeometry(s,a,0,0,0,25,error)&&error.contains("constraints")&&snapshot()==constrained&&service->document().revision()==rev,"Incompatible horizontal direction is rejected without losing constraints");
    panel.finishSketch();panel.refreshFromDocument(true);panel.sketchEntityClicked(s,a,false);panel.handleUpdateNowIfNeeded();set("angleUnit","Degrees");set("direction",90);
    const auto conflict=call(R"({"action":"click","button":"apply"})");
    check(!(bool)conflict["ok"]&&snapshot()==constrained&&approximately(panel.form->number("endU"),25),"GUI Apply reports a constraint conflict and restores synchronized document values");
    service->addSketchConstraint(s,"fixed",a,{},0,c,error);
    check(!service->setSketchLineGeometry(s,a,5,5,30,5,error),"Fixed start rejects translation");
    check(service->undo(error)&&service->undo(error)&&approximately(line(s,b).x1,50),"Undo restores joined endpoints and the old driving dimension");
    check(service->redo(error)&&approximately(line(s,b).x1,25),"Redo restores joined edit");
    juce::String profile,group,body;service->createSketch("XY",0,profile,error);service->addSketchRectangle(profile,0,0,30,20,group,error);service->createExtrude(profile,5,false,body,error);
    const auto edge=service->document().findSketch(profile)->entities.front().id;
    const auto volume=[&]{GProp_GProps props;BRepGProp::VolumeProperties(service->document().find(body)->shape,props);return props.Mass();};
    check(service->setSketchLineGeometry(profile,edge,0,0,40,0,error)&&approximately(volume(),4000),"Line edit rebuilds dependent solid using existing document dependencies");
    check(service->undo(error)&&approximately(volume(),3000)&&service->redo(error)&&approximately(volume(),4000),"Undo/Redo rebuilds dependent solid with its source line");
    for(const auto* extension:{"djo","djc"})
    {
        const auto path=folder.getChildFile(juce::String("lines.")+extension);CadCommandService reopened;
        bool ok=service->save(path,error)&&reopened.load(path,error);
        for(const auto& sketch:service->document().sketchData())
        {
            const auto* loaded=reopened.document().findSketch(sketch.id);
            const bool sizes=loaded&&loaded->entities.size()==sketch.entities.size()&&loaded->constraints.size()==sketch.constraints.size();ok=ok&&sizes;
            if(sizes)
            {
                for(size_t i=0;i<sketch.entities.size();++i){const auto& p=sketch.entities[i];const auto& q=loaded->entities[i];ok=ok&&p.id==q.id&&approximately(p.x1,q.x1)&&approximately(p.y1,q.y1)&&approximately(p.x2,q.x2)&&approximately(p.y2,q.y2);}
                for(size_t i=0;i<sketch.constraints.size();++i){const auto& p=sketch.constraints[i];const auto& q=loaded->constraints[i];ok=ok&&p.id==q.id&&p.type==q.type&&p.firstEntity==q.firstEntity&&p.secondEntity==q.secondEntity&&approximately(p.value,q.value);}
            }
        }
        check(ok,juce::String("All planes, endpoints, constraints and stable ids save/reopen: ")+extension);
    }
    panel.finishSketch();panel.sketchEntityClicked(firstSketch,firstLine,false);panel.handleUpdateNowIfNeeded();set("angleUnit","Radians");
    auto* angleEditor=dynamic_cast<juce::TextEditor*>(panel.form->control("direction"));angleEditor->setCaretPosition(angleEditor->getText().length());angleEditor->onFocusLost();
    check(angleEditor->getCaretPosition()==0,"Long radian values show their leading digits after leaving the field");
    {CadWorkspacePanel restored(service);restored.restoreViewState(panel.viewState());check(restored.lineAnglesInRadians,"Angle unit preference persists in workspace settings");}
    // Use the actual TreeView content component, reproducing JUCE's row-relative event transformation.
    juce::Component host;host.setSize(1600,1000);host.addAndMakeVisible(panel);
    juce::DocumentWindow window("Sketch line repair check",juce::Colours::darkgrey,0);window.setContentNonOwned(&host,false);window.setBounds(80,80,1600,1000);window.setVisible(true);
    const auto popupCheck=[&](juce::Point<int> requested,const juce::String& label,bool treeEvent)
    {
        juce::PopupMenu::dismissAllActiveMenus();
        if(treeEvent)
        {
            auto* item=panel.entityTreeItems.at(firstSketch+"/"+firstLine);auto* content=panel.tree.getViewport()->getViewedComponent();
            const auto original=content->getLocalPoint(nullptr,requested).toFloat();const auto row=item->getItemPosition(false).getPosition().toFloat();
            const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(),original-row,juce::ModifierKeys::rightButtonModifier,1,0,0,0,0,content,content,juce::Time::getCurrentTime(),original,juce::Time::getCurrentTime(),1,false);
            check(event.getMouseDownScreenPosition()==requested&&event.getScreenPosition()!=requested,label+": tree row translation retains original click");item->itemClicked(event);
        }
        else panel.showSketchEntityMenu(firstSketch,firstLine,requested);
        check(panel.sketchEntityMenuOptions(requested).getTargetScreenArea().getPosition()==requested,label+": explicit screen anchor");
        bool visible=false,contained=false,nearPointer=false;
        auto& desktop=juce::Desktop::getInstance();
        for(int i=0;i<desktop.getNumComponents();++i)if(auto* menu=desktop.getComponent(i);menu->getName()=="menu"&&menu->isVisible())
        {visible=true;const auto bounds=menu->getScreenBounds();const auto* display=desktop.getDisplays().getDisplayForPoint(requested);contained=display&&display->userArea.contains(bounds);nearPointer=bounds.expanded(12).contains(requested);}
        check(visible&&contained&&nearPointer,label+": real popup peer is near click and within screen");juce::PopupMenu::dismissAllActiveMenus();
    };
    panel.setBounds(160,90,1350,850);popupCheck(panel.tree.localPointToGlobal(juce::Point<int>(110,120)),"Docked / offset parent",true);
    panel.setBounds(30,25,1000,700);popupCheck(panel.tree.localPointToGlobal(juce::Point<int>(100,140)),"Resized panel",true);
    window.clearContentComponent();host.removeChildComponent(&panel);window.setContentNonOwned(&panel,false);window.setBounds(220,140,1200,800);
    popupCheck(panel.tree.localPointToGlobal(juce::Point<int>(100,160)),"Floating native peer",true);
    if(const auto* display=juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())popupCheck(display->userArea.getBottomRight()-juce::Point<int>(3,3),"Screen boundary",false);
    window.clearContentComponent();window.setVisible(false);
    auto image=panel.createComponentSnapshot(panel.getLocalBounds());if(auto stream=folder.getChildFile("line-properties.png").createOutputStream())juce::PNGImageFormat().writeImageToStream(image,*stream);
    auto* result=new juce::DynamicObject();result->setProperty("ok",failures==0);result->setProperty("failures",failures);result->setProperty("checks",checks);result->setProperty("pointerDriven",false);report=result;return failures==0;
}

void CadWorkspacePanel::updateFloatingTools()
{
    if(!modifyPalette||!snapPalette)return;
    if(symmetryControls){juce::Array<juce::var> entities;if(const auto* s=service->document().findSketch(editingSketchId))for(const auto& e:s->entities){auto* v=new juce::DynamicObject();v->setProperty("id",e.id);v->setProperty("type",e.type);v->setProperty("construction",e.construction);v->setProperty("mirrorOwner",e.mirrorOwner);entities.add(v);}const auto state=service->document().sketchSymmetryState(editingSketchId);symmetryControls->setModel(state,entities,sketchEntityId,sketchSecondEntityId);sketchPalette->setSymmetryMode(state.getProperty("mode","off").toString());}

    modifyPalette->refresh([this](const auto& c){return uiCommandEnabled(c);},[this](const auto& c){return uiToolActive(c);});
    snapPalette->refresh([this](const auto& c){return c=="off"||(c=="face"?faceSnapAvailable():editingSketchId.isNotEmpty());},[this](const auto& c){if(c=="off")return !snapPreferences->enabled;if(c=="references")return showReferenceSketches||showReferenceSolids;const int i=djehuti::cad::ui::SnapPreferences::names().indexOf(c);return i>=0&&snapPreferences->enabled&&snapPreferences->modes[(size_t)i]&&(c=="face"?faceSnapAvailable():editingSketchId.isNotEmpty());});
}
std::vector<djehuti::cad::ui::ReferenceInput> CadWorkspacePanel::referenceInputs()
{
    const auto& d=service->document();const auto file=d.file().getFullPathName();
    if(referenceDocument!=d.documentInstance()||referenceFileKey!=file)
    {
        referenceDocument=d.documentInstance();referenceFileKey=file;selectedReference.clear();
        referenceVisibility=file.isNotEmpty()&&referenceDocuments.getProperty(juce::Identifier(file),{}).isObject()?referenceDocuments.getProperty(juce::Identifier(file),{}).clone():juce::var(new juce::DynamicObject());++referenceSerial;
    }
    std::vector<djehuti::cad::ui::ReferenceInput> sources;juce::StringArray instanced;
    const auto& instances=d.mechanicsData().instances;for(const auto& i:instances)instanced.addIfNotAlreadyThere(i.featureId);
    const auto* open=d.findSketch(editingSketchId);const auto chosen=open!=nullptr?open->references:juce::StringArray();
    const auto add=[&](const juce::String& id,const juce::String& feature,const juce::String& label,bool solid,bool,const gp_Trsf& transform)
    {sources.push_back({id,feature,label,solid,chosen.contains(id)&&(solid?showReferenceSolids:showReferenceSketches)&&referenceOpacity>0,transform});};
    for(const auto& f:d.features())if(f.id!=editingSketchId && f.sketchId!=editingSketchId)
    {
        if(f.type=="sketch")add(f.id,f.id,f.name,false,f.visible,{});
        else if(!f.shape.IsNull()&&!instanced.contains(f.id))add(f.id,f.id,f.name,true,f.visible,{});
    }
    const auto* worlds=motionRuntime!=nullptr?&motionRuntime->shownInstanceWorld():nullptr;
    for(const auto& i:instances)if(const auto* f=d.find(i.featureId))
    {auto world=i.placement.toTrsf();if(worlds){const auto found=worlds->find(i.id);if(found!=worlds->end())world=found->second;}add(i.id,f->id,i.name+" ("+f->name+")",true,f->visible,d.instanceShapeTransform(f->id,world));}
    return sources;
}
juce::var CadWorkspacePanel::referenceState()
{
    auto* s=new juce::DynamicObject();s->setProperty("showSketches",showReferenceSketches);s->setProperty("showSolids",showReferenceSolids);s->setProperty("snap",snapReferences);s->setProperty("select",referenceSelection);s->setProperty("opacity",referenceOpacity);s->setProperty("selected",selectedReference);
    juce::Array<juce::var> sources;for(const auto& source:referenceInputs()){auto* v=new juce::DynamicObject();v->setProperty("id",source.id);v->setProperty("label",source.label);v->setProperty("solid",source.solid);v->setProperty("visible",source.visible);const auto* open=service->document().findSketch(editingSketchId);v->setProperty("enabled",open!=nullptr&&open->references.contains(source.id));sources.add(v);}s->setProperty("sources",sources);return s;
}
bool CadWorkspacePanel::configureReferences(const juce::var& value,juce::String& error)
{
    referenceInputs();if(!value.isObject()){error="Reference preferences must be an object.";return false;}
    for(const auto& p:value.getDynamicObject()->getProperties())
    {
        const auto k=p.name.toString();if(juce::StringArray{"showSketches","showSolids","snap","select"}.contains(k)){if(!p.value.isBool()){error="Reference toggles must be boolean.";return false;}}
        else if(k=="opacity"){if(!(p.value.isInt()||p.value.isDouble())||!std::isfinite((double)p.value)||(double)p.value<0||(double)p.value>1){error="Reference opacity must be between zero and one.";return false;}}
        else if(k=="visibility"){if(!p.value.isObject()){error="Reference visibility must map source ids to booleans.";return false;}for(const auto& v:p.value.getDynamicObject()->getProperties())if(!v.value.isBool()||(!service->document().find(v.name.toString())&&!service->document().mechanicsData().findInstance(v.name.toString()))){error="Reference visibility needs existing source ids and booleans.";return false;}}
        else{error="Unknown reference preference: "+k;return false;}
    }
    showReferenceSketches=value.getProperty("showSketches",showReferenceSketches);showReferenceSolids=value.getProperty("showSolids",showReferenceSolids);snapReferences=value.getProperty("snap",snapReferences);referenceSelection=value.getProperty("select",referenceSelection);referenceOpacity=(float)(double)value.getProperty("opacity",referenceOpacity);
    if(auto* v=value["visibility"].getDynamicObject())
    {
        // Per-sketch reference choices live in the open sketch's document record, never in 3D visibility.
        const auto* open=service->document().findSketch(editingSketchId);if(open==nullptr){error="Open a sketch to choose its reference geometry.";return false;}
        juce::StringArray list;for(const auto& existing:open->references)if(service->document().find(existing)!=nullptr||service->document().mechanicsData().findInstance(existing)!=nullptr)list.add(existing);
        for(const auto& p:v->getProperties()){const auto id=p.name.toString();if(!sketchReferenceApplicable(id)){error=featureName(id)+" cannot be shown in this sketch.";return false;}if((bool)p.value)list.addIfNotAlreadyThere(id);else list.removeString(id);}
        if(!service->setSketchReferences(editingSketchId,list,error))return false;
    }
    referencePreferencesChanged();return true;
}
void CadWorkspacePanel::referencePreferencesChanged()
{++referenceSerial;sketchCanvas->referencesChanged();sketchCanvas->revealReferences();sketchCanvas->repaint();tree.repaint();updateFloatingTools();}
void CadWorkspacePanel::showReferenceControls()
{
    if(editingSketchId.isEmpty())return;auto panel=std::make_unique<CadReferenceControls>(referenceState());
    panel->changed=[safe=juce::Component::SafePointer<CadWorkspacePanel>(this)](const auto& v){if(safe){juce::String error;if(!safe->configureReferences(v,error))safe->showError(error);}};
    juce::CallOutBox::launchAsynchronously(std::move(panel),snapPalette->getScreenBounds(),nullptr);
}
bool CadWorkspacePanel::faceSnapAvailable() const {return editingSketchId.isEmpty()&&task==Task::hole;}
bool CadWorkspacePanel::refineFaceSnap(djehuti::cad::CadPick& pick) const
{
    if(!faceSnapAvailable()||!pick.valid()||pick.face<0||!pick.hasPoint)return false;
    const auto* f=service->document().find(pick.featureId);if(!f)return false;
    try {int index=0;for(TopExp_Explorer ex(f->shape,TopAbs_FACE);ex.More();ex.Next(),++index)if(index==pick.face)
    {const auto face=TopoDS::Face(ex.Current());if(BRepAdaptor_Surface(face).GetType()!=GeomAbs_Plane)return false;BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(gp_Pnt(pick.point[0],pick.point[1],pick.point[2])).Vertex(),face);if(!distance.IsDone()||distance.NbSolution()<1)return false;const auto p=distance.PointOnShape2(1);pick.point={p.X(),p.Y(),p.Z()};return true;}}
    catch(const Standard_Failure&){}return false;
}

void CadWorkspacePanel::symmetryOperation(const juce::var& value)
{
    juce::String error;if(!service->sketchSymmetryCommand(editingSketchId,value,error)){showError(error);return;}
    refreshFromDocument(true);sketchCanvas->referencesChanged();updateFloatingTools();sketchCanvas->repaint();setMessage("Sketch symmetry updated.",0);
}

// Focused UI/document integration checks. Pointer events are dispatched to JUCE callbacks; no native mouse claim.
bool runCadWorkflowUiCheck(juce::var& report)
{
    using namespace djehuti::cad;using namespace djehuti::cad::ui;
    juce::Array<juce::var> checks;int failed=0;juce::String error;
    const auto check=[&](bool ok,const juce::String& name){auto* v=new juce::DynamicObject();v->setProperty("ok",ok);v->setProperty("name",name);if(!ok){++failed;v->setProperty("detail",error);}checks.add(v);error.clear();};
    const auto approx=[](double a,double b){return std::abs(a-b)<1e-7;};
    const auto folder=juce::File::getCurrentWorkingDirectory().getChildFile("build/workflow-ui-check");folder.createDirectory();
    auto service=std::make_shared<CadCommandService>();CadWorkspacePanel panel(service);panel.setSize(1500,950);
    const auto call=[&](const juce::String& json){return panel.automation(juce::JSON::parse(json));};
    const auto mutateSym=[&](const juce::String& id,const juce::String& json){error.clear();return service->document().sketchSymmetryCommand(id,juce::JSON::parse(json),error);};
    const auto controls=panel.modifyPalette->state()["controls"];check(controls.size()==22,"Modify toolbar exposes every existing Modify command");
    for(const auto& v:*controls.getArray())
    {const auto name=v["command"].toString();check(panel.modifyPalette->invoke(name)&&panel.uiToolActive(name),"Modify icon dispatch and active indicator: "+name);panel.cancelTask();}
    panel.workspaceMenu.invoke(44);check(panel.task==CadWorkspacePanel::Task::modeling&&panel.modelingKind=="sweep","Original Modify menu retains shared dispatch");
    {
        juce::String s1,s2;service->createSketch("XY",0,s1,error);service->createSketch("YZ",0,s2,error);const auto esc=juce::KeyPress(juce::KeyPress::escapeKey);
        check(panel.modelingPick=="profile","Sweep opens with Profile selection active");
        panel.pickModeling({s1,s1,-1,-1});check(panel.modelingSettings["profile"].toString()==s1&&panel.modelingPick.isEmpty(),"Sweep profile pick sets the field and ends selection mode");
        panel.pickModeling({s2,s2,-1,-1});check(panel.modelingSettings["profile"].toString()==s1,"Later clicks do not replace the Sweep profile");
        panel.modelingPick="path";panel.keyPressed(esc);check(panel.modelingPick.isEmpty()&&panel.modelingSettings["path"]["sketch"].toString().isEmpty(),"Esc ends Sweep path selection without changing the reference");
        panel.modelingPick="path";panel.pickModeling({s2,s2,-1,-1});check(panel.modelingSettings["path"]["sketch"].toString()==s2&&panel.modelingPick.isEmpty()&&panel.modelingSettings["profile"].toString()==s1,"Sweep path pick sets only the path and ends selection mode");
        panel.modelingPick="profile";panel.modelingPick="path";panel.pickModeling({s1,s1,-1,-1});check(panel.modelingSettings["profile"].toString()==s1&&panel.modelingSettings["path"]["sketch"].toString()==s1,"Switching roles deactivates the previous one");
        panel.cancelTask();service->undo(error);service->undo(error);error.clear();
    }
    panel.cancelTask();
    panel.workspaceMenu.invoke(45);
    {
        juce::String l1,l2,l3;service->createSketch("XY",0,l1,error);service->createSketch("XY",10,l2,error);service->createSketch("XY",20,l3,error);const auto esc=juce::KeyPress(juce::KeyPress::escapeKey);
        const auto count=[&]{return panel.modelingSettings["sections"].size();};const auto idAt=[&](int i){return panel.modelingSettings["sections"][i].toString();};
        check(panel.task==CadWorkspacePanel::Task::modeling&&panel.modelingKind=="loft"&&panel.modelingPick=="sections","Loft opens with section selection mode active");
        check(panel.modelView.wantsSketchPick!=nullptr&&panel.modelView.wantsSketchPick(),"Loft selection mode enables viewport sketch picking");
        panel.modelingPick={};panel.modelingPick="sections";panel.captureLoftSessionStart();
        check(panel.modelingPick=="sections","Pressing Ordered sections enters Loft selection mode");
        panel.pickModeling({l1,l1,-1,-1});panel.pickModeling({l2,l2,-1,-1});panel.pickModeling({l1,l1,-1,-1});
        check(count()==2&&idAt(0)==l1&&idAt(1)==l2&&panel.modelingPick=="sections","Loft picks add sections in order, ignore duplicates and stay armed");
        panel.finishLoftSelection();
        check(panel.modelingPick.isEmpty()&&count()==2,"Done ends Loft selection and keeps the ordered list");
        panel.pickModeling({l3,l3,-1,-1});check(count()==2,"Clicks after Done do not change the Loft sections");
        panel.keyPressed(esc);check(panel.task!=CadWorkspacePanel::Task::modeling,"Esc outside selection mode still cancels the Loft task");
    }
    panel.cancelTask();panel.workspaceMenu.invoke(45);
    {
        juce::String l1,l2,l3;const auto& doc=service->document();juce::ignoreUnused(doc);
        const auto esc=juce::KeyPress(juce::KeyPress::escapeKey);const auto ids=[&]{juce::StringArray a;for(const auto& f:service->document().features())if(f.type=="sketch")a.add(f.id);return a;}();
        l1=ids[ids.size()-3];l2=ids[ids.size()-2];l3=ids[ids.size()-1];
        const auto count=[&]{return panel.modelingSettings["sections"].size();};
        panel.pickModeling({l1,l1,-1,-1});panel.pickModeling({l2,l2,-1,-1});panel.finishLoftSelection();
        panel.modelingPick="sections";panel.captureLoftSessionStart();panel.pickModeling({l3,l3,-1,-1});check(count()==3,"A second Loft session appends a section");
        panel.keyPressed(esc);check(panel.modelingPick.isEmpty()&&count()==2&&panel.task==CadWorkspacePanel::Task::modeling,"Esc restores the pre-session Loft list and keeps the task open");
        panel.editLoftSection(0,1);check(panel.modelingSettings["sections"][0].toString()==l2,"Loft section reorder still works");
        panel.editLoftSection(0,0);check(count()==1,"Loft section removal still works");
    }
    panel.cancelTask();
    check((bool)call(R"({"action":"toolbar","field":"modify","value":{"horizontal":false,"docked":true,"edge":"right","x":24,"y":36}})")["ok"]&&panel.modifyPalette->isDocked()&&!panel.modifyPalette->isHorizontal(),"Modify vertical docking and position preferences");
    call(R"({"action":"toolbar","field":"snap","value":{"docked":true,"edge":"bottom","visible":false}})");const auto prefs=panel.viewState();
    {CadWorkspacePanel restored(service);restored.setSize(1500,950);restored.restoreViewState(prefs);check(restored.modifyPalette->isDocked()&&!restored.modifyPalette->isHorizontal()&&!restored.snapPalette->visiblePreference(),"Toolbar preferences round-trip through existing application settings");}
    check((bool)call(R"({"action":"toolbar","field":"snap","value":{"horizontal":false}})")["ok"],"Snap toolbar supports vertical model layout");
    call(R"({"action":"toolbar","field":"modify","value":{"horizontal":false,"docked":false,"visible":true}})");call(R"({"action":"toolbar","field":"snap","value":{"docked":false,"visible":true}})");
    const auto pointerEvent=[](juce::Component& c,juce::Point<float> position,juce::Point<float> down){return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),position,juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),1,0,0,0,0,&c,&c,juce::Time::getCurrentTime(),down,juce::Time::getCurrentTime(),1,true);};
    auto& palette=*panel.modifyPalette;const auto beforeDrag=palette.getPosition();palette.mouseDown(pointerEvent(palette,{10,10},{10,10}));palette.mouseDrag(pointerEvent(palette,{55,55},{10,10}));palette.mouseUp(pointerEvent(palette,{55,55},{10,10}));check(palette.getPosition()!=beforeDrag&&!palette.isDocked(),"Modify toolbar grip/drag callbacks reposition and undock");
    palette.mouseDown(pointerEvent(palette,{10,10},{10,10}));palette.mouseDrag(pointerEvent(palette,{30,30},{10,10}));palette.setTopLeftPosition(palette.getX(),30);palette.mouseUp(pointerEvent(palette,{10,10},{10,10}));check(palette.isDocked(),"Toolbar drop callback docks at viewport edge");call(R"({"action":"toolbar","field":"modify","value":{"docked":false}})");
    juce::String sketch,first,second,circle,curve;service->createSketch("XY",0,sketch,error);service->addSketchLine(sketch,0,0,10,0,first,error);service->addSketchLine(sketch,5,-5,5,5,second,error);service->addSketchCircle(sketch,20,20,3,circle,error);service->addSketchBezier(sketch,30,0,33,3,36,3,40,0,curve,error);panel.enterSketch(sketch);
    check(!panel.modifyPalette->isVisible()&&!panel.modifyPalette->invoke("extrude"),"Modify commands unavailable during Sketch editing");
    SketchReferenceScene scene;scene.rebuild(service->document(),sketch,{});SnapPreferences snaps;snaps.modes.fill(false);
    const auto testSnap=[&](int mode,juce::Point<double> input,const juce::String& type,double x,double y,const juce::String& name){snaps.modes.fill(false);snaps.modes[(size_t)mode]=true;const auto hit=scene.snap(input,10,1,snaps,true);check(hit.found&&hit.type==type&&approx(hit.point.x,x)&&approx(hit.point.y,y),name);};
    testSnap(0,{2.1,3.1},"grid",2,3,"Grid snap");testSnap(1,{.1,.1},"vertex",0,0,"Vertex snap");testSnap(2,{2,.2},"edge",2,0,"Exact bounded native edge snap");testSnap(3,{5,.1},"midpoint",5,0,"Midpoint snap");testSnap(4,{20.1,20.1},"center",20,20,"Circle centre snap");testSnap(5,{5.1,.1},"intersection",5,0,"Native curve intersection snap");
    snaps.modes.fill(true);check(scene.snap({.1,.1},10,1,snaps,true).type=="vertex","Deterministic vertex priority over edge and grid");snaps.enabled=false;check(!scene.snap({.1,.1},10,1,snaps,true).found,"Snapping Off preserves raw coordinates");snaps.enabled=true;snaps.modes.fill(false);snaps.modes[1]=true;check(!scene.snap({.9,0},10,1,snaps,true).found&&scene.snap({.9,0},5,1,snaps,true).found,"Screen-space tolerance scales with zoom");
    juce::String reference;service->createSketch("XY",0,reference,error);juce::String refLine;service->addSketchLine(reference,100.123456789,50,110,50,refLine,error);
    scene.rebuild(service->document(),sketch,{{reference,reference,"Reference",false,true,{}}});auto hit=scene.snap({100.2,50.1},10,1,snaps,true);check(hit.found&&hit.reference&&approx(hit.point.x,100.123456789),"Visible reference sketch retains native double precision");check(!scene.snap({100.2,50.1},10,1,snaps,false).found,"Reference snap preference excludes references");scene.rebuild(service->document(),sketch,{{reference,reference,"Hidden",false,false,{}}});check(!scene.snap({100.2,50.1},10,1,snaps,true).found,"Hidden references produce no snap targets");
    juce::String box;service->createBox(10,20,30,box,error);gp_Trsf placement;placement.SetTranslation(gp_Vec(100,200,0));scene.rebuild(service->document(),sketch,{{box,box,"Placed body",true,true,placement}});hit=scene.snap({100.1,200.1},10,1,snaps,true);check(hit.found&&hit.reference&&approx(hit.point.x,100)&&approx(hit.point.y,200),"Solid reference vertices respect occurrence transform");
    const auto revision=service->document().revision();call(R"({"action":"references","value":{"showSketches":true,"showSolids":true,"select":true,"opacity":0.3}})");panel.featureClicked(reference);panel.sketchEntityClicked(reference,refLine,false);check(panel.editingSketchId==sketch&&panel.selectedReference==reference&&service->document().revision()==revision,"Tree reference selection is read-only and retains active sketch");
    call(R"({"action":"references","value":{"select":false}})");panel.featureClicked(box);panel.sketchEntityClicked(reference,refLine,false);check(panel.editingSketchId==sketch&&service->document().revision()==revision,"References cannot open editing inspectors while reference selection is disabled");
    call(R"({"action":"snapping","value":{"enabled":true,"grid":false,"vertex":true,"edge":false,"midpoint":false,"center":false,"intersection":false}})");call(R"({"action":"command","command":"line"})");call(R"({"action":"sketch","phase":"begin","x":0.01,"y":0.01})");check(approx((double)panel.sketchCanvas->gestureState()["startX"],0),"Snap feedback drives the drawing preview coordinate");const auto constraints=service->document().findSketch(sketch)->constraints.size();call(R"({"action":"sketch","phase":"commit","x":-10,"y":-10})");check(service->document().findSketch(sketch)->constraints.size()==constraints&&approx(service->document().findSketch(sketch)->entities.back().x1,0),"Snapped coordinates commit without implicit persistent constraints");
    const auto image=panel.createComponentSnapshot(panel.getLocalBounds());if(auto stream=folder.getChildFile("references-and-toolbars.png").createOutputStream()){stream->setPosition(0);stream->truncate();juce::PNGImageFormat().writeImageToStream(image,*stream);}check(image.isValid(),"Sketch references/toolbars render through actual JUCE components");panel.finishSketch();check(panel.modelView.isVisible()&&!panel.sketchCanvas->isVisible()&&panel.modifyPalette->isVisible(),"Leaving Sketch restores ordinary model display and Modify toolbar");
    panel.executeUiCommand("hole");CadPick face;face.drawId=face.featureId=box;face.hasPoint=true;face.point={2,3,30};bool foundFace=false;for(int i=0;i<6;++i){face.face=i;auto refined=face;if(panel.refineFaceSnap(refined)){foundFace=true;break;}}check(foundFace&&panel.faceSnapAvailable(),"Face snap refines exact native planar face points only in Drill Press");panel.cancelTask();check(!panel.faceSnapAvailable(),"Face mode disabled outside point-placement context");
    // Symmetry geometry/transactions/persistence, in all three sketch coordinate systems.
    for(const auto& plane:juce::StringArray{"XY","XZ","YZ"})
    {
        service->newDocument();service->createSketch(plane,0,sketch,error);
        for(const auto& mode:juce::StringArray{"off","horizontal","vertical","both"})
        {
            service->newDocument();service->createSketch(plane,0,sketch,error);check(mutateSym(sketch,"{\"mode\":\""+mode+"\",\"x\":10,\"y\":20}"),plane+" configure symmetry "+mode);service->addSketchLine(sketch,12,23,15,24,first,error);
            const int expected=mode=="both"?4:mode=="off"?1:2;check((int)service->document().findSketch(sketch)->entities.size()==expected,plane+" live reflected geometry "+mode);
            if(expected>1){check(service->document().setSketchLineGeometry(sketch,first,12,23,16,25,error)&&approx(service->document().findSketch(sketch)->entities[1].x2,mode=="horizontal"?16:4),plane+" linked source edit regenerates "+mode);const auto generated=service->document().findSketch(sketch)->entities[1].id;check(!service->document().setSketchLineGeometry(sketch,generated,1,1,2,2,error),plane+" generated geometry rejects direct edits");}
        }
    }
    service->newDocument();service->createSketch("XY",0,sketch,error);mutateSym(sketch,R"({"mode":"both","x":10,"y":20})");service->addSketchCircle(sketch,10,20,2,circle,error);check(service->document().findSketch(sketch)->entities.size()==1,"Centre circle is not duplicated in Both mode");service->addSketchLine(sketch,10,20,10,25,first,error);check(service->document().findSketch(sketch)->entities.size()==3,"Axis-coincident reflected entities are deduplicated");
    service->newDocument();service->createSketch("XY",0,sketch,error);mutateSym(sketch,R"({"mode":"both"})");service->addSketchRectangle(sketch,2,3,4,5,first,error);service->addSketchCircle(sketch,20,20,2,circle,error);service->addSketchBezier(sketch,30,3,32,6,34,6,36,3,curve,error);check(service->document().findSketch(sketch)->entities.size()==24,"Rectangles, circles and Bezier primitives reflect geometrically");
    check(service->document().editSketchEntity(sketch,circle,true,22,23,true,3,error),"Circle source numeric editing regenerates mirrored centres/radii");
    check(service->document().moveSketchPoint(sketch,curve+":c1",33,8,error),"Bezier handle edits regenerate reflected control points");
    mutateSym(sketch,R"({"mode":"off"})");const auto count=service->document().findSketch(sketch)->entities.size();auto relation=service->document().findSketch(sketch)->mirrors.back().id;check(mutateSym(sketch,"{\"operation\":\"delete\",\"id\":\""+relation+"\"}")&&service->document().findSketch(sketch)->entities.size()==count-3,"Linked relationship deletion removes only generated copies");
    service->document().undo(error);check(service->document().findSketch(sketch)->entities.size()==count,"Undo restores mirror relationship and stable generated identities");service->document().redo(error);check(service->document().findSketch(sketch)->entities.size()==count-3,"Redo removes linked copies again");
    service->newDocument();service->createSketch("XY",0,sketch,error);service->addSketchLine(sketch,1,2,3,2,first,error);service->addSketchLine(sketch,0,0,10,10,second,error);check(mutateSym(sketch,"{\"operation\":\"construction\",\"entity\":\""+second+"\",\"value\":true}"),"Construction axis uses ordinary sketch line representation");
    check(mutateSym(sketch,"{\"operation\":\"mirror\",\"axis\":\"line\",\"axisEntity\":\""+second+"\",\"entities\":[\""+first+"\"],\"linked\":true}")&&approx(service->document().findSketch(sketch)->entities.back().x1,2)&&approx(service->document().findSketch(sketch)->entities.back().y1,1),"Linked reflection about selected construction line");
    check(service->document().setSketchLineGeometry(sketch,second,0,0,10,0,error)&&approx(service->document().findSketch(sketch)->entities.back().y1,-2),"Construction-axis edits regenerate linked mirrors");
    const auto axisRevision=service->document().revision();check(!service->deleteSketchEntities(sketch,{second},error)&&service->document().revision()==axisRevision,"Deleting a referenced construction axis is refused atomically");
    check(mutateSym(sketch,"{\"operation\":\"mirror\",\"axis\":\"vertical\",\"entities\":[\""+first+"\"],\"linked\":false}"),"Independent mirror creation");const auto& copyEntities=service->document().findSketch(sketch)->entities;const auto independent=std::find_if(copyEntities.rbegin(),copyEntities.rend(),[&](const auto& entity){return entity.mirrorOwner.isEmpty()&&entity.id!=first&&entity.id!=second;})->id;check(service->document().setSketchLineGeometry(sketch,independent,-5,3,-6,4,error),"Independent reflected geometry remains independently editable");
    panel.refreshFromDocument(true);panel.enterSketch(sketch);const auto beforeUi=service->document().revision();
    check((bool)call(R"({"action":"symmetry","value":{"operation":"configure","mode":"both","x":25,"y":35}})")["ok"]&&service->document().revision()==beforeUi+1,"GUI/API symmetry controls commit through the shared service");
    call(R"({"action":"snapping","value":{"enabled":false}})");panel.sketchCanvas->setTool("line");
    call(R"({"action":"sketch","phase":"begin","x":26,"y":36})");call(R"({"action":"sketch","phase":"update","x":28,"y":38})");check((bool)panel.sketchCanvas->gestureState()["active"],"Live symmetry drawing retains isolated gesture preview");
    const auto beforeDraw=service->document().findSketch(sketch)->entities.size();call(R"({"action":"sketch","phase":"commit","x":28,"y":38})");check(service->document().findSketch(sketch)->entities.size()==beforeDraw+4,"Actual sketch drawing commits source and three linked copies together");
    panel.pickingSymmetryCentre=true;const auto pixel=panel.sketchCanvas->toPoint(8,9);auto event=juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),pixel,juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),1,0,0,0,0,panel.sketchCanvas.get(),panel.sketchCanvas.get(),juce::Time::getCurrentTime(),pixel,juce::Time::getCurrentTime(),1,true);panel.sketchCanvas->mouseDown(event);
    check(!panel.pickingSymmetryCentre&&std::abs(service->document().findSketch(sketch)->symmetryX-8)<1e-4&&std::abs(service->document().findSketch(sketch)->symmetryY-9)<1e-4,"Pick centre invokes native JUCE selection callback in local coordinates");
    // Partial overlaps must be controlled failures, never stacked coincident line segments.
    juce::String overlapSketch;service->createSketch("XY",0,overlapSketch,error);mutateSym(overlapSketch,R"({"mode":"both"})");const auto overlapRevision=service->document().revision();juce::String rejected;
    check(!service->addSketchLine(overlapSketch,-5,0,10,0,rejected,error)&&service->document().revision()==overlapRevision&&service->document().findSketch(overlapSketch)->entities.empty(),"Partially overlapping reflection rolls back the complete gesture");
    const auto beforeInvalid=service->document().revision();check(!mutateSym(sketch,R"({"mode":"invalid"})")&&service->document().revision()==beforeInvalid,"Invalid symmetry settings roll back atomically");
    for(const auto& ext:juce::StringArray{"djo","djc"})
    {const auto file=folder.getChildFile("mirror-axis."+ext);const auto before=juce::JSON::toString(service->document().sketchSymmetryState(sketch));check((ext=="djo"?service->save(file,error):service->document().exportJson(file,error)),"Mirror "+ext+" persistence write");CadCommandService loaded;check(loaded.load(file,error)&&juce::JSON::toString(loaded.document().sketchSymmetryState(sketch))==before,"Mirror "+ext+" persistence retains centre, linked state and axis references");}
    // Four T-slots: one quadrant is authored, other quadrants come from the stored symmetry relationships.
    service->newDocument();service->createSketch("XY",0,sketch,error);mutateSym(sketch,R"({"mode":"both"})");
    const double points[][2]{{0,13},{4,13},{4,17},{2.5,17},{2.5,20},{20,20},{20,2.5},{17,2.5},{17,4},{13,4},{13,0}};
    for(int i=0;i<10;++i)check(service->addSketchLine(sketch,points[i][0],points[i][1],points[i+1][0],points[i+1][1],first,error),"T-slot quadrant segment "+juce::String(i+1));
    mutateSym(sketch,R"({"mode":"off"})");service->addSketchCircle(sketch,0,0,3,circle,error);juce::String extrusion;check(service->document().findSketch(sketch)->entities.size()==41&&service->document().createExtrude(sketch,50,false,extrusion,error),"One-quadrant T-slot forms a closed profile accepted by existing Extrude");
    const auto source=service->document().findSketch(sketch)->entities.front().id;check(service->document().setSketchLineGeometry(sketch,source,0,12,4,12,error)&&!service->document().find(extrusion)->shape.IsNull(),"Source quadrant dimension edit rebuilds all quadrants and dependent extrusion");
    for(const auto& ext:juce::StringArray{"djo","djc"}){const auto file=folder.getChildFile("four-sided-t-slot."+ext);check(ext=="djo"?service->save(file,error):service->document().exportJson(file,error),"T-slot "+ext+" save");CadCommandService loaded;check(loaded.load(file,error)&&loaded.document().findSketch(sketch)->entities.size()==41&&!loaded.document().find(extrusion)->shape.IsNull(),"T-slot "+ext+" reload preserves linked profile and solid");}
    panel.refreshFromDocument(true);panel.enterSketch(sketch);panel.sketchPalette->restore(juce::JSON::parse(R"({"visible":true,"docked":true,"symmetryExpanded":true})"));panel.updateFloatingTools();panel.resized();panel.sketchCanvas->fitToContent();check(!panel.sketchPalette->getBounds().intersects(panel.snapPalette->getBounds()),"Expanded docked Symmetry toolbox coexists with Snap toolbar");check(!panel.selectionPalette->getBounds().intersects(panel.snapPalette->getBounds()),"Floating Selection and Snap controls coexist without overlap");const auto capture=panel.createComponentSnapshot(panel.getLocalBounds());if(auto stream=folder.getChildFile("four-sided-t-slot.png").createOutputStream()){stream->setPosition(0);stream->truncate();juce::PNGImageFormat().writeImageToStream(capture,*stream);}
    auto* r=new juce::DynamicObject();r->setProperty("checks",checks);r->setProperty("total",checks.size());r->setProperty("failed",failed);r->setProperty("ok",failed==0);r->setProperty("nativePointerInteraction",false);report=r;return failed==0;
}

#include "CadAdvancedSketchChecks.inc"

#include "CadSketchToolboxChecks.inc"

#include "CadSketchReferenceChecks.inc"

#include "CadPlacementWorkflowChecks.inc"

#include "CadConstructionChecks.inc"

#include "CadMainToolbarChecks.inc"

#include "CadSaveProtectionChecks.inc"

#include "CadWorkspaceNavigation.inc"

#include "CadWorkspaceConstruction.inc"

#include "CadWorkspaceNavigationChecks.inc"

void CadWorkspacePanel::startSurfaceCreation(const juce::String& method)
{
    const auto* source=service->document().find(selectedId);const auto picked=selection?selection->selected():djehuti::cad::CadPick{};
    if(source&&source->type!="sketch")selectedId.clear(); // Creation shortcuts always create; the property editor edits existing features.
    startTask(Task::modeling,"surface");modelingSettings.getDynamicObject()->setProperty("method",method);modelingPick="surfaceSource";
    if(method=="revolve"){auto axis=juce::JSON::parse(juce::JSON::toString(modelingSettings["axis"],false,17));axis.getDynamicObject()->setProperty("type",modelingSettings["profile"].toString().isEmpty()?"worldZ":"sketchV");modelingSettings.getDynamicObject()->setProperty("axis",axis);}
    if(method=="extrude")
    {djehuti::cad::CadSketchFrame frame;if(service->document().sketchFrame(modelingSettings["profile"].toString(),frame))modelingSettings.getDynamicObject()->setProperty("direction",juce::Array<juce::var>{frame.normal.X(),frame.normal.Y(),frame.normal.Z()});}
    rebuildTaskPanel(false);showModelingSources();updateToolbar();
    if(picked.valid()&&picked.edge>=0)pickSurfaceCurve(picked);
    setMessage("Select the source curves in the tree or connected edges in the viewport. Preview starts a live draft; Apply creates the surface, Cancel discards it.",0);
}

bool CadWorkspacePanel::pickSurfaceCurve(const djehuti::cad::CadPick& pick,const juce::String& entity)
{
    if(!juce::StringArray{"surfaceSource","surfaceSecond","surfaceAxis"}.contains(modelingPick))return false;
    if(!pick.valid()||pick.featureId==editingModelingId)return true;
    juce::String ignored;const auto values=readModelingForm(ignored);if(values.isObject())modelingSettings=values;
    const auto* sketch=service->document().findSketch(pick.featureId);auto* p=modelingSettings.getDynamicObject();
    if(modelingPick=="surfaceAxis")
    {
        if(!sketch){showError("Choose a straight sketch line in the model tree as the rotation axis.");return true;}
        const djehuti::cad::CadSketchEntity* line=nullptr;
        if(entity.isNotEmpty()){for(const auto& candidate:sketch->entities)if(candidate.id==entity&&candidate.type=="line")line=&candidate;}
        else for(const auto& candidate:sketch->entities)if(candidate.type=="line"){if(line){showError("Expand the sketch and select the individual axis line.");return true;}line=&candidate;}
        if(!line){showError("The rotation axis must be a straight sketch line.");return true;}
        auto axis=juce::JSON::parse(juce::JSON::toString(modelingSettings["axis"],false,17));if(!axis.isObject())axis=new juce::DynamicObject();axis.getDynamicObject()->setProperty("type","sketchLine");axis.getDynamicObject()->setProperty("sketch",sketch->id);axis.getDynamicObject()->setProperty("entity",line->id);p->setProperty("axis",axis);
    }
    else
    {
        const bool second=modelingPick=="surfaceSecond";auto ref=surfaceUiSource(modelingSettings,second);
        if(sketch)
        {
            if(ref["sketch"].toString()!=sketch->id){ref=new juce::DynamicObject();ref.getDynamicObject()->setProperty("sketch",sketch->id);ref.getDynamicObject()->setProperty("entities",juce::Array<juce::var>());}
            if(entity.isEmpty())ref.getDynamicObject()->setProperty("entities",juce::Array<juce::var>());
            else
            {
                const auto found=std::find_if(sketch->entities.begin(),sketch->entities.end(),[&](const auto& e){return e.id==entity;});if(found==sketch->entities.end()||found->construction){showError("Select an ordinary sketch curve; construction lines may be used as axes.");return true;}
                auto ids=ref["entities"];if(!ids.isArray())ids=juce::Array<juce::var>();bool removed=false;for(int i=0;i<ids.size();++i)if(ids[i].toString()==entity){ids.getArray()->remove(i);removed=true;break;}if(!removed)ids.append(entity);ref.getDynamicObject()->setProperty("entities",ids);if(ids.size()==0)ref=new juce::DynamicObject();
            }
            if(!second){p->setProperty("profile",ref["sketch"].toString());p->setProperty("profileEntities",ref["entities"].isArray()?ref["entities"]:juce::var(juce::Array<juce::var>()));}
        }
        else
        {
            if(pick.edge<0){showError("Select connected model edges in Edge mode, or choose a sketch in the tree.");return true;}
            auto* request=new juce::DynamicObject();request->setProperty("action","edges");request->setProperty("target",pick.featureId);const auto edges=service->chamferCommand(request);
            if(!(bool)edges["ok"]||pick.edge>=edges["edges"].size()){showError("The picked edge could not be resolved to a persistent reference.");return true;}
            if(ref["feature"].toString()!=pick.featureId){ref=new juce::DynamicObject();ref.getDynamicObject()->setProperty("feature",pick.featureId);ref.getDynamicObject()->setProperty("edges",juce::Array<juce::var>());}
            const auto token=edges["edges"][pick.edge]["reference"];auto ids=ref["edges"];bool removed=false;for(int i=0;i<ids.size();++i)if(ids[i]==token){ids.getArray()->remove(i);removed=true;break;}if(!removed)ids.append(token);ref.getDynamicObject()->setProperty("edges",ids);if(ids.size()==0)ref=new juce::DynamicObject();
            if(!second){p->setProperty("profile","");p->setProperty("profileEntities",juce::Array<juce::var>());}
        }
        p->setProperty(second?"secondSource":"source",ref);
    }
    clearModelingView();rebuildTaskPanel(false);showModelingSources();updateToolbar();
    if(surfacePreviewWanted){surfacePreviewDue=juce::Time::getMillisecondCounterHiRes()+250;wakeFrames();}return true;
}
