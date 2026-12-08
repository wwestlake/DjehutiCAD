#include "CadExpression.h"
#include <cmath>

namespace djehuti::cad::expr
{
namespace
{
constexpr double kPi = 3.14159265358979323846;

struct UnitDef { const char* name; double factor; int length, angle; };
const UnitDef kUnits[] = {
    { "um", 0.001, 1, 0 }, { "mm", 1.0, 1, 0 }, { "cm", 10.0, 1, 0 }, { "m", 1000.0, 1, 0 }, { "in", 25.4, 1, 0 }, { "inch", 25.4, 1, 0 }, { "inches", 25.4, 1, 0 },
    { "ft", 304.8, 1, 0 }, { "mil", 0.0254, 1, 0 }, { "thou", 0.0254, 1, 0 },
    { "deg", kPi / 180.0, 0, 1 }, { "degree", kPi / 180.0, 0, 1 }, { "degrees", kPi / 180.0, 0, 1 },
    { "rad", 1.0, 0, 1 }, { "radian", 1.0, 0, 1 }, { "radians", 1.0, 0, 1 },
    { "ea", 1.0, 0, 0 } };   // a plain number written explicitly (a count): "3 ea" is dimensionless, where a bare parameter value would read as millimetres
const char* const kFunctions[] = { "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sqrt", "abs", "min", "max", "round", "floor", "ceil", "pow", "exp", "ln", "log", "log10", "hypot", "sign" };

const UnitDef* findUnit(const juce::String& name) { for (const auto& u : kUnits) if (name == u.name) return &u; return nullptr; }
bool isFunction(const juce::String& name) { for (const auto* f : kFunctions) if (name == f) return true; return false; }
bool isConstant(const juce::String& name) { return name == "pi" || name == "e" || name == "tau"; }

struct Token { enum Kind { number, ident, op, end, bad } kind = end; juce::String text; double value = 0.0; int position = 0; };

std::vector<Token> tokenize(const juce::String& text, juce::String& error)
{
    std::vector<Token> out; const int n = text.length(); int i = 0;
    const auto isIdentStart = [](juce::juce_wchar c) { return juce::CharacterFunctions::isLetter(c) || c == '_'; };
    while (i < n)
    {
        const auto c = text[i];
        if (juce::CharacterFunctions::isWhitespace(c)) { ++i; continue; }
        Token t; t.position = i + 1;
        if (juce::CharacterFunctions::isDigit(c) || (c == '.' && i + 1 < n && juce::CharacterFunctions::isDigit(text[i + 1])))
        {
            const int start = i;
            while (i < n && juce::CharacterFunctions::isDigit(text[i])) ++i;
            if (i < n && text[i] == '.') { ++i; while (i < n && juce::CharacterFunctions::isDigit(text[i])) ++i; }
            if (i < n && (text[i] == 'e' || text[i] == 'E'))
            {
                int j = i + 1; if (j < n && (text[j] == '+' || text[j] == '-')) ++j;
                if (j < n && juce::CharacterFunctions::isDigit(text[j])) { while (j < n && juce::CharacterFunctions::isDigit(text[j])) ++j; i = j; }
            }
            t.kind = Token::number; t.text = text.substring(start, i); t.value = t.text.getDoubleValue(); out.push_back(t); continue;
        }
        if (isIdentStart(c))
        {
            const int start = i;
            while (i < n && (isIdentStart(text[i]) || juce::CharacterFunctions::isDigit(text[i]))) ++i;
            t.kind = Token::ident; t.text = text.substring(start, i); out.push_back(t); continue;
        }
        if (c == 0x00b0) { t.kind = Token::ident; t.text = "deg"; ++i; out.push_back(t); continue; }
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '(' || c == ')' || c == ',') { t.kind = Token::op; t.text = juce::String::charToString(c); ++i; out.push_back(t); continue; }
        error = "Unexpected character '" + juce::String::charToString(c) + "' at position " + juce::String(i + 1) + "."; return {};
    }
    Token e; e.kind = Token::end; e.position = n + 1; out.push_back(e);
    return out;
}

struct Parser
{
    const std::vector<Token>& tokens; const Lookup& lookup; size_t at = 0; juce::String error; juce::StringArray refs;

