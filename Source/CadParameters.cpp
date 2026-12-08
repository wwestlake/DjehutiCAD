// Advanced Sketching Order 4: named parameters, expression-driven dimensions, reference dimensions and the display settings.
// Every edit is one CadDocument::mutate command: the parameters are evaluated in dependency order, the dimensions that use them take their new values,
// the affected sketches are re-solved and the dependent solids rebuild through the normal regeneration. Any failure restores the document untouched.
#include "CadDocument.h"
#include "CadSketchSolver.h"
#include <set>

namespace djehuti::cad
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kMinimumRadius = 1.0e-6;

const CadSketchEntity* entityOf(const CadSketch& sketch, const juce::String& token)
{
    const auto id = token.upToFirstOccurrenceOf(":", false, false);
    for (const auto& e : sketch.entities) if (e.id == id) return &e;
    return nullptr;
}
bool pointOf(const CadSketch& sketch, const juce::String& token, double& x, double& y)
{
    const auto* e = entityOf(sketch, token); if (e == nullptr) return false;
    const auto suffix = token.contains(":") ? token.fromFirstOccurrenceOf(":", false, false) : juce::String();
    const bool hasEnd = e->type == "line" || e->type == "arc" || e->type == "bezier" || e->type == "spline";
    if (suffix == "p2" && hasEnd) { x = e->x2; y = e->y2; return true; }
    if (suffix == "c1" && (e->type == "arc" || e->type == "bezier")) { x = e->cx1; y = e->cy1; return true; }
    if (suffix == "c2" && e->type == "bezier") { x = e->cx2; y = e->cy2; return true; }
    if (e->type == "arc" && suffix.isEmpty()) { x = e->cx1; y = e->cy1; return true; }   // a bare arc names its centre, like a circle
    x = e->x1; y = e->y1; return true;
}
bool isPoint(const CadSketch& sketch, const juce::String& token)
{
    const auto* e = entityOf(sketch, token); if (e == nullptr) return false;
    return token.contains(":") || e->type == "point" || e->type == "circle" || e->type == "ellipse" || e->type == "arc";
}

// A value typed as a plain number with an optional unit ("12", "-3.5 mm", "45 deg") is a literal; anything else is a formula that is kept.
bool isPlainLiteral(const juce::String& text)
{
    auto t = text.trim(); if (t.startsWithChar('-') || t.startsWithChar('+')) t = t.substring(1).trimStart();
    if (t.isEmpty() || !(juce::CharacterFunctions::isDigit(t[0]) || t[0] == '.')) return false;
    int i = 0;
    while (i < t.length() && (juce::CharacterFunctions::isDigit(t[i]) || t[i] == '.')) ++i;
    if (i < t.length() && (t[i] == 'e' || t[i] == 'E') && i + 1 < t.length() && (juce::CharacterFunctions::isDigit(t[i + 1]) || t[i + 1] == '-' || t[i + 1] == '+')) { ++i; if (t[i] == '-' || t[i] == '+') ++i; while (i < t.length() && juce::CharacterFunctions::isDigit(t[i])) ++i; }
    for (; i < t.length(); ++i) if (!(juce::CharacterFunctions::isLetter(t[i]) || juce::CharacterFunctions::isWhitespace(t[i]) || t[i] == 0x00b0)) return false;
    return true;
}

bool isAngleType(const juce::String& type) { return type == "angle"; }

juce::String kindName(const expr::Quantity& q) { return expr::describe(q); }

bool validValue(const CadSketchConstraint& c, double value, juce::String& error)
{
    const auto name = sketchsolver::describe(c).upToFirstOccurrenceOf(" on ", false, false);
    if (!std::isfinite(value)) { error = name + " does not evaluate to a finite number."; return false; }
    if (isAngleType(c.type)) { if (std::abs(value) > 360.0) { error = name + ": an angle must be between -360 and 360 degrees, but the value is " + juce::String(value, 3) + " deg."; return false; } return true; }
    if (!(value > 0.0)) { error = name + ": a dimension must be greater than zero, but the value is " + juce::String(value, 4) + " mm."; return false; }
    if ((c.type == "radius" || c.type == "diameter") && (c.type == "diameter" ? value / 2.0 : value) < kMinimumRadius) { error = name + ": the circle radius must be at least 0.000001 mm."; return false; }
    return true;
}
}

