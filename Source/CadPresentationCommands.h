#pragma once

#include <JuceHeader.h>
#include "CadDocument.h"
#include "CadMotionRuntime.h"

namespace djehuti::cad
{
// Agent tool cad_appearance: per-part, per-instance and per-assembly appearance colours. Uses the same document
// operation as the Colour dialog (CadDocument::setAppearanceColour(s)); one undoable command per call.
juce::var appearanceCommand(CadCommandService& service, const juce::var& arguments);

// Agent tool cad_explode: exploded views (presentation data) and their animated display. Creating, updating and
// deleting views are undoable document commands; showing, animating and restoring change only the display.
juce::var explodeCommand(CadCommandService& service, CadMotionRuntime& runtime, const juce::var& arguments);
}
