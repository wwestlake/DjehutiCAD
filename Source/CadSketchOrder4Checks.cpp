#include "CadDocument.h"
#include "CadExpression.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <cmath>

// Focused checks for Advanced Sketching Order 4 (--cad-sketch-order4-check): the expression engine, named parameters and their propagation, driving and
// reference dimensions of every kind, regeneration of dependent solids, transactional failure, undo/redo, save/reopen, display units and sketch-local
// behaviour on a rotated plane, all through the CadCommandService calls the application and its API use.
namespace djehuti::cad
{
namespace
{
juce::var obj(std::initializer_list<std::pair<juce::Identifier, juce::var>> fields)
{
    auto* o = new juce::DynamicObject(); for (const auto& f : fields) o->setProperty(f.first, f.second); return juce::var(o);
}
bool near2(double a, double b, double tolerance = 1.0e-6) { return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance; }
double volumeOf(const TopoDS_Shape& s) { if (s.IsNull()) return 0.0; GProp_GProps p; BRepGProp::VolumeProperties(s, p); return p.Mass(); }
constexpr double kPi = 3.14159265358979323846;
double lengthOf(const CadSketchEntity& l) { return std::hypot(l.x2 - l.x1, l.y2 - l.y1); }
double angleDeg(const CadSketchEntity& l) { return std::atan2(l.y2 - l.y1, l.x2 - l.x1) * 180.0 / kPi; }
}

bool runCadSketchOrder4Check(juce::var& report)
{
    juce::Array<juce::var> rows; int failed = 0;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/sketch-order4-check"); folder.createDirectory();
    const auto progress = folder.getChildFile("progress.log"); progress.replaceWithText({});
    const auto check = [&](bool ok, const juce::String& name, const juce::String& detail = {})
    {
        rows.add(obj({ { "name", name }, { "ok", ok }, { "detail", detail } })); if (!ok) ++failed;
        progress.appendText(juce::String(ok ? "PASS " : "FAIL ") + name + (ok ? juce::String() : " :: " + detail) + "\n");
    };

    // ======== 1. The expression engine on its own ========
    {
        const expr::Lookup lookup = [](const juce::String& name, expr::Quantity& out, juce::String& why)
        {
            if (name == "wall") { out = { 3.0, 1, 0 }; return true; }
            if (name == "arm") { out = { 100.0, 1, 0 }; return true; }
            if (name == "count") { out = { 4.0, 0, 0 }; return true; }
            why = "Unknown parameter '" + name + "'."; return false;
        };
        const auto ev = [&](const juce::String& text) { return expr::evaluate(text, lookup); };
        const auto value = [&](const juce::String& text, double expected, int length, int angle)
        {
            const auto r = ev(text); return r.ok && near2(r.quantity.value, expected, 1e-9) && r.quantity.length == length && r.quantity.angle == angle;
        };
        check(value("wall * 2 + 0.5 mm", 6.5, 1, 0), "expression: parameter arithmetic with a unit literal (wall * 2 + 0.5 mm = 6.5 mm)", ev("wall * 2 + 0.5 mm").error);
        check(value("2 + 3 * 4", 14, 0, 0) && value("(2 + 3) * 4", 20, 0, 0) && value("2 ^ 3 ^ 2", 512, 0, 0) && value("-2 ^ 2", -4, 0, 0) && value("10 - 4 - 3", 3, 0, 0) && value("100 / 10 / 5", 2, 0, 0), "expression: operator precedence and associativity");
        check(value("1 in", 25.4, 1, 0) && value("1 ft", 304.8, 1, 0) && value("2 cm", 20, 1, 0) && value("0.5 m", 500, 1, 0) && value("500 um", 0.5, 1, 0), "units: in, ft, cm, m and um convert to millimetres");
        check(value("180 deg", kPi, 0, 1) && value("pi rad", kPi, 0, 1) && value("45 deg", kPi / 4, 0, 1), "units: degrees and radians are stored in radians");
        check(value("sin(30 deg) * arm", 50, 1, 0) && value("cos(60 deg)", 0.5, 0, 0) && value("tan(45 deg)", 1, 0, 0), "functions: sin, cos and tan take angles (sin(30 deg) * arm = 50 mm)");
        check(value("sqrt(16 mm * 4 mm)", 8, 1, 0) && value("hypot(3 mm, 4 mm)", 5, 1, 0) && value("max(1 mm, 2 mm)", 2, 1, 0) && value("min(wall, arm)", 3, 1, 0) && value("abs(-5 mm)", 5, 1, 0) && value("round(2.6)", 3, 0, 0) && value("atan2(1 mm, 1 mm)", kPi / 4, 0, 1) && value("pow(2, 10)", 1024, 0, 0), "functions: sqrt, hypot, min, max, abs, round, atan2 and pow keep their units");
        check(value("pi", kPi, 0, 0) && value("2 * pi * arm", 2 * kPi * 100, 1, 0) && value("wall / count", 0.75, 1, 0) && value("wall / wall", 1, 0, 0), "constants and dimensionless ratios");
        check(value("2.5e1 mm", 25, 1, 0) && value("1.5e-3 m", 1.5, 1, 0), "scientific notation");
        const auto bad = [&](const juce::String& text, const juce::String& fragment) { const auto r = ev(text); return !r.ok && r.error.containsIgnoreCase(fragment); };
        check(bad("wall + 2 deg", "units"), "diagnostic: adding a length and an angle is an invalid-units error", ev("wall + 2 deg").error);
        check(bad("wall * ", "ends unexpectedly") && bad("(2 + 1", "Missing ')'") && bad("wall $ 2", "Unexpected character") && bad("", "empty") && bad("3 mm 4 mm", "Unexpected"), "diagnostics: syntax errors say what and where", ev("wall * ").error + " | " + ev("(2 + 1").error + " | " + ev("wall $ 2").error + " | " + ev("").error + " | " + ev("3 mm 4 mm").error);
        check(bad("unknownName * 2", "Unknown parameter 'unknownName'"), "diagnostic: an unknown parameter is named", ev("unknownName * 2").error);
        check(bad("wall / 0", "Division by zero") && bad("1 / (wall - 3 mm)", "Division by zero"), "diagnostic: division by zero is reported, not turned into a number");
        check(bad("sin(30)", "angle") && bad("sqrt(-4)", "negative") && bad("asin(2)", "between -1 and 1") && bad("ln(0)", "greater than zero") && bad("foo(2)", "Unknown function") && bad("sin()", "argument"), "diagnostics: bad function arguments");
        check(bad("1e308 * 1e308", "finite") && bad("pow(10, 400)", "finite"), "diagnostic: a non-finite result is rejected");
        check(bad("wall ^ 0.5", "whole-number power") && bad("wall ^ wall", "exponent must be a plain number"), "diagnostic: powers of dimensioned values need a whole-number plain exponent");
        const auto refs = expr::references("wall * 2 + sin(30 deg) * arm + pi + unknown(1)");
        check(refs.size() == 2 && refs[0] == "wall" && refs[1] == "arm", "references() lists parameter names only (not units, constants or functions)");
        check(expr::renameReference("wall * 2 + wall / wallet + sin(wall)", "wall", "t") == "t * 2 + t / wallet + sin(t)", "renameReference() renames whole names only");
        juce::String why;
        check(!expr::isValidParameterName("mm", why) && !expr::isValidParameterName("sin", why) && !expr::isValidParameterName("1abc", why) && !expr::isValidParameterName("a b", why) && expr::isValidParameterName("wall_2", why), "parameter names: reserved words and malformed names are refused");
        double mm = 0, deg = 0;
        check(expr::asLengthMm({ 5, 0, 0 }, mm, why) && mm == 5 && expr::asAngleDegrees({ 30, 0, 0 }, deg, why) && deg == 30 && expr::asAngleDegrees({ kPi / 2, 0, 1 }, deg, why) && near2(deg, 90) && !expr::asLengthMm({ 1, 0, 1 }, mm, why) && !expr::asAngleDegrees({ 1, 1, 0 }, deg, why), "a bare number reads as mm / degrees; the wrong kind of quantity is refused");
        check(expr::formatLength(25.4, "in", 3) == "1 in" && expr::formatLength(12.34567, "mm", 2) == "12.35 mm" && expr::formatLength(10, "cm", 1) == "1 cm" && expr::formatAngle(90, "rad", 3) == "1.571 rad" && expr::formatAngle(45, "deg", 0) == "45 deg", "formatting: unit and precision are independent of the stored value");
    }

    auto service = std::make_shared<CadCommandService>(); juce::String e;
    const auto sketchOf = [&](const juce::String& id) -> const CadSketch& { return *service->document().findSketch(id); };
    const auto entityOf = [&](const juce::String& sketch, const juce::String& id) -> const CadSketchEntity&
    { for (const auto& entity : sketchOf(sketch).entities) if (entity.id == id) return entity; static CadSketchEntity none; return none; };
    const auto newSketch = [&](const juce::String& plane = "XY") { juce::String sk; service->createSketch(plane, 0, sk, e); return sk; };
    const auto line = [&](const juce::String& sk, double x1, double y1, double x2, double y2) { juce::String id, err; service->addSketchLine(sk, x1, y1, x2, y2, id, err); return id; };
    const auto circle = [&](const juce::String& sk, double x, double y, double r) { juce::String id, err; service->addSketchCircle(sk, x, y, r, id, err); return id; };
    const auto point = [&](const juce::String& sk, double x, double y) { juce::String id, err; service->addSketchPoint(sk, x, y, id, err); return id; };
    const auto dim = [&](const juce::String& sk, const char* type, const juce::String& a, const juce::String& b, const juce::String& expression, bool reference = false)
    { juce::String id; e.clear(); return service->addSketchDimension(sk, type, a, b, expression, reference, id, e) ? id : juce::String(); };
    const auto dimInfo = [&](const juce::String& sk, const juce::String& id) -> juce::var
    {
        juce::var list; juce::String err; service->sketchDimensionList(sk, list, err);
        if (auto* a = list["dimensions"].getArray()) for (const auto& d : *a) if (d["id"].toString() == id) return d;
        return {};
    };
    const auto parameter = [&](const juce::String& name) -> juce::var
    {
        const auto r = service->parameterReport();
        if (auto* a = r["parameters"].getArray()) for (const auto& p : *a) if (p["name"].toString() == name) return p;
        return {};
    };
    const auto snapshot = [&]
    {
        juce::String s;
        for (const auto& sk : service->document().sketchData())
        {
            s << sk.id;
            for (const auto& en : sk.entities) s << ";" << en.id << "," << en.x1 << "," << en.y1 << "," << en.x2 << "," << en.y2 << "," << en.cx1 << "," << en.cy1 << "," << en.radius;
            for (const auto& c : sk.constraints) s << ";" << c.id << "," << c.type << "," << c.firstEntity << "," << c.secondEntity << "," << c.value << "," << c.expression;
            for (const auto& c : sk.referenceDimensions) s << ";ref:" << c.id << "," << c.type << "," << c.firstEntity << "," << c.secondEntity;
        }
        for (const auto& p : service->namedParameters()) s << "|" << p.name << "=" << p.expression;
        return s;
    };

    // ======== 2. Named parameters, dependency propagation and diagnostics ========
    check(service->addParameter("wallThickness", "3 mm", "Shell wall", e), "parameter: wallThickness = 3 mm", e);
    check(service->addParameter("slotWidth", "wallThickness * 2", "", e) && service->addParameter("holeDiameter", "slotWidth + 1 mm", "Bolt clearance", e), "parameters: slotWidth = wallThickness * 2 and holeDiameter = slotWidth + 1 mm", e);
    check(near2((double) parameter("wallThickness")["value"], 3) && near2((double) parameter("slotWidth")["value"], 6) && near2((double) parameter("holeDiameter")["value"], 7) && parameter("holeDiameter")["kind"].toString() == "length" && parameter("holeDiameter")["description"].toString() == "Bolt clearance", "values: 3, 6 and 7 mm, kind length, description kept");
    {
        const auto order = service->parameterReport()["evaluationOrder"];
        check(order.size() == 3 && order[0].toString() == "wallThickness" && order[1].toString() == "slotWidth" && order[2].toString() == "holeDiameter", "evaluation order is deterministic (dependencies first)");
        const auto usedBy = parameter("wallThickness")["usedBy"];
        check(usedBy.size() == 1 && usedBy[0].toString() == "parameter slotWidth", "dependency tracking: wallThickness is used by slotWidth");
    }
    check(service->addParameter("armAngle", "60 deg", "", e) && near2((double) parameter("armAngle")["value"], kPi / 3, 1e-12) && parameter("armAngle")["kind"].toString() == "angle", "angle parameters are stored in radians", e);
    {
        const auto before = snapshot();
        check(!service->addParameter("bad", "missing * 2", "", e) && e.contains("Unknown parameter 'missing'") && snapshot() == before, "unknown parameter: refused, named, nothing changed", e);
        check(!service->addParameter("wallThickness", "1 mm", "", e) && e.contains("already exists"), "duplicate name refused", e);
        check(!service->addParameter("mm", "1 mm", "", e) && !service->addParameter("2x", "1", "", e) && !service->addParameter("", "1", "", e), "reserved and malformed names refused", e);
        check(!service->addParameter("bad", "1 / 0", "", e) && e.contains("Division by zero") && !service->addParameter("bad", "3 mm + 2 deg", "", e) && e.contains("units") && snapshot() == before, "division by zero and unit mismatch refused with nothing stored", e);
        check(!service->setParameter("wallThickness", "holeDiameter", "", e) && e.contains("Circular dependency") && e.contains("wallThickness") && snapshot() == before, "circular dependency: refused, the cycle is named, nothing changed", e);
        check(!service->setParameter("slotWidth", "slotWidth + 1 mm", "", e) && e.contains("Circular dependency") && snapshot() == before, "self reference is a circular dependency", e);
        check(!service->deleteParameter("wallThickness", e) && e.contains("slotWidth") && snapshot() == before, "delete is refused while another parameter uses it, naming the user", e);
        check(!service->setParameter("nope", "1", "", e) && e.contains("Unknown parameter"), "editing an unknown parameter is refused", e);
    }

    // ======== 3. Driving dimensions controlled by parameters, on every supported kind ========
    const auto sk = newSketch();
    const auto l1 = line(sk, 0, 0, 10, 0);
    const auto c1 = circle(sk, 20, 0, 2);
    const auto l2 = line(sk, 0, 5, 5, 9);
    const auto l3 = line(sk, 30, 0, 35, 4);
    const auto l4 = line(sk, 40, 0, 44, 3);
    const auto l5 = line(sk, 50, 0, 55, 2);
    const auto l6 = line(sk, 0, 20, 10, 20);
    const auto p1 = point(sk, 3, 23);
    juce::String dLen, dDia, dAng, dH, dV, dP, dL;
    dLen = dim(sk, "length", l1, "", "slotWidth");
    check(dLen.isNotEmpty() && near2(lengthOf(entityOf(sk, l1)), 6, 1e-8) && near2(entityOf(sk, l1).x1, 0, 1e-9), "length dimension = slotWidth: the line becomes 6 mm and its first end (the anchor) stays", e);
    dDia = dim(sk, "diameter", c1, "", "holeDiameter");
    check(dDia.isNotEmpty() && near2(entityOf(sk, c1).radius, 3.5, 1e-8), "diameter dimension = holeDiameter: radius 3.5", e);
    check(service->addParameter("hubRadius", "holeDiameter / 2", "", e) && dim(sk, "radius", circle(sk, 60, 0, 1), "", "hubRadius").isNotEmpty() && near2(entityOf(sk, sketchOf(sk).entities.back().id).radius, 3.5, 1e-8), "radius dimension through a second-level parameter (hubRadius = holeDiameter / 2)", e);
    dAng = dim(sk, "angle", l2, "", "armAngle / 2");
    check(dAng.isNotEmpty() && near2(angleDeg(entityOf(sk, l2)), 30, 1e-7), "angle dimension = armAngle / 2: the line turns to 30 degrees", e + " ang=" + juce::String(angleDeg(entityOf(sk, l2))) + " len=" + juce::String(lengthOf(entityOf(sk, l2))));
    dH = dim(sk, "hdistance", l3 + ":p1", l3 + ":p2", "wallThickness * 2");
    check(dH.isNotEmpty() && near2(entityOf(sk, l3).x2 - entityOf(sk, l3).x1, 6, 1e-8), "horizontal distance between two points", e);
    dV = dim(sk, "vdistance", l4 + ":p1", l4 + ":p2", "wallThickness");
    check(dV.isNotEmpty() && near2(entityOf(sk, l4).y2 - entityOf(sk, l4).y1, 3, 1e-8), "vertical distance between two points", e);
    dP = dim(sk, "pdistance", l5 + ":p1", c1, "10 mm");
    check(dP.isNotEmpty() && near2(std::hypot(entityOf(sk, c1).x1 - entityOf(sk, l5).x1, entityOf(sk, c1).y1 - entityOf(sk, l5).y1), 10, 1e-8), "aligned distance between a line end and a circle centre (a plain value, no expression kept)", e);
    check(dimInfo(sk, dP)["expression"].toString().isEmpty() && near2((double) dimInfo(sk, dP)["value"], 10), "a literal value is stored as a number, not as an expression");
    dL = dim(sk, "linedistance", p1, l6, "wallThickness + 1 mm");
    check(dL.isNotEmpty() && near2(std::abs((entityOf(sk, l6).x2 - entityOf(sk, l6).x1) * (entityOf(sk, p1).y1 - entityOf(sk, l6).y1)) / lengthOf(entityOf(sk, l6)), 4, 1e-8) && near2(entityOf(sk, l6).y1, 20, 1e-9), "perpendicular distance of a point from a line (the line is the reference, the point moves)", e);

    // The parameter changes and everything follows.
    check(service->setParameter("wallThickness", "4 mm", "Shell wall", e), "edit wallThickness = 4 mm", e);
    check(near2(lengthOf(entityOf(sk, l1)), 8, 1e-8) && near2(entityOf(sk, c1).radius, 4.5, 1e-8) && near2(entityOf(sk, l3).x2 - entityOf(sk, l3).x1, 8, 1e-8) && near2(entityOf(sk, l4).y2 - entityOf(sk, l4).y1, 4, 1e-8)
          && near2(std::abs(entityOf(sk, p1).y1 - entityOf(sk, l6).y1), 5, 1e-8), "every dependent dimension follows: line 8, radius 4.5, dx 8, dy 4, point-to-line 5", e);
    check(near2(angleDeg(entityOf(sk, l2)), 30, 1e-7) && near2(std::hypot(entityOf(sk, c1).x1 - entityOf(sk, l5).x1, entityOf(sk, c1).y1 - entityOf(sk, l5).y1), 10, 1e-8), "unrelated dimensions are untouched");
    check(service->setParameter("armAngle", "90 deg", "", e) && near2(angleDeg(entityOf(sk, l2)), 45, 1e-7), "an angle parameter drives an angle dimension (armAngle 90 deg -> 45 deg)", e);
    check(service->setDimensionExpression(sk, dAng, "sin(30 deg) * 90 deg", e) && near2(angleDeg(entityOf(sk, l2)), 45, 1e-7) && dimInfo(sk, dAng)["expression"].toString() == "sin(30 deg) * 90 deg", "a formula over units drives a dimension (sin(30 deg) * 90 deg)", e);
    check(service->setDimensionExpression(sk, dAng, "armAngle / 3", e) && near2(angleDeg(entityOf(sk, l2)), 30, 1e-7), "and can be replaced by another", e);
    check(service->setDimensionExpression(sk, dLen, "slotWidth + 1 in", e) && near2(lengthOf(entityOf(sk, l1)), 8 + 25.4, 1e-8), "mixed units in one expression (slotWidth + 1 in)", e);
    {
        const auto before = snapshot();
        check(!service->setDimensionExpression(sk, dLen, "2 deg", e) && e.contains("length") && snapshot() == before, "an angle cannot drive a length dimension (refused, unchanged)", e);
        check(!service->setDimensionExpression(sk, dAng, "3 mm", e) && snapshot() == before, "a length cannot drive an angle dimension", e);
        check(!service->setDimensionExpression(sk, dLen, "slotWidth - 8 mm", e) && e.contains("greater than zero") && snapshot() == before, "an expression that gives zero length is refused as an invalid dimension", e);
        check(!service->setDimensionExpression(sk, dLen, "1 / 0", e) && e.contains("Division by zero") && snapshot() == before, "division by zero in a dimension is refused", e);
        check(!service->setDimensionExpression(sk, dLen, "nothing + 1 mm", e) && e.contains("Unknown parameter") && snapshot() == before, "an unknown parameter in a dimension is named", e);
        check(!service->setDimensionExpression(sk, dAng, "400 deg", e) && e.contains("between -360 and 360") && snapshot() == before, "an out-of-range angle is refused", e);
    }
    check(service->setDimensionExpression(sk, dLen, "slotWidth", e), "restore the length expression", e);

    // ======== 4. Transactions: failures leave everything as it was ========
    {
        const auto before = snapshot(); juce::String volumeProbe;
        check(!service->setParameter("wallThickness", "0 mm", "", e) && e.contains("greater than zero") && snapshot() == before && near2(lengthOf(entityOf(sk, l1)), 8, 1e-8), "a parameter value that makes a dimension invalid is refused; geometry and parameters are untouched", e);
        check(!service->setParameter("wallThickness", "1 / 0", "", e) && snapshot() == before, "a parameter that divides by zero is refused", e);
        check(!service->setParameter("wallThickness", "2 deg", "", e) && snapshot() == before, "a parameter with the wrong kind of quantity is refused through the dimensions it drives", e);
        juce::String again = dim(sk, "length", l1, "", "20 mm");
        check(again.isEmpty() && snapshot() == before, "a second, conflicting length on the same line is refused with nothing changed", e);
        check(service->setParameter("wallThickness", "10 mm", "", e) && near2(lengthOf(entityOf(sk, l1)), 20, 1e-8) && service->setParameter("wallThickness", "4 mm", "", e) && snapshot() == before, "a larger valid value is accepted and the way back restores the starting state", e);
    }

    // ======== 5. Reference dimensions ========
    {
        const auto lr = line(sk, 70, 0, 73, 4);
        const auto ref = dim(sk, "length", lr, "", "", true);
        check(ref.isNotEmpty() && dimInfo(sk, ref)["mode"].toString() == "reference" && near2((double) dimInfo(sk, ref)["value"], 5, 1e-9), "reference length: measures 5 mm", e);
        check(entityOf(sk, lr).x2 == 73 && entityOf(sk, lr).y2 == 4, "a reference dimension never moves geometry");
        check(service->moveSketchPoint(sk, lr + ":p2", 76, 4, e) && near2((double) dimInfo(sk, ref)["value"], std::hypot(6, 4), 1e-8), "it updates by itself when the geometry changes (measured 7.211)", e);
        check(dimInfo(sk, ref)["text"].toString().startsWith("(") && !dimInfo(sk, dLen)["text"].toString().startsWith("("), "reference dimensions are written in parentheses, driving ones are not");
        check(!service->setDimensionExpression(sk, ref, "5 mm", e) && e.contains("reference"), "a reference dimension cannot be given a value", e);
        const auto refRadius = dim(sk, "radius", c1, "", "", true), refAngle = dim(sk, "angle", lr, "", "", true), refDiameter = dim(sk, "diameter", c1, "", "", true), refDist = dim(sk, "pdistance", l3 + ":p1", l4 + ":p1", "", true), refH = dim(sk, "hdistance", lr + ":p1", lr + ":p2", "", true), refLine = dim(sk, "linedistance", lr + ":p2", l6, "", true);
        check(near2((double) dimInfo(sk, refRadius)["value"], entityOf(sk, c1).radius) && near2((double) dimInfo(sk, refDiameter)["value"], 2 * entityOf(sk, c1).radius) && near2((double) dimInfo(sk, refAngle)["value"], angleDeg(entityOf(sk, lr)), 1e-8)
              && near2((double) dimInfo(sk, refDist)["value"], std::hypot(entityOf(sk, l4).x1 - entityOf(sk, l3).x1, 0), 1e-8) && near2((double) dimInfo(sk, refH)["value"], 6, 1e-8) && dimInfo(sk, refLine).isObject(), "reference radius, diameter, angle, distance, horizontal distance and distance to a line", e);
        check(service->setDimensionMode(sk, ref, true, e) && dimInfo(sk, ref)["mode"].toString() == "driving" && near2(lengthOf(entityOf(sk, lr)), std::hypot(6, 4), 1e-8), "reference -> driving: it takes the measured value and the geometry stays", e);
        check(service->setDimensionMode(sk, ref, false, e) && dimInfo(sk, ref)["mode"].toString() == "reference" && near2(lengthOf(entityOf(sk, lr)), std::hypot(6, 4), 1e-8), "driving -> reference: the geometry stays where it is", e);
        const auto over = dim(sk, "length", l1, "", "", true);
        check(over.isNotEmpty() && !service->setDimensionMode(sk, over, true, e) && e.contains("over-constrain") && dimInfo(sk, over)["mode"].toString() == "reference", "a reference dimension that would over-constrain cannot become driving; the mode and geometry are unchanged", e);
        check(service->deleteSketchDimension(sk, over, e) && !dimInfo(sk, over).isObject(), "reference dimension deleted", e);
        check(service->setDimensionLabel(sk, ref, 1.5, -2.5, e) && (bool) dimInfo(sk, ref)["labelSet"] && near2((double) dimInfo(sk, ref)["labelU"], 1.5) && near2((double) dimInfo(sk, ref)["labelV"], -2.5), "the annotation can be repositioned and the position is remembered", e);
    }
    {
        const auto noOverBefore = snapshot();
        const auto fixedPair = dim(sk, "length", l1, "", "", false);
        check(fixedPair.isEmpty() && e.contains("over-constrain") && snapshot() == noOverBefore, "adding a driving dimension to an already dimensioned line is refused: add it as a reference", e);
    }

    // ======== 6. Existing numeric dimensions, rectangles and regeneration of solids ========
    juce::String rectGroup, solid;
    const auto rs = newSketch();
    check(service->addSketchRectangle(rs, 0, 0, 20, 10, rectGroup, e), "a rectangle keeps its legacy numeric width and height dimensions", e);
    juce::var rectDims; { juce::String err; service->sketchDimensionList(rs, rectDims, err); }
    check(rectDims["dimensions"].size() == 2 && !rectDims["dimensions"][0]["expression"].toString().isNotEmpty(), "they are listed as ordinary driving dimensions", juce::JSON::toString(rectDims["dimensions"]));
    const auto widthDim = rectDims["dimensions"][0]["id"].toString(), heightDim = rectDims["dimensions"][1]["id"].toString();
    check(service->setDimensionExpression(rs, widthDim, "wallThickness * 10", e) && service->setDimensionExpression(rs, heightDim, "holeDiameter + 1 mm", e), "legacy dimensions accept expressions", e);
    check(service->createExtrude(rs, 2.0, false, solid, e), "extrude the rectangle", e);
    const auto widthNow = [&] { double w = 0, lo = 1e300, hi = -1e300; for (const auto& en : sketchOf(rs).entities) { lo = std::min({ lo, en.x1, en.x2 }); hi = std::max({ hi, en.x1, en.x2 }); } w = hi - lo; return w; };
    const auto heightNow = [&] { double lo = 1e300, hi = -1e300; for (const auto& en : sketchOf(rs).entities) { lo = std::min({ lo, en.y1, en.y2 }); hi = std::max({ hi, en.y1, en.y2 }); } return hi - lo; };
    const double volume0 = volumeOf(service->document().find(solid)->shape);
    check(near2(widthNow(), 40, 1e-8) && near2(heightNow(), 10, 1e-8) && near2(volume0, 40 * 10 * 2, 1e-5), "wallThickness 4 mm -> width 40, height 10, solid volume 800", juce::String(widthNow()) + " x " + juce::String(heightNow()) + " v=" + juce::String(volume0));
    check(service->setParameter("wallThickness", "5 mm", "", e) && near2(widthNow(), 50, 1e-8) && near2(heightNow(), 12, 1e-8), "a parameter edit re-solves the sketch", e);
    const double volume1 = volumeOf(service->document().find(solid)->shape);
    check(near2(volume1, 50 * 12 * 2, 1e-5), "...and the extruded solid regenerates through the normal rebuild (volume 1200)", juce::String(volume1));
    {
        const auto before = snapshot();
        check(!service->setParameter("wallThickness", "-1 mm", "", e) && snapshot() == before && near2(volumeOf(service->document().find(solid)->shape), volume1, 1e-6), "an invalid parameter leaves the solid and sketches exactly as they were", e);
    }
    check(service->setSketchEntityDimension(rs, sketchOf(rs).entities[0].id, 33, e), "a plain numeric edit still works (legacy path)", e);
    {
        juce::var after; juce::String err; service->sketchDimensionList(rs, after, err); bool cleared = false;
        for (const auto& d : *after["dimensions"].getArray()) if (d["id"].toString() == widthDim) cleared = d["expression"].toString().isEmpty() && near2((double) d["value"], 33);
        check(cleared, "a typed number replaces the expression of that dimension", juce::JSON::toString(after["dimensions"]));
        check(service->setParameter("wallThickness", "6 mm", "", e) && near2(widthNow(), 33, 1e-8), "so a later parameter change no longer overrides it", juce::String(widthNow()));
    }

    // ======== 7. Order 2 geometry: slots, polygons, arcs ========
    {
        const auto gs = newSketch(); juce::String slot, poly, arc;
        check(service->addSketchSlot(gs, 0, 0, 30, 0, 6, slot, e), "slot created", e);
        std::vector<juce::String> arcs; for (const auto& en : sketchOf(gs).entities) if (en.type == "arc") arcs.push_back(en.id);
        check(arcs.size() == 2 && !dim(gs, "radius", arcs[0], "", "slotWidth / 2").isEmpty(), "slot width dimension: radius = slotWidth / 2", e);
        const double slotWidthNow = entityOf(gs, arcs[0]).radius * 2;
        check(near2(slotWidthNow, (double) parameter("slotWidth")["value"], 1e-8) && near2(entityOf(gs, arcs[1]).radius, entityOf(gs, arcs[0]).radius, 1e-8), "the slot is slotWidth wide and the opposite end arc follows through its equal-radius constraint", juce::String(slotWidthNow));
        const auto pd = dim(gs, "pdistance", arcs[0] + ":c1", arcs[1] + ":c1", "40 mm");
        check(pd.isNotEmpty() && near2(std::hypot(entityOf(gs, arcs[0]).cx1 - entityOf(gs, arcs[1]).cx1, entityOf(gs, arcs[0]).cy1 - entityOf(gs, arcs[1]).cy1), 40, 1e-8), "slot length: aligned distance between the end-arc centres", e);
        check(service->setParameter("wallThickness", "3 mm", "", e) && near2(entityOf(gs, arcs[0]).radius, 3, 1e-8) && near2(entityOf(gs, arcs[1]).radius, 3, 1e-8), "a parameter edit resizes the slot", e);
        // tangent sides survive: the straight sides stay tangent to the caps
        bool tangent = true;
        for (const auto& en : sketchOf(gs).entities) if (en.type == "line")
        {
            const double d = std::abs((en.x2 - en.x1) * (entityOf(gs, arcs[0]).cy1 - en.y1) - (en.y2 - en.y1) * (entityOf(gs, arcs[0]).cx1 - en.x1)) / lengthOf(en);
            if (std::abs(d - entityOf(gs, arcs[0]).radius) > 1e-6) tangent = false;
        }
        check(tangent, "the slot's sides stay tangent to its caps after the parameter edit");
        check(service->addSketchPolygon(gs, 100, 0, 6, 8, 0, poly, e), "hexagon created", e);
        juce::String ring; for (const auto& en : sketchOf(gs).entities) if (en.type == "circle" && en.construction) ring = en.id;
        check(ring.isNotEmpty() && !dim(gs, "diameter", ring, "", "holeDiameter + 2 mm").isEmpty(), "polygon size: diameter of its construction circle", e);
        double sideMin = 1e300, sideMax = 0; for (const auto& en : sketchOf(gs).entities) if (en.type == "line" && en.groupId == poly) { sideMin = std::min(sideMin, lengthOf(en)); sideMax = std::max(sideMax, lengthOf(en)); }
        check(near2(entityOf(gs, ring).radius, ((double) parameter("holeDiameter")["value"] + 2.0) / 2.0, 1e-8) && near2(sideMin, sideMax, 1e-6) && near2(sideMin, entityOf(gs, ring).radius, 1e-6), "a regular hexagon keeps equal sides = circumradius", juce::String(sideMin) + "/" + juce::String(sideMax) + " r=" + juce::String(entityOf(gs, ring).radius));
        check(service->addSketchArc(gs, 0, 50, 10, 50, 0, 60, arc, e) && !dim(gs, "angle", arc, "", "120 deg").isEmpty(), "arc sweep dimension", e);
        const auto& a = entityOf(gs, arc); double sweep = std::atan2(a.y2 - a.cy1, a.x2 - a.cx1) - std::atan2(a.y1 - a.cy1, a.x1 - a.cx1); while (sweep <= 0) sweep += 2 * kPi;
        check(near2(sweep * 180 / kPi, 120, 1e-6), "the arc sweeps 120 degrees", juce::String(sweep * 180 / kPi));
        check(!dim(gs, "radius", arc, "", "", true).isEmpty() && near2((double) dimInfo(gs, sketchOf(gs).referenceDimensions.back().id)["value"], a.radius), "arc reference radius", e);
        check(dim(gs, "length", arc, "", "5 mm").isEmpty() && e.contains("line"), "a length dimension on an arc is refused with a reason", e);
        check(dim(gs, "radius", l1, "", "5 mm").isEmpty(), "a radius on a line (from another sketch) is refused", e);
    }

    // ======== 8. Undo / redo ========
    {
        const auto before = snapshot();
        check(service->setParameter("wallThickness", "7 mm", "", e) && near2(lengthOf(entityOf(sk, l1)), 14, 1e-6), "wallThickness = 7 mm moves everything", e);
        check(service->undo(e) && snapshot() == before, "undo restores the parameter and every dimension's geometry", e);
        check(service->redo(e) && service->namedParameters().size() > 0 && parameter("wallThickness")["expression"].toString() == "7 mm" && near2(lengthOf(entityOf(sk, l1)), 14, 1e-6), "redo reapplies it", e);
        service->undo(e);
        check(service->addParameter("temp", "wallThickness / 2", "", e) && service->undo(e) && !parameter("temp").isObject(), "undo removes an added parameter", e);
        check(service->renameParameter("slotWidth", "ribWidth", e) && parameter("ribWidth").isObject() && parameter("holeDiameter")["expression"].toString() == "ribWidth + 1 mm" && dimInfo(sk, dLen)["expression"].toString() == "ribWidth", "rename rewrites the expressions of other parameters and of dimensions", e);
        check(service->undo(e) && parameter("slotWidth").isObject() && dimInfo(sk, dLen)["expression"].toString() == "slotWidth", "undo restores the old name everywhere", e);
        check(service->renameParameter("slotWidth", "wallThickness", e) == false && e.contains("already exists"), "rename onto an existing name is refused", e);
        check(service->setDimensionMode(sk, dV, false, e) && dimInfo(sk, dV)["mode"].toString() == "reference" && service->undo(e) && dimInfo(sk, dV)["mode"].toString() == "driving", "undo of a mode switch", e);
    }

    // ======== 9. Save and reopen ========
    {
        service->setDimensionLabel(sk, dLen, 0.5, 1.25, e);
        const auto file = folder.getChildFile("params.djo"); file.deleteFile();
        auto reopened = std::make_shared<CadCommandService>();
        check(service->save(file, e) && reopened->load(file, e), "save and reopen", e);
        bool same = reopened->namedParameters().size() == service->namedParameters().size();
        for (size_t i = 0; same && i < service->namedParameters().size(); ++i) same = service->namedParameters()[i].name == reopened->namedParameters()[i].name && service->namedParameters()[i].expression == reopened->namedParameters()[i].expression && service->namedParameters()[i].description == reopened->namedParameters()[i].description;
        check(same, "parameters (names, expressions, descriptions) survive");
        const auto* a = service->document().findSketch(sk); const auto* b = reopened->document().findSketch(sk);
        bool dimsSame = a != nullptr && b != nullptr && a->constraints.size() == b->constraints.size() && a->referenceDimensions.size() == b->referenceDimensions.size() && a->referenceDimensions.size() > 0;
        for (size_t i = 0; dimsSame && i < a->constraints.size(); ++i) dimsSame = a->constraints[i].expression == b->constraints[i].expression && near2(a->constraints[i].value, b->constraints[i].value, 1e-12) && a->constraints[i].labelSet == b->constraints[i].labelSet && near2(a->constraints[i].labelU, b->constraints[i].labelU) && near2(a->constraints[i].labelV, b->constraints[i].labelV);
        for (size_t i = 0; dimsSame && i < a->referenceDimensions.size(); ++i) dimsSame = a->referenceDimensions[i].id == b->referenceDimensions[i].id && a->referenceDimensions[i].type == b->referenceDimensions[i].type && a->referenceDimensions[i].labelSet == b->referenceDimensions[i].labelSet;
        check(dimsSame, "driving expressions, reference dimensions and annotation placement survive");
        check(b != nullptr && b->schema >= 3, "a sketch with Order 4 content is saved as schema 3 (older builds refuse it clearly)");
        check(reopened->setParameter("wallThickness", "2 mm", "", e) && near2(lengthOf(*[&]() -> const CadSketchEntity* { for (const auto& en : reopened->document().findSketch(sk)->entities) if (en.id == l1) return &en; return nullptr; }()), 4, 1e-6), "the reopened document is live: a parameter edit re-solves the sketch", e);
        const auto volumeReopened = [&] { const auto* f = reopened->document().find(solid); return f == nullptr ? -1.0 : volumeOf(f->shape); }();
        check(volumeReopened > 0, "dependent solids are regenerated on load", juce::String(volumeReopened));
    }

    // ======== 10. Units and precision ========
    {
        const auto before = snapshot();
        CadDisplaySettings inches; inches.lengthUnit = "in"; inches.lengthDecimals = 2; inches.angleUnit = "rad"; inches.angleDecimals = 3;
        check(service->setDisplaySettings(inches, e), "display units: inches and radians", e);
        check(snapshot() == before, "changing the display unit changes no stored dimension or coordinate");
        check(dimInfo(sk, dLen)["text"].toString().endsWith(" in") && dimInfo(sk, dAng)["text"].toString().endsWith(" rad"), "annotations are shown in the display units", dimInfo(sk, dLen)["text"].toString() + " / " + dimInfo(sk, dAng)["text"].toString());
        check(service->evaluateExpression("1", "length")["text"].toString() == "1 in" && near2((double) service->evaluateExpression("1", "length")["value"], 25.4), "a bare number typed while inches are displayed means inches, written explicitly");
        check(service->setDimensionExpression(sk, dP, "2", e) && near2((double) dimInfo(sk, dP)["value"], 50.8, 1e-9), "and is stored as 50.8 mm", e);
        CadDisplaySettings mm; mm.lengthUnit = "mm"; mm.lengthDecimals = 1;
        check(service->setDisplaySettings(mm, e) && near2((double) dimInfo(sk, dP)["value"], 50.8, 1e-9) && dimInfo(sk, dP)["text"].toString() == "50.8 mm", "switching back keeps the physical size (50.8 mm)", dimInfo(sk, dP)["text"].toString());
        CadDisplaySettings fine; fine.lengthDecimals = 6;
        check(service->setDisplaySettings(fine, e) && near2((double) dimInfo(sk, dP)["value"], 50.8, 1e-12), "display precision is independent of the stored value", e);
        CadDisplaySettings bogus; bogus.lengthUnit = "furlong";
        check(!service->setDisplaySettings(bogus, e) && e.contains("Unknown length unit"), "an unknown display unit is refused", e);
        bogus = {}; bogus.angleDecimals = 20;
        check(!service->setDisplaySettings(bogus, e), "an absurd precision is refused", e);
        service->setDisplaySettings({}, e);
    }

    // ======== 11. The same dimensions on a rotated sketch plane ========
    {
        const auto resetWall = service->setParameter("wallThickness", "4 mm", "", e);
        double refLen = 0, refAng = 0, refDx = 0, refR = 0;
        const auto scenario = [&](const juce::String& plane, double& len, double& ang, double& dx, double& r, bool& ok)
        {
            const auto a = line(plane, 0, 0, 10, 0), b = line(plane, 0, 5, 5, 9), c = line(plane, 30, 0, 35, 4), cc = circle(plane, 20, 0, 2), ra = line(plane, 60, 0, 63, 4);
            ok = !dim(plane, "length", a, "", "slotWidth").isEmpty() && !dim(plane, "angle", b, "", "armAngle / 3").isEmpty() && !dim(plane, "hdistance", c + ":p1", c + ":p2", "wallThickness * 2").isEmpty() && !dim(plane, "diameter", cc, "", "holeDiameter").isEmpty()
                && !dim(plane, "length", ra, "", "", true).isEmpty();
            len = lengthOf(entityOf(plane, a)); ang = angleDeg(entityOf(plane, b)); dx = entityOf(plane, c).x2 - entityOf(plane, c).x1; r = entityOf(plane, cc).radius;
        };
        bool okXY = false; const auto flat = newSketch(); scenario(flat, refLen, refAng, refDx, refR, okXY);
        check(resetWall && okXY, "reference scenario on the XY plane", e);
        int n = 0;
        for (const char* spec : { R"({"mode":"free","origin":[10,20,30],"rotation":[45,0,0]})", R"({"mode":"free","origin":[-5,3,8],"rotation":[30,20,45]})" })
        {
            ++n; juce::String plane; const bool made = service->createSketchPlane(juce::JSON::parse(spec), plane, e);
            double len = 0, ang = 0, dx = 0, r = 0; bool ok = false; if (made) scenario(plane, len, ang, dx, r, ok);
            check(made && ok && near2(len, refLen, 1e-8) && near2(ang, refAng, 1e-6) && near2(dx, refDx, 1e-8) && near2(r, refR, 1e-8), juce::String("driving and reference dimensions solve identically on a free plane ") + (n == 1 ? "(45 deg)" : "(30/20/45 deg)"), e);
            check(made && service->setParameter("wallThickness", n == 1 ? "5 mm" : "6 mm", "", e) && near2(entityOf(plane, sketchOf(plane).entities[0].id).x2 - entityOf(plane, sketchOf(plane).entities[0].id).x1, 2 * (n == 1 ? 5 : 6), 1e-8), "parameter edits propagate on the rotated plane", e);
            service->setParameter("wallThickness", "4 mm", "", e);
        }
        for (const char* plane : { "XZ", "YZ" })
        {
            double len = 0, ang = 0, dx = 0, r = 0; bool ok = false; const auto s2 = newSketch(plane); scenario(s2, len, ang, dx, r, ok);
            check(ok && near2(len, refLen, 1e-8) && near2(ang, refAng, 1e-6) && near2(dx, refDx, 1e-8) && near2(r, refR, 1e-8), juce::String("the same dimensions on the ") + plane + " plane", e);
        }
    }

    // ======== 12. Suggestions for the Dimension tool ========
    {
        const auto s3 = newSketch(); const auto a = line(s3, 0, 0, 5, 0), b = line(s3, 0, 0, 0, 5), c = circle(s3, 10, 10, 2), p = point(s3, 20, 20);
        check(service->suggestDimension(s3, { a }) == "length" && service->suggestDimension(s3, { c }) == "radius" && service->suggestDimension(s3, { a, b }) == "angle" && service->suggestDimension(s3, { a + ":p1", b + ":p2" }) == "pdistance"
              && service->suggestDimension(s3, { p, a }) == "linedistance" && service->suggestDimension(s3, { a, p }) == "linedistance" && service->suggestDimension(s3, { c, p }) == "pdistance" && service->suggestDimension(s3, { p }).isEmpty(), "the Dimension tool infers the dimension from what is picked");
        juce::String id; check(service->addSketchDimension(s3, "linedistance", a, p, "6 mm", false, id, e) && near2(std::abs(entityOf(s3, p).y1 - entityOf(s3, a).y1), 6, 1e-8), "a line picked before the point still dimensions point-to-line", e);
        check(!service->addSketchDimension(s3, "bogus", a, "", "", false, id, e) && e.contains("Unknown dimension type"), "an unknown dimension type is refused", e);
        check(!service->deleteSketchDimension(s3, "constraint-9999", e) && e.contains("Unknown dimension"), "deleting an unknown dimension is refused", e);
    }

    // ======== 13. Deleting things that dimensions use ========
    {
        check(service->deleteParameter("hubRadius", e) == false && e.contains("still used"), "a parameter used by a dimension cannot be deleted", e);
        const auto s4 = newSketch(); const auto a = line(s4, 0, 0, 5, 0);
        const auto refId = dim(s4, "length", a, "", "", true); const auto driveId = dim(s4, "pdistance", a + ":p1", a + ":p2", "7 mm");
        check(refId.isNotEmpty() && service->deleteSketchEntities(s4, { a }, e) && sketchOf(s4).referenceDimensions.empty() && sketchOf(s4).constraints.empty(), "deleting geometry removes the dimensions that measured it", e);
        (void) driveId;
        check(service->addParameter("loose", "1 mm", "", e) && service->deleteParameter("loose", e) && !parameter("loose").isObject(), "an unused parameter can be deleted", e);
    }

    report = obj({ { "name", "cad-sketch-order4-check" }, { "failed", failed }, { "checks", juce::var(rows) } });
    return failed == 0;
}
}