namespace sketchsolver
{
bool measure(const CadSketch& sketch, const CadSketchConstraint& c, double& value, juce::String& error)
{
    const auto* first = entityOf(sketch, c.firstEntity);
    if (first == nullptr) { error = "Dimension " + c.id + " refers to missing geometry: " + c.firstEntity + "."; return false; }
    const auto type = c.type;
    if (type == "length" || type == "distance")
    {
        if (first->type != "line") { error = "A length dimension needs a line."; return false; }
        value = std::hypot(first->x2 - first->x1, first->y2 - first->y1); return true;
    }
    if (type == "radius" || type == "diameter")
    {
        if (first->type != "circle" && first->type != "arc") { error = "A radius or diameter dimension needs a circle or an arc."; return false; }
        value = type == "diameter" ? first->radius * 2.0 : first->radius; return true;
    }
    if (type == "hdistance" || type == "vdistance" || type == "pdistance")
    {
        double ax = 0, ay = 0, bx = 0, by = 0;
        if (!pointOf(sketch, c.firstEntity, ax, ay) || !pointOf(sketch, c.secondEntity, bx, by)) { error = "A distance dimension needs two points (line ends, circle or arc centres, points)."; return false; }
        if (!isPoint(sketch, c.firstEntity) || !isPoint(sketch, c.secondEntity)) { error = "A distance dimension is between points: pick line ends (Shift-click a vertex), centres or points."; return false; }
        value = type == "hdistance" ? std::abs(bx - ax) : type == "vdistance" ? std::abs(by - ay) : std::hypot(bx - ax, by - ay); return true;
    }
    if (type == "linedistance")
    {
        double px = 0, py = 0; const auto* line = entityOf(sketch, c.secondEntity);
        if (!pointOf(sketch, c.firstEntity, px, py) || line == nullptr || line->type != "line" || !isPoint(sketch, c.firstEntity)) { error = "A distance to a line needs a point and a line."; return false; }
        if (line == first) { error = "A line's own end is already on the line."; return false; }
        const double dx = line->x2 - line->x1, dy = line->y2 - line->y1, l = std::hypot(dx, dy);
        if (l < 1.0e-12) { error = "The line is degenerate."; return false; }
        value = std::abs((dx * (py - line->y1) - dy * (px - line->x1)) / l); return true;
    }
    if (type == "angle")
    {
        const auto* second = c.secondEntity.isEmpty() ? nullptr : entityOf(sketch, c.secondEntity);
        if (second == nullptr && first->type == "line") { value = std::atan2(first->y2 - first->y1, first->x2 - first->x1) * 180.0 / kPi; return true; }
        if (second == nullptr && first->type == "arc")
        {
            double sweep = std::atan2(first->y2 - first->cy1, first->x2 - first->cx1) - std::atan2(first->y1 - first->cy1, first->x1 - first->cx1);
            while (sweep <= 0.0) sweep += 2.0 * kPi;
            value = sweep * 180.0 / kPi; return true;
        }
        if (second != nullptr && first->type == "line" && second->type == "line" && first != second)
        {
            const double ax = first->x2 - first->x1, ay = first->y2 - first->y1, bx = second->x2 - second->x1, by = second->y2 - second->y1;
            value = std::atan2(ax * by - ay * bx, ax * bx + ay * by) * 180.0 / kPi; return true;
        }
        error = "An angle dimension needs a line, an arc (its sweep) or two different lines."; return false;
    }
    error = "Unknown dimension type: " + type; return false;
}
}

// ---- Parameters ------------------------------------------------------------------------------------------------------------------------------------

bool CadDocument::evaluateParameters(const std::vector<CadParameter>& list, std::map<juce::String, ParameterValue>& values, juce::StringArray& order) const
{
    values.clear(); order.clear();
    std::map<juce::String, const CadParameter*> byName; for (const auto& p : list) byName[p.name] = &p;
    juce::StringArray stack; bool allOk = true;
    std::function<bool(const juce::String&)> evaluateOne = [&](const juce::String& name) -> bool
    {
        auto done = values.find(name); if (done != values.end()) return done->second.ok;
        const auto* p = byName[name]; ParameterValue result;
        stack.add(name);
        const auto lookup = [&](const juce::String& other, expr::Quantity& out, juce::String& why) -> bool
        {
            if (byName.find(other) == byName.end()) { why = "Unknown parameter '" + other + "' in '" + p->expression + "'."; return false; }
            if (stack.contains(other))
            {
                juce::StringArray cycle; bool on = false; for (const auto& s : stack) { if (s == other) on = true; if (on) cycle.add(s); } cycle.add(other);
                why = "Circular dependency: " + cycle.joinIntoString(" -> ") + "."; return false;
            }
            if (!evaluateOne(other)) { why = "Parameter '" + other + "' is invalid: " + values[other].error; return false; }
            out = values[other].quantity; return true;
        };
        const auto r = expr::evaluate(p->expression, lookup);
        stack.remove(stack.size() - 1);
        result.ok = r.ok; result.quantity = r.quantity; result.error = r.ok ? juce::String() : r.error;
        values[name] = result; order.add(name);
        return result.ok;
    };
    for (const auto& p : list) if (!evaluateOne(p.name)) allOk = false;
    return allOk;
}

bool CadDocument::evaluateDimension(const CadSketchConstraint& c, const std::map<juce::String, ParameterValue>& values, double& value, juce::String& error) const
{
    const auto lookup = [&](const juce::String& name, expr::Quantity& out, juce::String& why) -> bool
    {
        const auto found = values.find(name);
        if (found == values.end()) { why = "Unknown parameter '" + name + "' in dimension " + c.id + " (" + c.expression + ")."; return false; }
        if (!found->second.ok) { why = "Parameter '" + name + "' is invalid: " + found->second.error; return false; }
        out = found->second.quantity; return true;
    };
    const auto r = expr::evaluate(c.expression, lookup);
    if (!r.ok) { error = "Dimension " + c.id + " (" + c.expression + "): " + r.error; return false; }
    juce::String why;
    if (isAngleType(c.type) ? !expr::asAngleDegrees(r.quantity, value, why) : !expr::asLengthMm(r.quantity, value, why)) { error = "Dimension " + c.id + " (" + c.expression + "): " + why; return false; }
    return validValue(c, value, error);
}

bool CadDocument::applyParameters(juce::String& error)
{
    std::map<juce::String, ParameterValue> values; juce::StringArray order;
    if (!evaluateParameters(parameters, values, order))
    {
        for (const auto& name : order) { const auto& v = values[name]; if (!v.ok) { error = "Parameter '" + name + "': " + v.error; return false; } }
        error = "A parameter could not be evaluated."; return false;
    }
    for (auto& sketch : sketches)
    {
        bool touched = false;
        for (auto& c : sketch.constraints)
        {
            if (c.expression.isEmpty()) continue;
            double v = 0.0; juce::String why;
            if (!evaluateDimension(c, values, v, why)) { error = "Sketch " + sketch.id + ": " + why; return false; }
            if (std::abs(v - c.value) > 1.0e-12) { c.value = v; touched = true; }
        }
        if (touched || (forcedSketch.isNotEmpty() && forcedSketch == sketch.id))
        {
            juce::String why;
            if (!solveSketch(sketch, why)) { error = "Sketch " + sketch.id + " cannot satisfy the new dimensions: " + why; return false; }
        }
    }
    return applyFeatureExpressions(values, error);
}