    const Token& peek() const { return tokens[at]; }
    bool isOp(const char* s) const { return peek().kind == Token::op && peek().text == s; }
    bool fail(const juce::String& message) { if (error.isEmpty()) error = message; return false; }
    bool finite(const Quantity& q, const juce::String& what) { if (!std::isfinite(q.value)) return fail("The result of " + what + " is not a finite number."); return true; }

    bool expression(Quantity& out)
    {
        if (!term(out)) return false;
        while (isOp("+") || isOp("-"))
        {
            const bool plus = peek().text == "+"; const int pos = peek().position; ++at; Quantity r;
            if (!term(r)) return false;
            if (out.length != r.length || out.angle != r.angle)
                return fail("Invalid units at position " + juce::String(pos) + ": cannot " + juce::String(plus ? "add" : "subtract") + " a " + describe(r) + " and a " + describe(out) + ".");
            out.value = plus ? out.value + r.value : out.value - r.value;
            if (!finite(out, "the sum")) return false;
        }
        return true;
    }
    bool term(Quantity& out)
    {
        if (!unary(out)) return false;
        while (isOp("*") || isOp("/"))
        {
            const bool times = peek().text == "*"; const int pos = peek().position; ++at; Quantity r;
            if (!unary(r)) return false;
            if (times) { out.value *= r.value; out.length += r.length; out.angle += r.angle; }
            else
            {
                if (r.value == 0.0) return fail("Division by zero at position " + juce::String(pos) + ".");
                out.value /= r.value; out.length -= r.length; out.angle -= r.angle;
            }
            if (!finite(out, times ? "the product" : "the quotient")) return false;
        }
        return true;
    }
    bool unary(Quantity& out)
    {
        if (isOp("-") || isOp("+")) { const bool negate = peek().text == "-"; ++at; if (!unary(out)) return false; if (negate) out.value = -out.value; return true; }
        return power(out);
    }
    bool power(Quantity& out)
    {
        if (!primary(out)) return false;
        if (isOp("^"))
        {
            const int pos = peek().position; ++at; Quantity e;
            if (!unary(e)) return false;   // right associative: 2^3^2 = 2^(3^2)
            return apply2("pow", out, e, pos);
        }
        return true;
    }
    bool apply2(const juce::String& fn, Quantity& a, const Quantity& b, int pos)
    {
        if (fn == "pow")
        {
            if (!b.isNumber()) return fail("Invalid units at position " + juce::String(pos) + ": an exponent must be a plain number, not a " + describe(b) + ".");
            if (a.isNumber()) { a.value = std::pow(a.value, b.value); }
            else
            {
                const double k = std::round(b.value);
                if (std::abs(b.value - k) > 1.0e-9) return fail("Invalid units at position " + juce::String(pos) + ": a " + describe(a) + " can only be raised to a whole-number power.");
                a.value = std::pow(a.value, k); a.length *= (int) k; a.angle *= (int) k;
            }
            if (!std::isfinite(a.value)) return fail("The power at position " + juce::String(pos) + " is not a finite number.");
            return true;
        }
        return fail("Unknown function " + fn + ".");
    }
    bool applyUnit(Quantity& q)
    {
        if (peek().kind != Token::ident) return true;
        const auto* u = findUnit(peek().text); if (u == nullptr) return true;
        ++at; q.value *= u->factor; q.length += u->length; q.angle += u->angle; return true;
    }
    bool primary(Quantity& out)
    {
        const Token t = peek();
        if (t.kind == Token::number) { ++at; out = {}; out.value = t.value; return applyUnit(out); }
        if (isOp("(")) { ++at; if (!expression(out)) return false; if (!isOp(")")) return fail("Missing ')' at position " + juce::String(peek().position) + "."); ++at; return applyUnit(out); }
        if (t.kind == Token::ident)
        {
            ++at;
            if (const auto* u = findUnit(t.text)) { out = {}; out.value = u->factor; out.length = u->length; out.angle = u->angle; return applyUnit(out); }
            if (tokens[at].kind == Token::op && tokens[at].text == "(") return call(t, out);
            if (isFunction(t.text)) return fail("The function " + t.text + " needs arguments, as in " + t.text + "(...), at position " + juce::String(t.position) + ".");
            if (t.text == "pi") { out = {}; out.value = kPi; return applyUnit(out); }
            if (t.text == "e") { out = {}; out.value = std::exp(1.0); return applyUnit(out); }
            if (t.text == "tau") { out = {}; out.value = 2.0 * kPi; return applyUnit(out); }
            refs.addIfNotAlreadyThere(t.text);
            juce::String why;
            if (!lookup || !lookup(t.text, out, why)) return fail(why.isNotEmpty() ? why : "Unknown parameter '" + t.text + "' at position " + juce::String(t.position) + ".");
            return applyUnit(out);
        }
        if (t.kind == Token::end) return fail("The expression ends unexpectedly; a value is missing after position " + juce::String(t.position - 1) + ".");
        return fail("Unexpected '" + t.text + "' at position " + juce::String(t.position) + ".");
    }
    bool call(const Token& nameToken, Quantity& out)
    {
        const auto& fn = nameToken.text;
        if (!isFunction(fn)) return fail("Unknown function '" + fn + "' at position " + juce::String(nameToken.position) + ".");
        ++at;   // (
        std::vector<Quantity> args;
        if (!isOp(")"))
        {
            for (;;) { Quantity a; if (!expression(a)) return false; args.push_back(a); if (isOp(",")) { ++at; continue; } break; }
        }
        if (!isOp(")")) return fail("Missing ')' after the arguments of " + fn + " at position " + juce::String(peek().position) + ".");
        ++at;
        const auto arity = [&](size_t lo, size_t hi) { if (args.size() < lo || args.size() > hi) return fail(fn + " takes " + (lo == hi ? juce::String((int) lo) : juce::String((int) lo) + " or more") + " argument(s), but " + juce::String((int) args.size()) + " were given."); return true; };
        const auto unitsError = [&](const juce::String& expected, const Quantity& got) { return fail("Invalid units: " + fn + " needs " + expected + ", but got a " + describe(got) + "."); };
        out = {};
        if (fn == "sin" || fn == "cos" || fn == "tan")
        {
            if (!arity(1, 1)) return false; if (!args[0].isAngle()) return unitsError("an angle such as 30 deg", args[0]);
            out.value = fn == "sin" ? std::sin(args[0].value) : fn == "cos" ? std::cos(args[0].value) : std::tan(args[0].value);
        }
        else if (fn == "asin" || fn == "acos" || fn == "atan")
        {
            if (!arity(1, 1)) return false; if (!args[0].isNumber()) return unitsError("a plain number", args[0]);
            if (fn != "atan" && std::abs(args[0].value) > 1.0) return fail(fn + " needs a value between -1 and 1, but got " + juce::String(args[0].value) + ".");
            out.value = fn == "asin" ? std::asin(args[0].value) : fn == "acos" ? std::acos(args[0].value) : std::atan(args[0].value); out.angle = 1;
        }
        else if (fn == "atan2")
        {
            if (!arity(2, 2)) return false; if (args[0].length != args[1].length || args[0].angle != args[1].angle) return unitsError("two values of the same kind", args[1]);
            out.value = std::atan2(args[0].value, args[1].value); out.angle = 1;
        }
        else if (fn == "sqrt")
        {
            if (!arity(1, 1)) return false;
            if (args[0].value < 0.0) return fail("sqrt of a negative value (" + juce::String(args[0].value) + ") is not a real number.");
            if ((args[0].length & 1) || (args[0].angle & 1)) return unitsError("a value whose units can be halved (a plain number or an area)", args[0]);
            out.value = std::sqrt(args[0].value); out.length = args[0].length / 2; out.angle = args[0].angle / 2;
        }
        else if (fn == "abs" || fn == "round" || fn == "floor" || fn == "ceil")
        {
            if (!arity(1, 1)) return false; out = args[0];
            out.value = fn == "abs" ? std::abs(out.value) : fn == "round" ? std::round(out.value) : fn == "floor" ? std::floor(out.value) : std::ceil(out.value);
        }
        else if (fn == "sign") { if (!arity(1, 1)) return false; out.value = args[0].value > 0 ? 1.0 : args[0].value < 0 ? -1.0 : 0.0; }
        else if (fn == "min" || fn == "max" || fn == "hypot")
        {
            if (!arity(2, 64)) return false;
            out = args[0];
            for (size_t k = 1; k < args.size(); ++k)
            {
                if (args[k].length != out.length || args[k].angle != out.angle) return unitsError("arguments of the same kind (" + describe(out) + ")", args[k]);
                if (fn == "min") out.value = std::min(out.value, args[k].value); else if (fn == "max") out.value = std::max(out.value, args[k].value); else out.value = std::hypot(out.value, args[k].value);
            }
            if (fn == "hypot" && args.size() > 2) { double s = 0; for (const auto& a : args) s += a.value * a.value; out.value = std::sqrt(s); }
        }
        else if (fn == "pow") { if (!arity(2, 2)) return false; out = args[0]; if (!apply2("pow", out, args[1], nameToken.position)) return false; }
        else
        {
            if (!arity(1, 1)) return false; if (!args[0].isNumber()) return unitsError("a plain number", args[0]);
            if ((fn == "ln" || fn == "log" || fn == "log10") && !(args[0].value > 0.0)) return fail(fn + " needs a value greater than zero, but got " + juce::String(args[0].value) + ".");
            out.value = fn == "exp" ? std::exp(args[0].value) : fn == "ln" ? std::log(args[0].value) : std::log10(args[0].value);
        }
        return finite(out, fn + "()");
    }
};
}

