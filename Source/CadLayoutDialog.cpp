#include "CadLayoutDialog.h"
#include "CadDocument.h"
#include "CadManufacturing.h"

#include <algorithm>
#include <cmath>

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