namespace
{
juce::StringArray dependentsOf(const juce::String& name, const std::vector<CadParameter>& parameters, const std::vector<CadSketch>& sketches, const std::vector<CadFeatureExpression>& featureExpressions)
{
    juce::StringArray out;
    for (const auto& p : parameters) if (p.name != name && expr::references(p.expression).contains(name)) out.add("parameter " + p.name);
    for (const auto& s : sketches) for (const auto& c : s.constraints) if (c.expression.isNotEmpty() && expr::references(c.expression).contains(name)) out.add(s.id + " / " + c.id);
    for (const auto& f : featureExpressions) if (expr::references(f.expression).contains(name)) out.add(f.feature + " / " + f.property);
    return out;
}
}

bool CadDocument::addParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        if (!expr::isValidParameterName(name, e)) return false;
        for (const auto& p : parameters) if (p.name == name) { e = "A parameter named '" + name + "' already exists."; return false; }
        if (expression.trim().isEmpty()) { e = "Parameter '" + name + "' needs an expression or a value, such as 3 mm."; return false; }
        parameters.push_back({ name, expr::canonicalEntry(expression, false, "mm", "deg"), description });
        return applyParameters(e);
    }, error);
}

bool CadDocument::setParameter(const juce::String& name, const juce::String& expression, const juce::String& description, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        for (auto& p : parameters)
        {
            if (p.name != name) continue;
            if (expression.trim().isEmpty()) { e = "Parameter '" + name + "' needs an expression or a value."; return false; }
            p.expression = expr::canonicalEntry(expression, false, "mm", "deg"); p.description = description;
            return applyParameters(e);
        }
        e = "Unknown parameter: " + name; return false;
    }, error);
}

bool CadDocument::renameParameter(const juce::String& name, const juce::String& newName, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        if (!expr::isValidParameterName(newName, e)) return false;
        bool found = false;
        for (const auto& p : parameters) { if (p.name == newName && newName != name) { e = "A parameter named '" + newName + "' already exists."; return false; } if (p.name == name) found = true; }
        if (!found) { e = "Unknown parameter: " + name; return false; }
        for (auto& p : parameters) { if (p.name == name) p.name = newName; p.expression = expr::renameReference(p.expression, name, newName); }
        for (auto& s : sketches) for (auto& c : s.constraints) if (c.expression.isNotEmpty()) c.expression = expr::renameReference(c.expression, name, newName);
        for (auto& f : featureExpressions) f.expression = expr::renameReference(f.expression, name, newName);
        return applyParameters(e);
    }, error);
}

bool CadDocument::deleteParameter(const juce::String& name, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        const auto it = std::find_if(parameters.begin(), parameters.end(), [&](const auto& p) { return p.name == name; });
        if (it == parameters.end()) { e = "Unknown parameter: " + name; return false; }
        const auto users = dependentsOf(name, parameters, sketches, featureExpressions);
        if (!users.isEmpty()) { e = "Parameter '" + name + "' is still used by " + users.joinIntoString(", ") + ". Change or remove those first."; return false; }
        parameters.erase(it);
        return applyParameters(e);
    }, error);
}

bool CadDocument::setDisplaySettings(const CadDisplaySettings& settings, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        double f = 1.0;
        if (!expr::lengthUnitFactor(settings.lengthUnit, f)) { e = "Unknown length unit '" + settings.lengthUnit + "' (use mm, cm, m, in or ft)."; return false; }
        if (settings.angleUnit != "deg" && settings.angleUnit != "rad") { e = "Unknown angle unit '" + settings.angleUnit + "' (use deg or rad)."; return false; }
        if (settings.lengthDecimals < 0 || settings.lengthDecimals > 9 || settings.angleDecimals < 0 || settings.angleDecimals > 9) { e = "Displayed precision must be between 0 and 9 decimals."; return false; }
        display = settings; return true;   // display only: stored geometry and every expression keep their meaning
    }, error);
}

juce::var CadDocument::parameterReport() const
{
    std::map<juce::String, ParameterValue> values; juce::StringArray order;
    const bool ok = evaluateParameters(parameters, values, order);
    juce::Array<juce::var> list;
    for (const auto& p : parameters)
    {
        auto* o = new juce::DynamicObject(); const auto& v = values[p.name];
        o->setProperty("name", p.name); o->setProperty("expression", p.expression); o->setProperty("description", p.description);
        o->setProperty("ok", v.ok); o->setProperty("error", v.error);
        if (v.ok)
        {
            o->setProperty("value", v.quantity.value); o->setProperty("kind", kindName(v.quantity));
            o->setProperty("text", expr::formatQuantity(v.quantity, display.lengthUnit, display.angleUnit, display.lengthDecimals, display.angleDecimals));
        }
        juce::Array<juce::var> users; for (const auto& u : dependentsOf(p.name, parameters, sketches, featureExpressions)) users.add(u);
        o->setProperty("usedBy", juce::var(users)); list.add(juce::var(o));
    }
    juce::Array<juce::var> orderList; for (const auto& n : order) orderList.add(n);
    auto* d = new juce::DynamicObject(); d->setProperty("lengthUnit", display.lengthUnit); d->setProperty("angleUnit", display.angleUnit); d->setProperty("lengthDecimals", display.lengthDecimals); d->setProperty("angleDecimals", display.angleDecimals);
    auto* r = new juce::DynamicObject(); r->setProperty("ok", ok); r->setProperty("parameters", juce::var(list)); r->setProperty("evaluationOrder", juce::var(orderList)); r->setProperty("display", juce::var(d));
    return juce::var(r);
}

