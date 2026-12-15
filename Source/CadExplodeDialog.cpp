#include "CadExplodeDialog.h"
#include "CadPresentationCommands.h"

namespace
{
using namespace djehuti::cad;
const juce::Colour kBackground(0xff171b20), kText(0xffd7dde3), kDim(0xff8b97a3), kError(0xffff8a80);

class ExplodeDialog final : public juce::Component, private juce::Timer
{
public:
    ExplodeDialog(std::shared_ptr<CadCommandService> s, std::shared_ptr<CadMotionRuntime> r) : service(std::move(s)), runtime(std::move(r))
    {
        const auto label = [this](juce::Label& l, const juce::String& t) { l.setText(t, juce::dontSendNotification); l.setColour(juce::Label::textColourId, kText); addAndMakeVisible(l); };
        label(viewLabel, "Exploded view"); label(nameLabel, "Name"); label(distLabel, "Distance (mm)"); label(scopeLabel, "Explode"); label(amountLabel, "Amount"); label(instLabel, "Part offset (mm)");
        message.setColour(juce::Label::textColourId, kDim); message.setJustificationType(juce::Justification::topLeft); addAndMakeVisible(message);
        addAndMakeVisible(views); addAndMakeVisible(name); addAndMakeVisible(scope); addAndMakeVisible(together); addAndMakeVisible(instances);
        for (auto* e : { &dx, &dy, &dz }) { e->setInputRestrictions(12, "-0123456789."); e->setText("0"); addAndMakeVisible(*e); }
        for (auto* w : { &axisX, &axisY, &axisZ }) { w->setToggleState(true, juce::dontSendNotification); addAndMakeVisible(*w); }
        axisX.setButtonText("X"); axisY.setButtonText("Y"); axisZ.setButtonText("Z");
        together.setButtonText("Subassembly moves as one piece");
        distance.setSliderStyle(juce::Slider::LinearHorizontal); distance.setRange(0.0, 1000.0, 1.0); distance.setValue(150.0, juce::dontSendNotification); distance.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
        amount.setSliderStyle(juce::Slider::LinearHorizontal); amount.setRange(0.0, 1.0, 0.01); amount.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
        addAndMakeVisible(distance); addAndMakeVisible(amount);
        for (auto* b : { &create, &update, &remove, &explode, &assemble, &setOffset, &clearOffsets }) addAndMakeVisible(*b);
        create.setButtonText("New view"); update.setButtonText("Apply to view"); remove.setButtonText("Delete view");
        explode.setButtonText("Explode"); assemble.setButtonText("Assemble"); setOffset.setButtonText("Set offset"); clearOffsets.setButtonText("Clear offsets");
        views.onChange = [this] { loadView(); };
        create.onClick = [this] { run(fields("create")); };
        update.onClick = [this] { if (!current().isEmpty()) run(fields("update")); };
        remove.onClick = [this] { if (!current().isEmpty()) run(object({ { "action", "delete" }, { "id", current() } })); };
        explode.onClick = [this] { ensureView(); if (!current().isEmpty()) run(object({ { "action", "animate" }, { "id", current() }, { "to", 1.0 }, { "seconds", 1.5 } })); };
        assemble.onClick = [this] { run(object({ { "action", "restore" }, { "seconds", 1.5 } })); };
        amount.onValueChange = [this] { if (!updatingAmount && !current().isEmpty()) run(object({ { "action", "show" }, { "id", current() }, { "amount", amount.getValue() } })); };
        setOffset.onClick = [this] { applyOffset(false); };
        clearOffsets.onClick = [this] { if (!current().isEmpty()) run(object({ { "action", "update" }, { "id", current() }, { "clearOverrides", true } })); };
        refresh(); setSize(520, 440); startTimerHz(5);
    }
    void paint(juce::Graphics& g) override { g.fillAll(kBackground); }
    void resized() override
    {
        auto r = getLocalBounds().reduced(14); const int h = 26, gap = 6;
        const auto row = [&](juce::Label& l, juce::Component& c) { auto line = r.removeFromTop(h); l.setBounds(line.removeFromLeft(130)); c.setBounds(line); r.removeFromTop(gap); };
        row(viewLabel, views); row(nameLabel, name); row(distLabel, distance); row(amountLabel, amount);
        { auto line = r.removeFromTop(h); scopeLabel.setBounds(line.removeFromLeft(130)); scope.setBounds(line); r.removeFromTop(gap); }
        { auto line = r.removeFromTop(h); line.removeFromLeft(130); together.setBounds(line.removeFromLeft(260)); axisX.setBounds(line.removeFromLeft(48)); axisY.setBounds(line.removeFromLeft(48)); axisZ.setBounds(line.removeFromLeft(48)); r.removeFromTop(gap); }
        { auto line = r.removeFromTop(h); create.setBounds(line.removeFromLeft(110)); line.removeFromLeft(6); update.setBounds(line.removeFromLeft(120)); line.removeFromLeft(6); remove.setBounds(line.removeFromLeft(110)); r.removeFromTop(gap); }
        { auto line = r.removeFromTop(h); explode.setBounds(line.removeFromLeft(110)); line.removeFromLeft(6); assemble.setBounds(line.removeFromLeft(110)); r.removeFromTop(gap * 2); }
        { auto line = r.removeFromTop(h); instLabel.setBounds(line.removeFromLeft(130)); instances.setBounds(line); r.removeFromTop(gap); }
        { auto line = r.removeFromTop(h); line.removeFromLeft(130); dx.setBounds(line.removeFromLeft(62)); line.removeFromLeft(4); dy.setBounds(line.removeFromLeft(62)); line.removeFromLeft(4); dz.setBounds(line.removeFromLeft(62)); line.removeFromLeft(8); setOffset.setBounds(line.removeFromLeft(90)); line.removeFromLeft(6); clearOffsets.setBounds(line.removeFromLeft(100)); r.removeFromTop(gap); }
        message.setBounds(r);
    }
private:
    using Pair = std::pair<const char*, juce::var>;
    static juce::var object(std::initializer_list<Pair> items) { auto* o = new juce::DynamicObject(); for (const auto& [k, v] : items) o->setProperty(k, v); return juce::var(o); }
    juce::String current() const { const auto id = views.getSelectedId(); return id > 0 && id <= ids.size() ? ids[id - 1] : juce::String(); }
    juce::var fields(const juce::String& action)
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty("action", action); if (action == "update") o->setProperty("id", current());
        if (name.getText().isNotEmpty()) o->setProperty("name", name.getText());
        o->setProperty("distance", distance.getValue());
        juce::Array<juce::var> axes; axes.add(axisX.getToggleState() ? 1.0 : 0.0); axes.add(axisY.getToggleState() ? 1.0 : 0.0); axes.add(axisZ.getToggleState() ? 1.0 : 0.0);
        o->setProperty("axes", axes);
        const auto sel = scope.getSelectedId();
        juce::Array<juce::var> groups, none;
        if (sel > 1 && sel - 2 < assemblyIds.size()) { groups.add(assemblyIds[sel - 2]); o->setProperty("assemblies", groups); if (together.getToggleState()) o->setProperty("together", groups); else o->setProperty("together", none); }
        else { o->setProperty("assemblies", none); o->setProperty("together", none); o->setProperty("instances", none); }
        return juce::var(o.get());
    }
    void ensureView() { if (current().isEmpty()) run(fields("create")); }
    void applyOffset(bool)
    {
        const auto sel = instances.getSelectedId();
        if (current().isEmpty() || sel < 1 || sel > instanceIds.size()) { message.setText("Choose a view and a part first.", juce::dontSendNotification); return; }
        juce::Array<juce::var> d; d.add(dx.getText().getDoubleValue()); d.add(dy.getText().getDoubleValue()); d.add(dz.getText().getDoubleValue());
        auto* ov = new juce::DynamicObject(); ov->setProperty(instanceIds[sel - 1], d);
        run(object({ { "action", "update" }, { "id", current() }, { "overrides", juce::var(ov) } }));
    }
    void run(const juce::var& args)
    {
        const auto r = explodeCommand(*service, *runtime, args);
        if (!(bool) r.getProperty("ok", false)) message.setText(r.getProperty("error", "Failed.").toString(), juce::dontSendNotification);
        else message.setText({}, juce::dontSendNotification);
        message.setColour(juce::Label::textColourId, (bool) r.getProperty("ok", false) ? kDim : kError);
        const auto newId = r.getProperty("id", "").toString();
        refresh(newId);
    }
    void refresh(const juce::String& select = {})
    {
        const auto keep = select.isNotEmpty() ? select : current();
        const auto& doc = service->document();
        ids.clear(); views.clear(juce::dontSendNotification);
        int sel = 0, i = 1;
        for (const auto& v : doc.presentationData().views) { ids.add(v.id); views.addItem(v.name + "  (" + v.id + ")", i); if (v.id == keep) sel = i; ++i; }
        if (sel == 0 && ids.size() > 0) sel = 1;
        if (sel > 0) views.setSelectedId(sel, juce::dontSendNotification);
        scope.clear(juce::dontSendNotification); assemblyIds.clear(); scope.addItem("Whole assembly", 1);
        int k = 2; for (const auto& g : doc.mechanicsData().assemblies) { scope.addItem("Only " + g.name, k++); assemblyIds.add(g.id); }
        instances.clear(juce::dontSendNotification); instanceIds.clear(); k = 1;
        for (const auto& inst : doc.mechanicsData().instances) { instances.addItem(inst.name, k++); instanceIds.add(inst.id); }
        scope.setSelectedId(1, juce::dontSendNotification);
        loadView();
    }
    void loadView()
    {
        const auto* v = service->document().presentationData().find(current());
        if (v == nullptr) { message.setText("No exploded view yet. Press New view, or Explode to make one from the whole assembly.", juce::dontSendNotification); return; }
        name.setText(v->name, juce::dontSendNotification); distance.setValue(v->distance, juce::dontSendNotification);
        axisX.setToggleState(v->axes[0] > 0, juce::dontSendNotification); axisY.setToggleState(v->axes[1] > 0, juce::dontSendNotification); axisZ.setToggleState(v->axes[2] > 0, juce::dontSendNotification);
        int sel = 1; if (v->assemblies.size() == 1) for (int i = 0; i < assemblyIds.size(); ++i) if (assemblyIds[i] == v->assemblies[0]) sel = i + 2;
        scope.setSelectedId(sel, juce::dontSendNotification); together.setToggleState(v->together.size() > 0, juce::dontSendNotification);
    }
    void timerCallback() override
    {
        const auto s = runtime->explodeStatus();
        if (s.viewId == current() || s.animating) { updatingAmount = true; amount.setValue(s.amount, juce::dontSendNotification); updatingAmount = false; }
    }

    std::shared_ptr<CadCommandService> service; std::shared_ptr<CadMotionRuntime> runtime;
    juce::StringArray ids, assemblyIds, instanceIds;
    juce::Label viewLabel, nameLabel, distLabel, scopeLabel, amountLabel, instLabel, message;
    juce::ComboBox views, scope, instances; juce::TextEditor name, dx, dy, dz;
    juce::Slider distance, amount; juce::ToggleButton together, axisX, axisY, axisZ;
    juce::TextButton create, update, remove, explode, assemble, setOffset, clearOffsets;
    bool updatingAmount = false;
};
}

void showCadExplodeDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, std::shared_ptr<djehuti::cad::CadMotionRuntime> runtime)
{
    if (service == nullptr || runtime == nullptr) return;
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new ExplodeDialog(std::move(service), std::move(runtime)));
    options.dialogTitle = "Exploded View"; options.dialogBackgroundColour = kBackground; options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true; options.resizable = false;
    options.launchAsync();
}
