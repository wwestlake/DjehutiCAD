#pragma once
#include <JuceHeader.h>
// Native GL peers cover child popups; desktop tips also constrain to the active display.
// Scope lookup to this workspace so hidden workspaces do not create duplicate tips.
class CadTooltipWindow final : public juce::TooltipWindow
{
public:
    explicit CadTooltipWindow(juce::Component& owner):juce::TooltipWindow(nullptr,600),scope(&owner){}
    juce::String getTipFor(juce::Component& c) override
    {return scope!=nullptr&&scope->isShowing()&&(scope==&c||scope->isParentOf(&c))?juce::TooltipWindow::getTipFor(c):juce::String();}
    // The tip this window answers for a component, whether or not the application is in the foreground (a hover tip is only shown by the foreground
    // application, which an automated check cannot rely on): the same scope rule and the same tooltip client lookup as getTipFor.
    juce::String tipForAutomation(juce::Component& c)
    {
        if (scope == nullptr || !scope->isShowing() || !(scope == &c || scope->isParentOf(&c))) return {};
        for (auto* p = &c; p != nullptr; p = p->getParentComponent())
            if (auto* client = dynamic_cast<juce::TooltipClient*>(p)) { const auto tip = client->getTooltip(); if (tip.isNotEmpty()) return tip; }
        return {};
    }
private:
    juce::Component::SafePointer<juce::Component> scope;
};