juce::var CadDocument::evaluateExpression(const juce::String& expression, const juce::String& as) const
{
    std::map<juce::String, ParameterValue> values; juce::StringArray order; evaluateParameters(parameters, values, order);
    const auto lookup = [&](const juce::String& name, expr::Quantity& out, juce::String& why) -> bool
    {
        const auto found = values.find(name);
        if (found == values.end()) { why = "Unknown parameter '" + name + "'."; return false; }
        if (!found->second.ok) { why = "Parameter '" + name + "' is invalid: " + found->second.error; return false; }
        out = found->second.quantity; return true;
    };
    const auto text = expr::canonicalEntry(expression, as == "angle", display.lengthUnit, display.angleUnit);
    const auto r = expr::evaluate(text, lookup);
    auto* o = new juce::DynamicObject(); o->setProperty("expression", text); o->setProperty("ok", r.ok); o->setProperty("error", r.error);
    juce::Array<juce::var> refs; for (const auto& n : r.references) refs.add(n); o->setProperty("references", juce::var(refs));
    if (r.ok)
    {
        double v = 0.0; juce::String why; expr::Quantity q = r.quantity;
        if (as == "length") { if (!expr::asLengthMm(q, v, why)) { o->setProperty("ok", false); o->setProperty("error", why); } else { o->setProperty("value", v); o->setProperty("text", expr::formatLength(v, display.lengthUnit, display.lengthDecimals)); } }
        else if (as == "angle") { if (!expr::asAngleDegrees(q, v, why)) { o->setProperty("ok", false); o->setProperty("error", why); } else { o->setProperty("value", v); o->setProperty("text", expr::formatAngle(v, display.angleUnit, display.angleDecimals)); } }
        else { o->setProperty("value", q.value); o->setProperty("text", expr::formatQuantity(q, display.lengthUnit, display.angleUnit, display.lengthDecimals, display.angleDecimals)); }
        o->setProperty("kind", kindName(q));
    }
    return juce::var(o);
}

// ---- Storage ---------------------------------------------------------------------------------------------------------------------------------------

juce::String CadDocument::serializeParameters() const
{
    auto* root = new juce::DynamicObject(); root->setProperty("version", 1);
    juce::Array<juce::var> list;
    for (const auto& p : parameters) { auto* o = new juce::DynamicObject(); o->setProperty("name", p.name); o->setProperty("expression", p.expression); o->setProperty("description", p.description); list.add(juce::var(o)); }
    root->setProperty("parameters", juce::var(list));
    if (!featureExpressions.empty())
    {
        juce::Array<juce::var> fe;
        for (const auto& f : featureExpressions) { auto* o = new juce::DynamicObject(); o->setProperty("feature", f.feature); o->setProperty("property", f.property); o->setProperty("expression", f.expression); fe.add(juce::var(o)); }
        root->setProperty("featureExpressions", juce::var(fe));
    }
    auto* d = new juce::DynamicObject(); d->setProperty("lengthUnit", display.lengthUnit); d->setProperty("angleUnit", display.angleUnit); d->setProperty("lengthDecimals", display.lengthDecimals); d->setProperty("angleDecimals", display.angleDecimals);
    root->setProperty("display", juce::var(d));
    return juce::JSON::toString(juce::var(root), false, 17);
}

bool CadDocument::deserializeParameters(const juce::var& data, juce::String& error)
{
    parameters.clear(); featureExpressions.clear(); display = {};
    auto* root = data.getDynamicObject(); if (root == nullptr) return true;   // documents from before Order 4 have no parameters
    if (auto* list = root->getProperty("parameters").getArray())
        for (const auto& v : *list)
        {
            auto* o = v.getDynamicObject(); if (o == nullptr) continue;
            CadParameter p; p.name = o->getProperty("name").toString(); p.expression = o->getProperty("expression").toString(); p.description = o->getProperty("description").toString();
            if (!expr::isValidParameterName(p.name, error)) { parameters.clear(); return false; }
            for (const auto& other : parameters) if (other.name == p.name) { error = "The document defines the parameter '" + p.name + "' twice."; parameters.clear(); return false; }
            parameters.push_back(p);
        }
    if (auto* list = root->getProperty("featureExpressions").getArray())
        for (const auto& v : *list)
        {
            auto* o = v.getDynamicObject(); if (o == nullptr) continue;
            featureExpressions.push_back({ o->getProperty("feature").toString(), o->getProperty("property").toString(), o->getProperty("expression").toString() });
        }
    if (auto* d = root->getProperty("display").getDynamicObject())
    {
        CadDisplaySettings s; double f = 1.0;
        s.lengthUnit = d->getProperty("lengthUnit").toString(); s.angleUnit = d->getProperty("angleUnit").toString();
        s.lengthDecimals = (int) d->getProperty("lengthDecimals"); s.angleDecimals = (int) d->getProperty("angleDecimals");
        if (expr::lengthUnitFactor(s.lengthUnit, f) && (s.angleUnit == "deg" || s.angleUnit == "rad") && s.lengthDecimals >= 0 && s.lengthDecimals <= 9 && s.angleDecimals >= 0 && s.angleDecimals <= 9) display = s;
    }
    return true;
}