Result evaluate(const juce::String& text, const Lookup& lookup)
{
    Result r;
    if (text.trim().isEmpty()) { r.error = "The expression is empty."; return r; }
    juce::String tokenError; const auto tokens = tokenize(text, tokenError);
    if (tokens.empty()) { r.error = tokenError; return r; }
    Parser p { tokens, lookup };
    Quantity q;
    if (!p.expression(q)) { r.error = p.error; r.references = p.refs; return r; }
    if (p.peek().kind != Token::end) { r.error = "Unexpected '" + p.peek().text + "' at position " + juce::String(p.peek().position) + "."; r.references = p.refs; return r; }
    if (!std::isfinite(q.value)) { r.error = "The expression does not produce a finite number."; return r; }
    r.ok = true; r.quantity = q; r.references = p.refs; return r;
}

juce::StringArray references(const juce::String& text)
{
    juce::String error; const auto tokens = tokenize(text, error); juce::StringArray out;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const auto& t = tokens[i]; if (t.kind != Token::ident) continue;
        const bool called = i + 1 < tokens.size() && tokens[i + 1].kind == Token::op && tokens[i + 1].text == "(";
        if (called || findUnit(t.text) != nullptr || isConstant(t.text) || isFunction(t.text)) continue;
        out.addIfNotAlreadyThere(t.text);
    }
    return out;
}

