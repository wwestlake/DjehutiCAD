#pragma once

#include <JuceHeader.h>
#include <memory>

namespace djehuti::cad { class CadCommandService; }

// Opens the shared Export... dialog (3MF, binary STL, STEP). preselected lists body or instance ids to check
// initially; empty checks every visible part of the modeled assembly.
void showCadExportDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::StringArray& preselected);

// Renders the Export dialog with the given mesh quality chosen and its triangle count measured, to a PNG (for documentation and checks).
// qualityKey: standard, fine, low, detail, game. Returns false if the dialog could not be built or measured.
bool renderCadExportDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, const juce::String& qualityKey, const juce::File& png);