// ---- Dimensions ------------------------------------------------------------------------------------------------------------------------------------

namespace
{
CadSketchConstraint* findDriving(CadSketch& s, const juce::String& id) { for (auto& c : s.constraints) if (c.id == id) return &c; return nullptr; }
CadSketchConstraint* findReference(CadSketch& s, const juce::String& id) { for (auto& c : s.referenceDimensions) if (c.id == id) return &c; return nullptr; }

bool involved(const CadSketchSolveReport& report, const juce::String& id)
{
    for (const auto& d : report.redundant) if (d.constraintIds.contains(id)) return true;
    for (const auto& d : report.conflicts) if (d.constraintIds.contains(id)) return true;
    return false;
}
}

bool CadDocument::addSketchDimension(const juce::String& sketchId, const juce::String& type, const juce::String& first, const juce::String& second, const juce::String& expression, bool reference, juce::String& dimensionId, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId); if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!sketchsolver::isDimensionType(type)) { e = "Unknown dimension type '" + type + "'. Use length, radius, diameter, angle, hdistance, vdistance, pdistance or linedistance."; return false; }
        for (const auto& entity : sketch->entities)
            if (entity.mirrorOwner.isNotEmpty() && (first.upToFirstOccurrenceOf(":", false, false) == entity.id || second.upToFirstOccurrenceOf(":", false, false) == entity.id)) { e = "Dimension the mirror source, rather than linked geometry."; return false; }
        CadSketchConstraint c; c.id = newId("constraint", nextNumber++); c.type = type == "distance" ? "length" : type; c.firstEntity = first; c.secondEntity = second;
        if (c.type == "linedistance")   // the point comes first, the line second, whichever way they were picked
        {
            const auto* a = entityOf(*sketch, first); const auto* b = entityOf(*sketch, second);
            if (a != nullptr && b != nullptr && a->type == "line" && !first.contains(":") && !(b->type == "line" && !second.contains(":"))) std::swap(c.firstEntity, c.secondEntity);
        }
        double measured = 0.0;
        if (!sketchsolver::measure(*sketch, c, measured, e)) return false;
        if (reference)
        {
            if (expression.trim().isNotEmpty()) { e = "A reference dimension only measures; it has no expression."; return false; }
            sketch->referenceDimensions.push_back(c); dimensionId = c.id; return true;
        }
        if (expression.trim().isEmpty()) c.value = measured;
        else
        {
            const auto text = expr::canonicalEntry(expression, isAngleType(c.type), display.lengthUnit, display.angleUnit);
            if (isPlainLiteral(text))
            {
                double v = 0.0; const auto r = expr::evaluate(text, nullptr); juce::String why;
                if (!r.ok) { e = r.error; return false; }
                if (isAngleType(c.type) ? !expr::asAngleDegrees(r.quantity, v, why) : !expr::asLengthMm(r.quantity, v, why)) { e = why; return false; }
                c.value = v;
            }
            else c.expression = text;
        }
        sketch->constraints.push_back(c);
        if (c.expression.isNotEmpty()) { std::map<juce::String, ParameterValue> values; juce::StringArray order; if (!evaluateParameters(parameters, values, order)) { e = "A parameter is invalid; fix it first."; return false; } if (!evaluateDimension(c, values, sketch->constraints.back().value, e)) return false; }
        else if (!validValue(c, c.value, e)) return false;
        if (!solveSketch(*sketch, e)) return false;
        if (involved(sketchsolver::analyze(*sketch), c.id)) { e = "This dimension over-constrains the sketch (the geometry is already fixed there). Add it as a reference dimension to measure it instead."; return false; }
        dimensionId = c.id; return true;
    }, error);
}

bool CadDocument::setDimensionExpression(const juce::String& sketchId, const juce::String& dimensionId, const juce::String& expression, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId); if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (findReference(*sketch, dimensionId) != nullptr) { e = "A reference dimension only measures the geometry; switch it to driving to give it a value."; return false; }
        auto* c = findDriving(*sketch, dimensionId);
        if (c == nullptr || !sketchsolver::isDimensionType(c->type)) { e = "Unknown dimension id: " + dimensionId; return false; }
        if (expression.trim().isEmpty()) { e = "Give the dimension a value or an expression, such as 12 mm or wallThickness * 2."; return false; }
        const auto text = expr::canonicalEntry(expression, isAngleType(c->type), display.lengthUnit, display.angleUnit);
        if (isPlainLiteral(text))
        {
            const auto r = expr::evaluate(text, nullptr); double v = 0.0; juce::String why;
            if (!r.ok) { e = r.error; return false; }
            if (isAngleType(c->type) ? !expr::asAngleDegrees(r.quantity, v, why) : !expr::asLengthMm(r.quantity, v, why)) { e = why; return false; }
            if (!validValue(*c, v, e)) return false;
            c->value = v; c->expression.clear();
        }
        else c->expression = text;
        forcedSketch = sketchId; const bool ok = applyParameters(e); forcedSketch.clear();
        return ok;
    }, error);
}