juce::String renameReference(const juce::String& text, const juce::String& from, const juce::String& to)
{
    juce::String error; const auto tokens = tokenize(text, error);
    if (tokens.empty()) return text;
    juce::String out; int copied = 0;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const auto& t = tokens[i]; if (t.kind != Token::ident || t.text != from) continue;
        const bool called = i + 1 < tokens.size() && tokens[i + 1].kind == Token::op && tokens[i + 1].text == "(";
        if (called || findUnit(t.text) != nullptr || isConstant(t.text)) continue;
        out << text.substring(copied, t.position - 1) << to; copied = t.position - 1 + from.length();
    }
    out << text.substring(copied);
    return out;
}

bool isReservedName(const juce::String& name) { return findUnit(name) != nullptr || isFunction(name) || isConstant(name); }

bool isValidParameterName(const juce::String& name, juce::String& error)
{
    if (name.isEmpty()) { error = "A parameter needs a name."; return false; }
    if (!(juce::CharacterFunctions::isLetter(name[0]) || name[0] == '_')) { error = "A parameter name must start with a letter or underscore: '" + name + "'."; return false; }
    for (int i = 0; i < name.length(); ++i)
        if (!(juce::CharacterFunctions::isLetterOrDigit(name[i]) || name[i] == '_')) { error = "A parameter name may contain only letters, digits and underscores: '" + name + "'."; return false; }
    if (isReservedName(name)) { error = "'" + name + "' is a unit, function or constant and cannot be a parameter name."; return false; }
    return true;
}

