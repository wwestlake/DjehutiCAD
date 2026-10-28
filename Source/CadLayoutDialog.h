#pragma once

#include <JuceHeader.h>

#include <functional>
#include <memory>
#include <optional>

namespace djehuti::cad { class CadCommandService; }

// Manufacturing Layout workspace: printer profile, build plates, parts and quantities, manual and automatic arrangement,
// and the Bambu Studio project export. onChanged runs after the document's layout or colours change.
void showCadLayoutDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, std::function<void()> onChanged);

// Colour picker (RGB sliders, colour space, hex entry, named colours) for one CAD part's appearance colour.
// The colour is stored in the document, separately from the part's material.
void showCadColourDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::String& featureId, std::function<void()> onChanged);

// Generic colour dialog used by both: chosen == nullopt means "clear"; the callback is not called on cancel.
void showColourChooser(const juce::String& title, std::optional<juce::uint32> current, const juce::String& clearLabel, std::function<void(std::optional<juce::uint32>)> done);