bool CadDocument::setDimensionMode(const juce::String& sketchId, const juce::String& dimensionId, bool driving, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId); if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!driving)
        {
            auto* c = findDriving(*sketch, dimensionId);
            if (c == nullptr || !sketchsolver::isDimensionType(c->type)) { e = findReference(*sketch, dimensionId) != nullptr ? "That dimension is already a reference dimension." : "Unknown dimension id: " + dimensionId; return false; }
            CadSketchConstraint r = *c; r.expression.clear(); r.value = 0.0;
            std::erase_if(sketch->constraints, [&](const auto& k) { return k.id == dimensionId; });
            sketch->referenceDimensions.push_back(r);
            return solveSketch(*sketch, e);   // the freed degree of freedom does not move anything: the geometry stays where it is
        }
        auto* r = findReference(*sketch, dimensionId);
        if (r == nullptr) { e = findDriving(*sketch, dimensionId) != nullptr ? "That dimension is already driving." : "Unknown dimension id: " + dimensionId; return false; }
        CadSketchConstraint c = *r; double v = 0.0;
        if (!sketchsolver::measure(*sketch, c, v, e)) return false;
        c.value = v;
        std::erase_if(sketch->referenceDimensions, [&](const auto& k) { return k.id == dimensionId; });
        sketch->constraints.push_back(c);
        if (!solveSketch(*sketch, e)) return false;
        if (involved(sketchsolver::analyze(*sketch), dimensionId)) { e = "This dimension cannot be driving: the sketch is already fully constrained there, so it would over-constrain it. It stays a reference dimension."; return false; }
        return true;
    }, error);
}

bool CadDocument::deleteSketchDimension(const juce::String& sketchId, const juce::String& dimensionId, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId); if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (findReference(*sketch, dimensionId) != nullptr) { std::erase_if(sketch->referenceDimensions, [&](const auto& k) { return k.id == dimensionId; }); return true; }
        auto* c = findDriving(*sketch, dimensionId);
        if (c == nullptr || !sketchsolver::isDimensionType(c->type)) { e = "Unknown dimension id: " + dimensionId; return false; }
        std::erase_if(sketch->constraints, [&](const auto& k) { return k.id == dimensionId; });
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::setDimensionLabel(const juce::String& sketchId, const juce::String& dimensionId, double offsetU, double offsetV, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId); if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!std::isfinite(offsetU) || !std::isfinite(offsetV)) { e = "The label position must be finite."; return false; }
        auto* c = findReference(*sketch, dimensionId); if (c == nullptr) c = findDriving(*sketch, dimensionId);
        if (c == nullptr) { e = "Unknown dimension id: " + dimensionId; return false; }
        c->labelU = offsetU; c->labelV = offsetV; c->labelSet = true; return true;
    }, error);
}

bool CadDocument::sketchDimensionList(const juce::String& sketchId, juce::var& list, juce::String& error) const
{
    const auto* sketch = findSketch(sketchId); if (sketch == nullptr) { error = "Unknown sketch id: " + sketchId; return false; }
    const auto report = sketchsolver::analyze(*sketch);
    const auto stateOf = [&](const juce::String& id)
    {
        for (const auto& d : report.conflicts) if (d.constraintIds.contains(id)) return juce::String("conflict");
        for (const auto& d : report.redundant) if (d.constraintIds.contains(id)) return juce::String("redundant");
        return juce::String("ok");
    };
    juce::Array<juce::var> items;
    const auto add = [&](const CadSketchConstraint& c, bool reference)
    {
        auto* o = new juce::DynamicObject(); double v = c.value; juce::String why;
        const bool measured = reference ? sketchsolver::measure(*sketch, c, v, why) : true;
        const bool angle = isAngleType(c.type);
        o->setProperty("id", c.id); o->setProperty("type", c.type); o->setProperty("mode", reference ? "reference" : "driving");
        o->setProperty("first", c.firstEntity); o->setProperty("second", c.secondEntity);
        o->setProperty("value", v); o->setProperty("expression", c.expression);
        o->setProperty("state", reference ? (measured ? "ok" : "invalid") : stateOf(c.id)); o->setProperty("error", why);
        o->setProperty("angle", angle);
        const auto numberText = measured ? (angle ? expr::formatAngle(v, display.angleUnit, display.angleDecimals) : expr::formatLength(v, display.lengthUnit, display.lengthDecimals)) : juce::String("?");
        const auto prefix = c.type == "radius" ? "R " : c.type == "diameter" ? juce::String::fromUTF8("\xc3\x98 ") : juce::String();
        o->setProperty("text", reference ? "(" + prefix + numberText + ")" : prefix + numberText);
        o->setProperty("labelSet", c.labelSet); o->setProperty("labelU", c.labelU); o->setProperty("labelV", c.labelV);
        juce::Array<juce::var> entities; juce::StringArray seen;
        for (const auto& token : { c.firstEntity, c.secondEntity }) if (token.isNotEmpty()) { const auto id = token.upToFirstOccurrenceOf(":", false, false); if (!seen.contains(id)) { seen.add(id); entities.add(id); } }
        o->setProperty("entities", juce::var(entities)); items.add(juce::var(o));
    };
    for (const auto& c : sketch->constraints) if (sketchsolver::isDimensionType(c.type)) add(c, false);
    for (const auto& c : sketch->referenceDimensions) add(c, true);
    auto* result = new juce::DynamicObject(); result->setProperty("dimensions", juce::var(items)); result->setProperty("status", report.toVar());
    list = juce::var(result); return true;
}

