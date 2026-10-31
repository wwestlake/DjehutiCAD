#pragma once

#include <JuceHeader.h>
#include <functional>

// Unit-aware expression engine for parametric dimensions (Advanced Sketching, Order 4).
//
// Values are physical quantities stored in base units: lengths in millimetres, angles in radians. A quantity carries integer exponents
// of length and angle, so `3 mm * 2` is a length, `3 mm * 2 mm` an area, `sin(30 deg)` a plain number and `3 mm + 2 deg` is rejected.
// Grammar (lowest to highest precedence): a + b, a - b | a * b, a / b | -a, +a | a ^ b (right associative) | number [unit], name, name(args), (expr) [unit].
// A bare number is a plain number; the dimension that consumes it decides what it means (a length dimension reads millimetres, an angle degrees).
namespace djehuti::cad::expr
{
struct Quantity
{
    double value = 0.0;   // millimetres and radians
    int length = 0, angle = 0;
    bool isNumber() const { return length == 0 && angle == 0; }
    bool isLength() const { return length == 1 && angle == 0; }
    bool isAngle() const { return length == 0 && angle == 1; }
};

struct Result
{
    bool ok = false;
    Quantity quantity;
    juce::String error;                // plain language, names the offending part of the expression
    juce::StringArray references;      // the parameter names the expression uses, in order of first use
};

// Resolves a parameter name. Return false (with a message) for an unknown name or a parameter that itself failed.
using Lookup = std::function<bool(const juce::String& name, Quantity& out, juce::String& error)>;

Result evaluate(const juce::String& text, const Lookup& lookup);
// Parameter names an expression refers to, without evaluating it (empty for a syntax error).
juce::StringArray references(const juce::String& text);
// The expression with every use of the parameter `from` replaced by `to` (names only; units, functions and numbers are untouched).
juce::String renameReference(const juce::String& text, const juce::String& from, const juce::String& to);

// Names a parameter may not take: units, functions and constants.
bool isReservedName(const juce::String& name);
bool isValidParameterName(const juce::String& name, juce::String& error);

// Dimension helpers. A dimensionless value is read in the dimension's default unit (millimetres, degrees); any other unit mix is an error.
bool asLengthMm(const Quantity& q, double& mm, juce::String& error);
bool asAngleDegrees(const Quantity& q, double& degrees, juce::String& error);
juce::String describe(const Quantity& q);   // "length", "angle", "number", "area" ...

// Conversions and formatting for display. Units: length mm, cm, m, in, ft; angle deg, rad.
bool lengthUnitFactor(const juce::String& unit, double& mmPerUnit);
juce::String formatLength(double mm, const juce::String& unit, int decimals);    // "12.7 mm" / "0.5 in"
juce::String formatAngle(double degrees, const juce::String& unit, int decimals); // "45 deg" / "0.785 rad"
juce::String formatQuantity(const Quantity& q, const juce::String& lengthUnit, const juce::String& angleUnit, int lengthDecimals, int angleDecimals);
// A bare number typed by the user in the given display unit, written explicitly ("5" in inches -> "5 in") so changing the display unit never changes its meaning.
juce::String canonicalEntry(const juce::String& text, bool angle, const juce::String& lengthUnit, const juce::String& angleUnit);
}
