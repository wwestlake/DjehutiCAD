#pragma once

#include <JuceHeader.h>
#include "CadDocument.h"

namespace djehuti::cad
{
// Agent tool cad_drawing: 2D drawings of evaluated solids at true size (millimetres, 1:1), as data and as SVG.
//   face: the exact outline of one planar face - outer boundary and every hole (openings, cut-outs) - in the face's own
//         plane, seen from outside the body (mirror flips it). For flat patterns, cutting templates, gaskets, panels.
//   view: orthographic hidden-line views of a part (front, back, top, bottom, left, right, iso), visible edges solid
//         and, if asked, hidden edges dashed; several views are laid out on one sheet.
// A read operation: the document never changes.
juce::var drawingCommand(const CadCommandService& service, const juce::var& arguments);

// The same drawing for the UI: front, top and right views of one body written to an SVG file.
bool writePartDrawing(const CadCommandService& service, const juce::String& featureId, const juce::File& file, juce::String& error);
}