juce::String CadDocument::suggestDimension(const juce::String& sketchId, const juce::StringArray& tokens) const
{
    const auto* sketch = findSketch(sketchId); if (sketch == nullptr) return {};
    if (tokens.size() == 1)
    {
        const auto* e = entityOf(*sketch, tokens[0]); if (e == nullptr) return {};
        if (tokens[0].contains(":")) return {};
        if (e->type == "line") return "length";
        if (e->type == "circle" || e->type == "arc") return "radius";
        return {};
    }
    if (tokens.size() == 2)
    {
        const auto* a = entityOf(*sketch, tokens[0]); const auto* b = entityOf(*sketch, tokens[1]); if (a == nullptr || b == nullptr) return {};
        const bool aLine = a->type == "line" && !tokens[0].contains(":"), bLine = b->type == "line" && !tokens[1].contains(":");
        if (aLine && bLine) return a == b ? juce::String() : juce::String("angle");
        if (aLine != bLine) return isPoint(*sketch, aLine ? tokens[1] : tokens[0]) ? "linedistance" : "";
        if (isPoint(*sketch, tokens[0]) && isPoint(*sketch, tokens[1])) return "pdistance";
    }
    return {};
}

// ---- Feature expressions (Order 5) -----------------------------------------------------------------------------------------------------------------------

namespace
{
enum class PropKind { length, angle, count };
struct PropDef { const char* type; const char* name; const char* label; PropKind kind; };
constexpr PropDef kPropDefs[] = {
    { "extrude", "depth", "Depth", PropKind::length }, { "cut", "depth", "Depth", PropKind::length },
    { "revolve", "angle", "Angle", PropKind::angle },
    { "hole", "diameter", "Diameter", PropKind::length }, { "hole", "depth", "Depth", PropKind::length },
    { "hole", "headDiameter", "Head diameter", PropKind::length }, { "hole", "headDepth", "Head depth", PropKind::length },
    { "hole", "countersinkAngle", "Countersink angle", PropKind::angle }, { "hole", "u", "Position U", PropKind::length }, { "hole", "v", "Position V", PropKind::length },
    { "linearPattern", "count1", "Count 1", PropKind::count }, { "linearPattern", "count2", "Count 2", PropKind::count },
    { "linearPattern", "spacing1", "Spacing 1", PropKind::length }, { "linearPattern", "spacing2", "Spacing 2", PropKind::length },
    { "circularPattern", "count", "Count", PropKind::count }, { "circularPattern", "angle", "Total angle", PropKind::angle },
    { "sweep", "rollDegrees", "Profile roll", PropKind::angle }, { "sweep", "twistDegrees", "Twist along path", PropKind::angle } };

const PropDef* propDef(const juce::String& type, const juce::String& name)
{
    for (const auto& d : kPropDefs) if (type == d.type && name == d.name) return &d;
    return nullptr;
}

double featureValue(const CadFeature& f, const juce::String& p)
{
    if (f.type == "extrude" || f.type == "cut") return f.depth;
    if (f.type == "revolve") return f.revolve.angleDegrees;
    if (f.type == "hole")
        return p == "diameter" ? f.hole.diameter : p == "depth" ? f.hole.depth : p == "headDiameter" ? f.hole.headDiameter : p == "headDepth" ? f.hole.headDepth
             : p == "countersinkAngle" ? f.hole.countersinkAngleDegrees : p == "u" ? f.hole.u : f.hole.v;
    if (f.type == "sweep") return (double) f.modeling.getProperty(p, juce::var());
    return (double) f.replication.getProperty(p == "angle" ? juce::String("angleDegrees") : p, juce::var());
}

// Replication definitions are shared var objects that the transaction backup also points at, so a value is written into a copy.
void setFeatureValue(CadFeature& f, const juce::String& p, double v, PropKind kind)
{
    if (f.type == "extrude" || f.type == "cut") { f.depth = v; f.height = v; return; }
    if (f.type == "revolve") { f.revolve.angleDegrees = v; return; }
    if (f.type == "hole")
    {
        double& slot = p == "diameter" ? f.hole.diameter : p == "depth" ? f.hole.depth : p == "headDiameter" ? f.hole.headDiameter : p == "headDepth" ? f.hole.headDepth
                     : p == "countersinkAngle" ? f.hole.countersinkAngleDegrees : p == "u" ? f.hole.u : f.hole.v;
        slot = v; return;
    }
    if (f.type == "sweep")
    {
        auto copy = juce::JSON::parse(juce::JSON::toString(f.modeling, false, 17));
        if (auto* o = copy.getDynamicObject()) o->setProperty(p, v);
        f.modeling = copy; return;
    }
    auto copy = juce::JSON::parse(juce::JSON::toString(f.replication, false, 17));
    if (auto* o = copy.getDynamicObject())
    {
        const auto key = p == "angle" ? juce::String("angleDegrees") : p;
        if (kind == PropKind::count) o->setProperty(key, (int) std::llround(v)); else o->setProperty(key, v);
    }
    f.replication = copy;
}

bool validFeature(const CadFeature& f, juce::String& why)
{
    if (f.type == "extrude" || f.type == "cut")
    {
        if (!std::isfinite(f.depth) || f.depth <= 0.0) { why = "the depth must be finite and greater than zero."; return false; }
        if (f.depth > 1.0e6) { why = "the depth is beyond the operational limit of 1,000,000 mm."; return false; }
        return true;
    }
    if (f.type == "revolve") { CadRevolveParameters tmp; return readRevolveParameters(revolveParametersToJson(f.revolve), tmp, why); }
    if (f.type == "hole") { CadHoleParameters tmp; return readHoleParameters(holeParametersToJson(f.hole), tmp, why); }
    if (f.type == "sweep") return validateModeling(f.type, f.modeling, why);
    return validateReplication(f.type, f.replication, why);
}
}

