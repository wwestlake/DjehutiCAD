#pragma once

#include <juce_core/juce_core.h>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <vector>

// Parametric lettering. One document feature type ("text") stored through the shared modeling command boundary:
//   text           the string; line breaks (\n) start new lines
//   font           "sans" | "condensed" | "monospaced" | "stencil" (bundled SIL OFL fonts, see Resources/fonts)
//   heightMm       capital-letter height
//   spacingPercent extra tracking as a percentage of the height; lineSpacingPercent: baseline pitch, percent of the height
//   align          "left" | "center" | "right" about the anchor point
//   operation      "extrude" (standalone solid) | "emboss" (raised on the target) | "engrave" (cut into the target)
//                  | "inlay" (recess in the target; a companion "inlay_body" feature carries the matching letter solid)
//   depthMm        thickness / raised height / engraving depth / recess depth
//   clearanceMm    inlay fit clearance: the inlay letters are inset by this on every side
//   reference      placement plane: {type XY|XZ|YZ|face, feature, face, reverse}; uMm/vMm/rotationDegrees place the text on it
//   target         body that is embossed, engraved or recessed; inlayOf: the recess feature an inlay_body belongs to
namespace djehuti::cad::text
{
inline bool isTextType(const juce::String& type) { return type == "text"; }
// Releases the loaded fonts; call before the application shuts JUCE down.
void releaseFonts();
juce::var defaults();
bool validate(const juce::var& parameters, juce::String& error);
juce::String operationLabel(const juce::String& operation);

struct LetterFaces
{
    std::vector<TopoDS_Face> faces;   // planar faces in the local XY plane (u = x, v = y), holes preserved, relative to the anchor
    double area = 0.0;
    double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
    int glyphs = 0;
};

// Converts the text into planar faces by the font outlines. Fails with a plain-language message when the text has no
// outlines, a font cannot be read, or an outline cannot be turned into valid planar geometry.
bool buildLetterFaces(const juce::var& parameters, LetterFaces& result, juce::String& error);

// Extrudes the faces from z = -below to z = +above (local frame). Inlay letters are inset by `inset` mm first.
TopoDS_Shape extrudeLetters(const LetterFaces& letters, double below, double above, double inset, juce::String& error);
}