juce::String describe(const Quantity& q)
{
    if (q.isNumber()) return "number";
    if (q.isLength()) return "length";
    if (q.isAngle()) return "angle";
    juce::String s;
    if (q.length != 0) s << "length^" << q.length;
    if (q.angle != 0) s << (s.isEmpty() ? "" : "*") << "angle^" << q.angle;
    if (q.length == 2 && q.angle == 0) return "area";
    if (q.length == 3 && q.angle == 0) return "volume";
    return s;
}

bool asLengthMm(const Quantity& q, double& mm, juce::String& error)
{
    if (q.isNumber() || q.isLength()) { mm = q.value; return true; }
    error = "Invalid units: a length is needed here, but the expression gives a " + describe(q) + ".";
    return false;
}

bool asAngleDegrees(const Quantity& q, double& degrees, juce::String& error)
{
    if (q.isNumber()) { degrees = q.value; return true; }
    if (q.isAngle()) { degrees = q.value * 180.0 / kPi; return true; }
    error = "Invalid units: an angle is needed here, but the expression gives a " + describe(q) + ".";
    return false;
}

bool lengthUnitFactor(const juce::String& unit, double& mmPerUnit)
{
    if (unit == "mm") mmPerUnit = 1.0; else if (unit == "cm") mmPerUnit = 10.0; else if (unit == "m") mmPerUnit = 1000.0; else if (unit == "in") mmPerUnit = 25.4; else if (unit == "ft") mmPerUnit = 304.8; else return false;
    return true;
}

namespace
{
juce::String trimmed(double v, int decimals)
{
    auto s = juce::String(v, juce::jlimit(0, 12, decimals));
    if (s.contains(".")) s = s.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    return s == "-0" || s.isEmpty() ? juce::String("0") : s;
}
}

juce::String formatLength(double mm, const juce::String& unit, int decimals)
{
    double f = 1.0; if (!lengthUnitFactor(unit, f)) return trimmed(mm, decimals) + " mm";
    return trimmed(mm / f, decimals) + " " + unit;
}

juce::String formatAngle(double degrees, const juce::String& unit, int decimals)
{
    if (unit == "rad") return trimmed(degrees * kPi / 180.0, decimals) + " rad";
    return trimmed(degrees, decimals) + " deg";
}

juce::String formatQuantity(const Quantity& q, const juce::String& lengthUnit, const juce::String& angleUnit, int lengthDecimals, int angleDecimals)
{
    if (q.isLength()) return formatLength(q.value, lengthUnit, lengthDecimals);
    if (q.isAngle()) return formatAngle(q.value * 180.0 / kPi, angleUnit, angleDecimals);
    if (q.isNumber()) return trimmed(q.value, juce::jmax(lengthDecimals, 3));
    return trimmed(q.value, lengthDecimals) + " (" + describe(q) + ")";
}

juce::String canonicalEntry(const juce::String& text, bool angle, const juce::String& lengthUnit, const juce::String& angleUnit)
{
    const auto t = text.trim(); juce::String error; const auto tokens = tokenize(t, error);
    if (tokens.size() == 2 && tokens[0].kind == Token::number) return t + " " + (angle ? (angleUnit == "rad" ? "rad" : "deg") : (lengthUnit.isEmpty() ? juce::String("mm") : lengthUnit));
    if (tokens.size() == 3 && tokens[0].kind == Token::op && tokens[0].text == "-" && tokens[1].kind == Token::number) return t + " " + (angle ? (angleUnit == "rad" ? "rad" : "deg") : (lengthUnit.isEmpty() ? juce::String("mm") : lengthUnit));
    return t;
}
}