bool CadDocument::applyFeatureExpressions(const std::map<juce::String, ParameterValue>& values, juce::String& error)
{
    std::erase_if(featureExpressions, [&](const auto& fe) { return find(fe.feature) == nullptr; });   // the feature was deleted
    for (const auto& fe : featureExpressions)
    {
        auto feature = std::find_if(items.begin(), items.end(), [&](const auto& f) { return f.id == fe.feature; });
        const auto* def = propDef(feature->type, fe.property);
        const auto label = "Feature " + feature->name + " (" + feature->id + ") " + fe.property + " = " + fe.expression + ": ";
        if (def == nullptr) { error = label + "this feature has no such parameterized property."; return false; }
        const auto lookup = [&](const juce::String& name, expr::Quantity& out, juce::String& why) -> bool
        {
            const auto found = values.find(name);
            if (found == values.end()) { why = "Unknown parameter '" + name + "'."; return false; }
            if (!found->second.ok) { why = "Parameter '" + name + "' is invalid: " + found->second.error; return false; }
            out = found->second.quantity; return true;
        };
        const auto r = expr::evaluate(fe.expression, lookup);
        if (!r.ok) { error = label + r.error; return false; }
        double v = 0.0; juce::String why;
        if (def->kind == PropKind::length) { if (!expr::asLengthMm(r.quantity, v, why)) { error = label + why; return false; } }
        else if (def->kind == PropKind::angle) { if (!expr::asAngleDegrees(r.quantity, v, why)) { error = label + why; return false; } }
        else
        {
            if (!r.quantity.isNumber()) { error = label + "Invalid units: a plain number is needed for a count, but the expression gives a " + expr::describe(r.quantity) + "."; return false; }
            v = r.quantity.value;
            if (!std::isfinite(v) || std::abs(v - std::round(v)) > 1.0e-9) { error = label + "a count must be a whole number, but the expression gives " + juce::String(v, 6) + " (no rounding is applied)."; return false; }
            v = std::round(v);
        }
        if (!std::isfinite(v)) { error = label + "the result is not a finite number."; return false; }
        setFeatureValue(*feature, fe.property, v, def->kind);
        if (!validFeature(*feature, why)) { error = label + why; return false; }
    }
    return true;
}

void CadDocument::releaseEditedFeatureExpressions(const CadFeature& before)
{
    if (featureExpressions.empty()) return;
    const auto* now = find(before.id); if (now == nullptr) return;
    std::erase_if(featureExpressions, [&](const auto& fe)
    {
        if (fe.feature != before.id || propDef(now->type, fe.property) == nullptr) return false;
        return std::abs(featureValue(*now, fe.property) - featureValue(before, fe.property)) > 1.0e-12;
    });
}

bool CadDocument::setFeatureExpression(const juce::String& featureId, const juce::String& property, const juce::String& expression, juce::String& error)
{
    return setFeatureExpressions(featureId, { { property, expression } }, error);
}

// All edits of one feature are applied in a single mutate: one validation/regeneration pass, one undo step, and any failure rolls every edit back.
bool CadDocument::setFeatureExpressions(const juce::String& featureId, const std::vector<std::pair<juce::String, juce::String>>& edits, juce::String& error)
{
    if (edits.empty()) return true;
    return mutate([&](juce::String& e)
    {
        const auto* feature = find(featureId);
        if (feature == nullptr || feature->type == "sketch") { e = "Unknown feature: " + featureId; return false; }
        for (size_t i = 0; i < edits.size(); ++i)
            for (size_t j = i + 1; j < edits.size(); ++j)
                if (edits[i].first == edits[j].first) { e = "Property '" + edits[i].first + "' is edited twice in one apply."; return false; }
        for (const auto& edit : edits)
        {
            const auto* def = propDef(feature->type, edit.first);
            if (def == nullptr) { e = feature->name + " has no parameterizable property '" + edit.first + "'."; return false; }
            if (feature->type == "hole" && (edit.first == "u" || edit.first == "v") && feature->hole.sketch.isNotEmpty())
            { e = feature->name + " is positioned by sketch geometry (" + feature->hole.sketch + " / " + feature->hole.sketchEntity + "); clear that reference to use U/V."; return false; }
            std::erase_if(featureExpressions, [&](const auto& fe) { return fe.feature == featureId && fe.property == edit.first; });
            if (edit.second.trim().isNotEmpty())
            {
                const auto text = def->kind == PropKind::count ? edit.second.trim() : expr::canonicalEntry(edit.second, def->kind == PropKind::angle, display.lengthUnit, display.angleUnit);
                featureExpressions.push_back({ featureId, edit.first, text });
            }
        }
        return applyParameters(e);   // an empty expression just releases the property; it keeps its current number
    }, error);
}

juce::var CadDocument::featurePropertyList(const juce::String& featureId, juce::String& error) const
{
    const auto* feature = find(featureId);
    if (feature == nullptr || feature->type == "sketch") { error = "Unknown feature: " + featureId; return {}; }
    juce::Array<juce::var> list;
    for (const auto& d : kPropDefs)
    {
        if (feature->type != d.type) continue;
        auto* o = new juce::DynamicObject(); const double v = featureValue(*feature, d.name);
        o->setProperty("property", d.name); o->setProperty("label", d.label);
        o->setProperty("kind", d.kind == PropKind::length ? "length" : d.kind == PropKind::angle ? "angle" : "count");
        o->setProperty("value", v);
        o->setProperty("text", d.kind == PropKind::length ? expr::formatLength(v, display.lengthUnit, display.lengthDecimals)
                             : d.kind == PropKind::angle ? expr::formatAngle(v, display.angleUnit, display.angleDecimals) : juce::String((int) std::llround(v)));
        juce::String text;
        for (const auto& fe : featureExpressions) if (fe.feature == featureId && fe.property == d.name) text = fe.expression;
        o->setProperty("expression", text); list.add(juce::var(o));
    }
    return juce::var(list);
}
}
