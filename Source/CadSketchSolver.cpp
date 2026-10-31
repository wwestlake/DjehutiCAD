#include "CadSketchSolver.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <numeric>
#include <set>
#include <unordered_map>

namespace djehuti::cad::sketchsolver
{
namespace
{
constexpr double kTolerance = 1.0e-9;          // largest residual of a satisfied equation
constexpr double kDependent = 1.0e-7;          // distance (between unit rows) below which a row follows from the earlier ones
constexpr double kCollapsed = 1.0e-8;          // a line shorter than this is degenerate

struct Slots { int x1 = -1, y1 = -1, x2 = -1, y2 = -1, r = -1, ry = -1, ang = -1, cx1 = -1, cy1 = -1, cx2 = -1, cy2 = -1; std::vector<int> fit; };

// Every coordinate of every entity the sketch owns (mirror-derived copies follow their source and are not unknowns).
struct Model
{
    explicit Model(CadSketch& s) : sketch(s)
    {
        for (auto& e : s.entities)
        {
            if (e.mirrorOwner.isNotEmpty()) continue;
            Slots sl;
            const auto add = [&](double& v) { ptr.push_back(&v); x.push_back(v); return (int) ptr.size() - 1; };
            sl.x1 = add(e.x1); sl.y1 = add(e.y1);
            if (e.type == "line" || e.type == "bezier" || e.type == "arc" || e.type == "spline") { sl.x2 = add(e.x2); sl.y2 = add(e.y2); }
            if (e.type == "arc") { sl.cx1 = add(e.cx1); sl.cy1 = add(e.cy1); sl.r = add(e.radius); }
            if (e.type == "spline")
            {
                for (auto& v : e.fit) sl.fit.push_back(add(v));
                // An end tangent exists (as an unknown unit vector) once a tangent constraint made it explicit; (0,0) = the end follows the fit points.
                if (e.cx1 != 0.0 || e.cy1 != 0.0) { sl.cx1 = add(e.cx1); sl.cy1 = add(e.cy1); }
                if (e.cx2 != 0.0 || e.cy2 != 0.0) { sl.cx2 = add(e.cx2); sl.cy2 = add(e.cy2); }
            }
            if (e.type == "bezier") { sl.cx1 = add(e.cx1); sl.cy1 = add(e.cy1); sl.cx2 = add(e.cx2); sl.cy2 = add(e.cy2); }
            if (e.type == "circle" || e.type == "ellipse") sl.r = add(e.radius);
            if (e.type == "ellipse") { sl.ry = add(e.radiusY); sl.ang = add(e.angle); }
            byId[e.id] = (int) ents.size(); ents.push_back(&e); slots.push_back(sl);
        }
    }
    int find(const juce::String& token) const
    {
        const auto sep = token.indexOfChar(':');
        const auto found = byId.find(sep < 0 ? token : token.substring(0, sep));
        return found == byId.end() ? -1 : found->second;
    }
    bool point(const juce::String& token, int& xv, int& yv) const
    {
        const int i = find(token); if (i < 0) return false;
        const auto sep = token.indexOfChar(':'); const auto suffix = sep < 0 ? juce::String() : token.substring(sep + 1);
        const auto& s = slots[(size_t) i];
        if (suffix == "p2") { if (s.x2 < 0) return false; xv = s.x2; yv = s.y2; }
        else if (suffix == "c1" && s.cx1 >= 0) { xv = s.cx1; yv = s.cy1; }
        else if (suffix == "c2" && s.cx2 >= 0) { xv = s.cx2; yv = s.cy2; }
        else { xv = s.x1; yv = s.y1; }
        return true;
    }
    std::vector<int> varsOf(int entity) const
    {
        const auto& s = slots[(size_t) entity]; std::vector<int> v;
        for (const int i : { s.x1, s.y1, s.x2, s.y2, s.cx1, s.cy1, s.cx2, s.cy2, s.r, s.ry, s.ang }) if (i >= 0) v.push_back(i);
        for (const int i : s.fit) v.push_back(i);
        return v;
    }
    // A helper unknown that belongs to a constraint (the curve parameter of a point-on-Bezier constraint). Not stored in the sketch.
    int addAux(double value) { aux.push_back(value); ptr.push_back(&aux.back()); x.push_back(value); return (int) ptr.size() - 1; }
    int ownerOf(int variable) const
    {
        for (size_t e = 0; e < slots.size(); ++e) for (const int v : varsOf((int) e)) if (v == variable) return (int) e;
        return -1;
    }
    CadSketch& sketch;
    std::deque<double> aux;
    std::vector<double*> ptr; std::vector<double> x;
    std::vector<CadSketchEntity*> ents; std::vector<Slots> slots; std::map<juce::String, int> byId;
};

constexpr int kMaxVars = 12;

// Forward-mode dual numbers: a value and its gradient in the (at most kMaxVars) unknowns of one equation, so the nonlinear relations below
// are written once and differentiated exactly.
struct Dual
{
    double v = 0.0; double d[kMaxVars] = {};
};
inline Dual operator+(const Dual& a, const Dual& b) { Dual r; r.v = a.v + b.v; for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] + b.d[i]; return r; }
inline Dual operator-(const Dual& a, const Dual& b) { Dual r; r.v = a.v - b.v; for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] - b.d[i]; return r; }
inline Dual operator*(const Dual& a, const Dual& b) { Dual r; r.v = a.v * b.v; for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] * b.v + a.v * b.d[i]; return r; }
inline Dual operator/(const Dual& a, const Dual& b) { Dual r; r.v = a.v / b.v; for (int i = 0; i < kMaxVars; ++i) r.d[i] = (a.d[i] - r.v * b.d[i]) / b.v; return r; }
inline Dual operator+(const Dual& a, double b) { Dual r = a; r.v += b; return r; }
inline Dual operator-(const Dual& a, double b) { Dual r = a; r.v -= b; return r; }
inline Dual operator*(const Dual& a, double b) { Dual r; r.v = a.v * b; for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] * b; return r; }
inline Dual operator*(double b, const Dual& a) { return a * b; }
inline Dual operator/(const Dual& a, double b) { return a * (1.0 / b); }
inline double val(double a) { return a; }
inline double val(const Dual& a) { return a.v; }
inline double konst(const double*, double v) { return v; }
inline Dual konst(const Dual*, double v) { Dual r; r.v = v; return r; }
inline double root(double a) { return std::sqrt(a); }
inline Dual root(const Dual& a) { Dual r; r.v = std::sqrt(a.v); const double f = r.v > 1.0e-12 ? 0.5 / r.v : 0.0; for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] * f; return r; }
inline double arctan(double y, double x) { return std::atan2(y, x); }
inline Dual arctan(const Dual& y, const Dual& x)
{
    Dual r; r.v = std::atan2(y.v, x.v); const double den = x.v * x.v + y.v * y.v, f = den > 1.0e-24 ? 1.0 / den : 0.0;
    for (int i = 0; i < kMaxVars; ++i) r.d[i] = (x.v * y.d[i] - y.v * x.d[i]) * f;
    return r;
}

enum Kind { kHorizontal, kVertical, kLength, kRadius, kCoincidentAxis, kHold, kRightAngle, kArcEnd,
            // generic kinds (value and gradient from residualOf)
            kParallel, kPerpendicular, kPointOnLine, kTangentLineCircle, kTangentCircles, kEqualLength, kPointOnCircle, kPointOnEllipse, kPointOnBezier,
            kAngleLines, kAngleLine, kUnit, kTanParallel, kTanRadial, kTanTan, kSymPerp, kSymMid, kLinear, kPointLineDist };

struct Equation
{
    int constraint = -1;      // index into sketch.constraints; -1 for the implicit right angles of a rectangle group
    Kind kind = kHorizontal;
    int v[kMaxVars] {}; int n = 0;
    double value = 0.0;
    double w[4] {};           // coefficients (kLinear) and fixed choices made when the equation was built (tangency side, internal/external)
    juce::String group;       // rectangle group (kRightAngle) or arc id (kArcEnd)
    bool fixedHold() const { return kind == kHold; }
};

inline double sinOf(double a) { return std::sin(a); }
inline double cosOf(double a) { return std::cos(a); }
inline Dual sinOf(const Dual& a) { Dual r; r.v = std::sin(a.v); const double f = std::cos(a.v); for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] * f; return r; }
inline Dual cosOf(const Dual& a) { Dual r; r.v = std::cos(a.v); const double f = -std::sin(a.v); for (int i = 0; i < kMaxVars; ++i) r.d[i] = a.d[i] * f; return r; }

template <class T> T lengthOf(const T& dx, const T& dy, const T* a)
{
    const T l = root(dx * dx + dy * dy);
    return val(l) < 1.0e-9 ? konst(a, 1.0e-9) : l;   // a collapsed line has no direction; the guard keeps the row finite
}
// Signed angle between two directions (u then w), taken modulo pi after removing `shift`: zero when they are parallel (shift 0) or square (shift pi/2).
// Unlike sin / cos forms its gradient never vanishes, so a conflicting or distant start still has a direction to move in.
template <class T> T modAngle(const T& ux, const T& uy, const T& wx, const T& wy, double shift)
{
    const double pi = 3.14159265358979323846;
    const T d = arctan(ux * wy - uy * wx, ux * wx + uy * wy) - shift;
    return d - pi * std::round(val(d) / pi);
}
template <class T> T wrapped(const T& angle, double target)
{
    T d = angle - target; const double turns = std::round(val(d) / (2.0 * 3.14159265358979323846));
    return d - 2.0 * 3.14159265358979323846 * turns;
}

// Residual of the generic equations, with the unknowns in the order of Equation::v.
template <class T> T residualOf(const Equation& q, const T* a)
{
    switch (q.kind)
    {
        case kParallel: case kPerpendicular:
        {
            return modAngle(a[2] - a[0], a[3] - a[1], a[6] - a[4], a[7] - a[5], q.kind == kParallel ? 0.0 : 1.5707963267948966);
        }
        case kPointOnLine:     // distance of P from the (infinite) line through a and b
        {
            const T dx = a[4] - a[2], dy = a[5] - a[3];
            return (dx * (a[1] - a[3]) - dy * (a[0] - a[2])) / lengthOf(dx, dy, a);
        }
        case kTangentLineCircle:   // signed distance of the centre from the line equals the radius (the side is kept as built)
        {
            const T dx = a[2] - a[0], dy = a[3] - a[1];
            return q.w[0] * ((dx * (a[5] - a[1]) - dy * (a[4] - a[0])) / lengthOf(dx, dy, a)) - a[6];
        }
        case kTangentCircles:      // centre distance equals r1 + r2 (external) or |r1 - r2| (internal), as built
        {
            const T dx = a[3] - a[0], dy = a[4] - a[1];
            return root(dx * dx + dy * dy) - (q.w[0] * a[2] + q.w[1] * a[5]);
        }
        case kEqualLength:
        {
            const T ax = a[2] - a[0], ay = a[3] - a[1], bx = a[6] - a[4], by = a[7] - a[5];
            return root(ax * ax + ay * ay) - root(bx * bx + by * by);
        }
        case kPointOnCircle:
        {
            const T dx = a[0] - a[2], dy = a[1] - a[3];
            return root(dx * dx + dy * dy) - a[4];
        }
        case kPointOnEllipse:
        {
            const T dx = a[0] - a[2], dy = a[1] - a[3];
            const T cosA = cosOf(a[6]), sinA = sinOf(a[6]);
            const T lx = cosA * dx + sinA * dy, ly = cosA * dy - sinA * dx;
            return (lx * lx) / (a[4] * a[4]) + (ly * ly) / (a[5] * a[5]) - 1.0;
        }
        case kPointOnBezier:       // one coordinate of P - B(t); the other row shares the curve parameter t
        {
            const T t = a[10], u = konst(a, 1.0) - t;
            const int k = (int) q.w[0];
            const T curve = u * u * u * a[2 + k] + 3.0 * u * u * t * a[4 + k] + 3.0 * u * t * t * a[6 + k] + t * t * t * a[8 + k];
            return a[k] - curve;
        }
        case kAngleLines:          // directed angle from the first direction to the second, against the target in q.value (radians)
        {
            const T ax = a[2] - a[0], ay = a[3] - a[1], bx = a[6] - a[4], by = a[7] - a[5];
            return wrapped(arctan(ax * by - ay * bx, ax * bx + ay * by), q.value);
        }
        case kAngleLine:
            return wrapped(arctan(a[3] - a[1], a[2] - a[0]), q.value);
        case kUnit:
            return root(a[0] * a[0] + a[1] * a[1]) - 1.0;
        case kTanParallel:         // spline end tangent t (a0,a1) is parallel to the line a2..a5
        {
            return modAngle(a[0], a[1], a[4] - a[2], a[5] - a[3], 0.0);
        }
        case kTanRadial:           // spline end tangent t is perpendicular to the radius to the end point P (a2,a3) from the centre (a4,a5)
        {
            return modAngle(a[0], a[1], a[2] - a[4], a[3] - a[5], 1.5707963267948966);
        }
        case kTanTan:
            return modAngle(a[0], a[1], a[2], a[3], 0.0);
        case kSymPerp:             // P1P2 is perpendicular to the axis
        {
            const T dx = a[6] - a[4], dy = a[7] - a[5];
            return (dx * (a[2] - a[0]) + dy * (a[3] - a[1])) / lengthOf(dx, dy, a);
        }
        case kSymMid:              // the midpoint of P1P2 lies on the axis
        {
            const T dx = a[6] - a[4], dy = a[7] - a[5];
            const T mx = (a[0] + a[2]) * 0.5 - a[4], my = (a[1] + a[3]) * 0.5 - a[5];
            return (dx * my - dy * mx) / lengthOf(dx, dy, a);
        }
        case kPointLineDist:       // signed distance of P (a0,a1) from the line a2..a5 on the side it was dimensioned on, minus the value
        {
            const T dx = a[4] - a[2], dy = a[5] - a[3];
            return q.w[0] * ((dx * (a[1] - a[3]) - dy * (a[0] - a[2])) / lengthOf(dx, dy, a)) - q.value;
        }
        case kLinear:
        {
            T r = konst(a, -q.value);
            for (int k = 0; k < q.n; ++k) r = r + a[k] * q.w[k];
            return r;
        }
        default: break;
    }
    return konst(a, 0.0);
}

// Residual of one equation, and its gradient in the order of its variables.
double evaluate(const Equation& q, const std::vector<double>& x, double* g)
{
    if (q.kind >= kParallel)
    {
        Dual a[kMaxVars];
        for (int k = 0; k < q.n; ++k) { a[k].v = x[(size_t) q.v[k]]; a[k].d[k] = 1.0; }
        const Dual r = residualOf(q, a);
        for (int k = 0; k < q.n; ++k) g[k] = r.d[k];
        return r.v;
    }
    switch (q.kind)
    {
        case kHorizontal: case kVertical: g[0] = -1.0; g[1] = 1.0; return x[(size_t) q.v[1]] - x[(size_t) q.v[0]];
        case kRadius: g[0] = 1.0; return x[(size_t) q.v[0]] - q.value;
        case kHold: g[0] = 1.0; return x[(size_t) q.v[0]] - q.value;
        case kCoincidentAxis: g[0] = 1.0; g[1] = -1.0; return x[(size_t) q.v[0]] - x[(size_t) q.v[1]];
        case kLength:
        {
            const double dx = x[(size_t) q.v[2]] - x[(size_t) q.v[0]], dy = x[(size_t) q.v[3]] - x[(size_t) q.v[1]], d = std::hypot(dx, dy);
            const double ux = d > 1.0e-9 ? dx / d : 1.0, uy = d > 1.0e-9 ? dy / d : 0.0;   // a collapsed line may grow in any direction
            g[0] = -ux; g[1] = -uy; g[2] = ux; g[3] = uy;
            return d - q.value;
        }
        case kArcEnd:   // an end of an arc stays on its circle: |p - c| = r
        {
            const double dx = x[(size_t) q.v[0]] - x[(size_t) q.v[2]], dy = x[(size_t) q.v[1]] - x[(size_t) q.v[3]], d = std::hypot(dx, dy);
            const double ux = d > 1.0e-9 ? dx / d : 1.0, uy = d > 1.0e-9 ? dy / d : 0.0;
            g[0] = ux; g[1] = uy; g[2] = -ux; g[3] = -uy; g[4] = -1.0;
            return d - x[(size_t) q.v[4]];
        }
        case kRightAngle:
        {
            const double ax = x[(size_t) q.v[2]] - x[(size_t) q.v[0]], ay = x[(size_t) q.v[3]] - x[(size_t) q.v[1]];
            const double bx = x[(size_t) q.v[6]] - x[(size_t) q.v[4]], by = x[(size_t) q.v[7]] - x[(size_t) q.v[5]];
            const double s = 1.0 / (std::max(std::hypot(ax, ay), 1.0e-9) * std::max(std::hypot(bx, by), 1.0e-9));   // cosine of the angle; the scale is not differentiated
            g[0] = -bx * s; g[1] = -by * s; g[2] = bx * s; g[3] = by * s; g[4] = -ax * s; g[5] = -ay * s; g[6] = ax * s; g[7] = ay * s;
            return (ax * bx + ay * by) * s;
        }
    }
    return 0.0;
}

juce::String groupLabel(const Equation& q) { return q.kind == kArcEnd ? "arc " + q.group : q.kind == kUnit ? "spline " + q.group : "rectangle " + q.group; }

bool isGeometric(const juce::String& type)
{
    return type == "parallel" || type == "perpendicular" || type == "collinear" || type == "tangent" || type == "concentric" || type == "equalLength"
        || type == "equalRadius" || type == "midpoint" || type == "symmetric" || type == "angle" || type == "pointOn";
}

juce::String displayName(const juce::String& type)
{
    if (type == "equalLength") return "Equal length";
    if (type == "equalRadius") return "Equal radius";
    if (type == "pointOn") return "Point on";
    return type.substring(0, 1).toUpperCase() + type.substring(1);
}

// The equations of the geometric relations (Order 3). Returns false with a plain-language reason when the named geometry cannot take the relation.
bool buildGeometric(Model& m, const CadSketchConstraint& c, int index, std::vector<Equation>& out, juce::String& problem)
{
    const auto suffixOf = [](const juce::String& token) { const auto sep = token.indexOfChar(':'); return sep < 0 ? juce::String() : token.substring(sep + 1); };
    const auto typeOf = [&](int e) { return m.ents[(size_t) e]->type; };
    const auto isCircular = [&](int e) { return typeOf(e) == "circle" || typeOf(e) == "arc"; };
    const auto centreOf = [&](int e, int& cx, int& cy)
    {
        const auto& s = m.slots[(size_t) e]; const auto& t = typeOf(e);
        if (t == "arc") { cx = s.cx1; cy = s.cy1; return true; }
        if (t == "circle" || t == "ellipse" || t == "point") { cx = s.x1; cy = s.y1; return true; }
        return false;
    };
    const auto add = [&](Equation q) { q.constraint = index; out.push_back(q); };
    const auto lineVars = [&](Equation& q, int at, int e) { const auto& s = m.slots[(size_t) e]; q.v[at] = s.x1; q.v[at + 1] = s.y1; q.v[at + 2] = s.x2; q.v[at + 3] = s.y2; };
    const auto name = displayName(c.type);
    const int e1 = m.find(c.firstEntity), e2 = c.secondEntity.isEmpty() ? -1 : m.find(c.secondEntity);
    if (e1 < 0) { problem = name + " references missing geometry: " + c.firstEntity; return false; }
    if (e2 < 0 && c.type != "angle") { problem = name + " needs a second piece of geometry" + (c.secondEntity.isEmpty() ? juce::String(".") : " (missing: " + c.secondEntity + ").") ; return false; }
    const auto isLine = [&](int e) { return e >= 0 && typeOf(e) == "line"; };
    const auto x = [&](int var) { return m.x[(size_t) var]; };

    if (c.type == "parallel" || c.type == "perpendicular" || c.type == "collinear")
    {
        if (!isLine(e1) || !isLine(e2) || e1 == e2) { problem = name + " needs two different lines."; return false; }
        Equation q; q.kind = c.type == "perpendicular" ? kPerpendicular : kParallel; q.n = 8; lineVars(q, 0, e1); lineVars(q, 4, e2); add(q);
        if (c.type == "collinear")   // the second line also passes through the first
        {
            Equation r; r.kind = kPointOnLine; r.n = 6; const auto& s2 = m.slots[(size_t) e2]; r.v[0] = s2.x1; r.v[1] = s2.y1; lineVars(r, 2, e1); add(r);
        }
        return true;
    }
    if (c.type == "equalLength")
    {
        if (!isLine(e1) || !isLine(e2) || e1 == e2) { problem = "Equal length needs two different lines."; return false; }
        Equation q; q.kind = kEqualLength; q.n = 8; lineVars(q, 0, e1); lineVars(q, 4, e2); add(q); return true;
    }
    if (c.type == "equalRadius")
    {
        if (!isCircular(e1) || !isCircular(e2) || e1 == e2) { problem = "Equal radius needs two different circles or arcs."; return false; }
        Equation q; q.kind = kLinear; q.n = 2; q.v[0] = m.slots[(size_t) e1].r; q.v[1] = m.slots[(size_t) e2].r; q.w[0] = 1.0; q.w[1] = -1.0; add(q); return true;
    }
    if (c.type == "concentric")
    {
        int ax = 0, ay = 0, bx = 0, by = 0;
        if (e1 == e2 || !centreOf(e1, ax, ay) || !centreOf(e2, bx, by) || typeOf(e1) == "point" || typeOf(e2) == "point") { problem = "Concentric needs two different circles, arcs or ellipses."; return false; }
        Equation q; q.kind = kCoincidentAxis; q.n = 2; q.v[0] = ax; q.v[1] = bx; add(q); q.v[0] = ay; q.v[1] = by; add(q); return true;
    }
    if (c.type == "midpoint")
    {
        int px = 0, py = 0;
        if (!isLine(e2) || !m.point(c.firstEntity, px, py)) { problem = "Midpoint needs a point (an endpoint, centre or point) and a line."; return false; }
        const auto& s = m.slots[(size_t) e2];
        if (m.find(c.firstEntity) == e2) { problem = "A line's own endpoint cannot be its midpoint."; return false; }
        Equation q; q.kind = kLinear; q.n = 3; q.w[0] = 1.0; q.w[1] = -0.5; q.w[2] = -0.5;
        q.v[0] = px; q.v[1] = s.x1; q.v[2] = s.x2; add(q);
        q.v[0] = py; q.v[1] = s.y1; q.v[2] = s.y2; add(q);
        return true;
    }
    if (c.type == "symmetric")
    {
        int ax = 0, ay = 0, bx = 0, by = 0;
        if (!m.point(c.firstEntity, ax, ay) || !m.point(c.secondEntity, bx, by) || (ax == bx && ay == by)) { problem = "Symmetric needs two different points (endpoints, centres or points)."; return false; }
        if (c.thirdEntity == "axis:x" || c.thirdEntity == "axis:y")   // mirror in the sketch's horizontal (v = 0) or vertical (u = 0) axis
        {
            const bool horizontal = c.thirdEntity == "axis:x";
            Equation q; q.kind = kLinear; q.n = 2; q.w[0] = 1.0;
            q.v[0] = ax; q.v[1] = bx; q.w[1] = horizontal ? -1.0 : 1.0; add(q);
            q.v[0] = ay; q.v[1] = by; q.w[1] = horizontal ? 1.0 : -1.0; add(q);
            return true;
        }
        const int axis = m.find(c.thirdEntity);
        if (!isLine(axis)) { problem = "Symmetric needs an axis: a line, \"axis:x\" or \"axis:y\"."; return false; }
        if (axis == m.find(c.firstEntity) || axis == m.find(c.secondEntity)) { problem = "The axis of a symmetric constraint cannot be one of its two points' own line."; return false; }
        Equation q; q.kind = kSymPerp; q.n = 8; q.v[0] = ax; q.v[1] = ay; q.v[2] = bx; q.v[3] = by; lineVars(q, 4, axis); add(q);
        q.kind = kSymMid; add(q);
        return true;
    }
    if (c.type == "angle")
    {
        if (!std::isfinite(c.value)) { problem = "Angle needs a finite value in degrees."; return false; }
        const double target = c.value * 3.14159265358979323846 / 180.0;
        Equation q; q.value = target;
        if (e2 < 0 && isLine(e1)) { q.kind = kAngleLine; q.n = 4; lineVars(q, 0, e1); add(q); return true; }          // against the sketch's horizontal axis
        if (e2 < 0 && typeOf(e1) == "arc")                                                                             // sweep of an arc
        {
            const auto& s = m.slots[(size_t) e1]; q.kind = kAngleLines; q.n = 8;
            q.v[0] = s.cx1; q.v[1] = s.cy1; q.v[2] = s.x1; q.v[3] = s.y1; q.v[4] = s.cx1; q.v[5] = s.cy1; q.v[6] = s.x2; q.v[7] = s.y2; add(q); return true;
        }
        if (!isLine(e1) || !isLine(e2) || e1 == e2) { problem = "Angle needs a line (against the horizontal), an arc (its sweep), or two different lines."; return false; }
        q.kind = kAngleLines; q.n = 8; lineVars(q, 0, e1); lineVars(q, 4, e2); add(q); return true;
    }
    if (c.type == "pointOn")
    {
        int px = 0, py = 0;
        if (!m.point(c.firstEntity, px, py)) { problem = "Point on needs a point (an endpoint, centre or point)."; return false; }
        const auto& s = m.slots[(size_t) e2]; const auto& t = typeOf(e2);
        if (t == "line")
        {
            if (m.find(c.firstEntity) == e2) { problem = "A line's own endpoint is already on the line."; return false; }
            Equation q; q.kind = kPointOnLine; q.n = 6; q.v[0] = px; q.v[1] = py; lineVars(q, 2, e2); add(q); return true;
        }
        if (t == "circle" || t == "arc")
        {
            if (m.find(c.firstEntity) == e2 && suffixOf(c.firstEntity) != "c1") { problem = "The ends of an arc are already on its circle."; return false; }
            int cx = 0, cy = 0; centreOf(e2, cx, cy);
            Equation q; q.kind = kPointOnCircle; q.n = 5; q.v[0] = px; q.v[1] = py; q.v[2] = cx; q.v[3] = cy; q.v[4] = s.r; add(q); return true;
        }
        if (t == "ellipse")
        {
            Equation q; q.kind = kPointOnEllipse; q.n = 7; q.v[0] = px; q.v[1] = py; q.v[2] = s.x1; q.v[3] = s.y1; q.v[4] = s.r; q.v[5] = s.ry; q.v[6] = s.ang; add(q); return true;
        }
        if (t == "bezier")
        {
            double best = 1.0e300, bestT = 0.5;
            for (int k = 0; k <= 200; ++k)
            {
                const double tt = k / 200.0, u = 1.0 - tt;
                const double bx = u * u * u * x(s.x1) + 3 * u * u * tt * x(s.cx1) + 3 * u * tt * tt * x(s.cx2) + tt * tt * tt * x(s.x2);
                const double by = u * u * u * x(s.y1) + 3 * u * u * tt * x(s.cy1) + 3 * u * tt * tt * x(s.cy2) + tt * tt * tt * x(s.y2);
                const double d = std::hypot(bx - x(px), by - x(py)); if (d < best) { best = d; bestT = tt; }
            }
            const int tv = m.addAux(bestT);
            for (int axisIndex = 0; axisIndex < 2; ++axisIndex)
            {
                Equation q; q.kind = kPointOnBezier; q.n = 11; q.w[0] = axisIndex;
                q.v[0] = axisIndex == 0 ? px : py; q.v[1] = axisIndex == 0 ? py : px;   // only the pair matching `axisIndex` is read: v[k] must be the coordinate k
                q.v[0] = px; q.v[1] = py;
                q.v[2] = s.x1; q.v[3] = s.y1; q.v[4] = s.cx1; q.v[5] = s.cy1; q.v[6] = s.cx2; q.v[7] = s.cy2; q.v[8] = s.x2; q.v[9] = s.y2; q.v[10] = tv;
                add(q);
            }
            return true;
        }
        problem = "Point on is not available for a " + t + " yet.";
        return false;
    }
    if (c.type == "tangent")
    {
        const auto t1 = typeOf(e1), t2 = typeOf(e2);
        if (e1 == e2) { problem = "Tangent needs two different pieces of geometry."; return false; }
        // A spline relation is about the direction of one end of the spline.
        const auto splineEnd = [&](int e, const juce::String& token, int& tx, int& ty, int& px, int& py)
        {
            const auto& s = m.slots[(size_t) e]; const auto which = suffixOf(token);
            if (which != "p1" && which != "p2") { problem = "Tangent on a spline needs one of its ends (" + token + ":p1 or :p2)."; return false; }
            tx = which == "p1" ? s.cx1 : s.cx2; ty = which == "p1" ? s.cy1 : s.cy2; px = which == "p1" ? s.x1 : s.x2; py = which == "p1" ? s.y1 : s.y2;
            if (tx < 0) { problem = "The end direction of " + token + " is not explicit yet."; return false; }
            return true;
        };
        if (t1 == "spline" || t2 == "spline")
        {
            const bool firstSpline = t1 == "spline"; const int se = firstSpline ? e1 : e2, oe = firstSpline ? e2 : e1;
            const auto& stoken = firstSpline ? c.firstEntity : c.secondEntity; const auto& otoken = firstSpline ? c.secondEntity : c.firstEntity;
            int tx = 0, ty = 0, px = 0, py = 0;
            if (!splineEnd(se, stoken, tx, ty, px, py)) return false;
            const auto ot = typeOf(oe);
            Equation q;
            if (ot == "line") { q.kind = kTanParallel; q.n = 6; q.v[0] = tx; q.v[1] = ty; lineVars(q, 2, oe); add(q); return true; }
            if (ot == "circle" || ot == "arc")
            {
                int cx = 0, cy = 0; centreOf(oe, cx, cy);
                q.kind = kTanRadial; q.n = 6; q.v[0] = tx; q.v[1] = ty; q.v[2] = px; q.v[3] = py; q.v[4] = cx; q.v[5] = cy; add(q); return true;
            }
            if (ot == "spline")
            {
                int ux = 0, uy = 0, qx = 0, qy = 0;
                if (!splineEnd(oe, otoken, ux, uy, qx, qy)) return false;
                q.kind = kTanTan; q.n = 4; q.v[0] = tx; q.v[1] = ty; q.v[2] = ux; q.v[3] = uy; add(q); return true;
            }
            problem = "A spline end can be tangent to a line, circle, arc or another spline end."; return false;
        }
        // Curves already joined end to end are tangent *at the joint* (the distance forms below are stationary there): a line is square to the arc's
        // radius at the shared end; two arcs have their centres and the shared end in one line.
        const auto joint = [&](int a, int b, int& pa, int& pb)   // a: line or arc, b: arc. The coincident constraint's two token ends, as arc end variables
        {
            for (const auto& k : m.sketch.constraints)
            {
                if (k.type != "coincident") continue;
                for (int flip = 0; flip < 2; ++flip)
                {
                    const auto& u = flip == 0 ? k.firstEntity : k.secondEntity; const auto& v = flip == 0 ? k.secondEntity : k.firstEntity;
                    if (m.find(u) != a || m.find(v) != b) continue;
                    const auto su = suffixOf(u), sv = suffixOf(v); if ((su != "p1" && su != "p2") || (sv != "p1" && sv != "p2") || typeOf(b) != "arc") continue;
                    const auto& sb = m.slots[(size_t) b]; pa = sv == "p1" ? sb.x1 : sb.x2; pb = sv == "p1" ? sb.y1 : sb.y2; return true;
                }
            }
            return false;
        };
        if ((t1 == "line" && t2 == "arc") || (t1 == "arc" && t2 == "line"))
        {
            const int le = t1 == "line" ? e1 : e2, ae = t1 == "line" ? e2 : e1; int px = 0, py = 0;
            if (joint(le, ae, px, py))
            {
                const auto& as = m.slots[(size_t) ae];
                Equation q; q.kind = kPerpendicular; q.n = 8; lineVars(q, 0, le); q.v[4] = as.cx1; q.v[5] = as.cy1; q.v[6] = px; q.v[7] = py; add(q); return true;
            }
        }
        if (t1 == "arc" && t2 == "arc")
        {
            int px = 0, py = 0;
            if (joint(e1, e2, px, py))
            {
                const auto &a = m.slots[(size_t) e1], &b = m.slots[(size_t) e2];
                Equation q; q.kind = kParallel; q.n = 8; q.v[0] = a.cx1; q.v[1] = a.cy1; q.v[2] = px; q.v[3] = py; q.v[4] = b.cx1; q.v[5] = b.cy1; q.v[6] = px; q.v[7] = py; add(q); return true;
            }
        }
        if ((t1 == "line" && isCircular(e2)) || (isCircular(e1) && t2 == "line"))
        {
            const int le = t1 == "line" ? e1 : e2, ce = t1 == "line" ? e2 : e1; const auto& ls = m.slots[(size_t) le]; const auto& cs = m.slots[(size_t) ce];
            int cx = 0, cy = 0; centreOf(ce, cx, cy);
            const double dx = x(ls.x2) - x(ls.x1), dy = x(ls.y2) - x(ls.y1);
            const double side = dx * (x(cy) - x(ls.y1)) - dy * (x(cx) - x(ls.x1));
            Equation q; q.kind = kTangentLineCircle; q.n = 7; lineVars(q, 0, le); q.v[4] = cx; q.v[5] = cy; q.v[6] = cs.r; q.w[0] = side >= 0.0 ? 1.0 : -1.0; add(q); return true;
        }
        if (isCircular(e1) && isCircular(e2))
        {
            int ax = 0, ay = 0, bx = 0, by = 0; centreOf(e1, ax, ay); centreOf(e2, bx, by);
            const auto& a = m.slots[(size_t) e1]; const auto& b = m.slots[(size_t) e2];
            const double d = std::hypot(x(bx) - x(ax), x(by) - x(ay)), r1 = x(a.r), r2 = x(b.r);
            const bool external = std::abs(d - (r1 + r2)) <= std::abs(d - std::abs(r1 - r2));
            Equation q; q.kind = kTangentCircles; q.n = 6; q.v[0] = ax; q.v[1] = ay; q.v[2] = a.r; q.v[3] = bx; q.v[4] = by; q.v[5] = b.r;
            if (external) { q.w[0] = 1.0; q.w[1] = 1.0; } else { const double sgn = r1 >= r2 ? 1.0 : -1.0; q.w[0] = sgn; q.w[1] = -sgn; }
            add(q); return true;
        }
        problem = "Tangent needs a line, circle, arc or spline end paired with a circle, arc, line or spline end (a line is not tangent to a line)."; return false;
    }
    problem = "Unsupported sketch constraint: " + c.type;
    return false;
}

// Builds the equations of a sketch. Strict: a constraint that names something missing is an error; otherwise it is skipped.
bool build(Model& m, std::vector<Equation>& out, juce::String& error, bool strict)
{
    const auto& cs = m.sketch.constraints;
    const auto fail = [&](const juce::String& message) { if (strict) error = message; return !strict; };
    for (size_t i = 0; i < cs.size(); ++i)
    {
        const auto& c = cs[i]; Equation q; q.constraint = (int) i;
        if (c.type == "horizontal" || c.type == "vertical")
        {
            const int e = m.find(c.firstEntity);
            if (e < 0 || m.ents[(size_t) e]->type != "line") { if (!fail("Constraint references missing line: " + c.firstEntity)) return false; continue; }
            const auto& s = m.slots[(size_t) e];
            q.kind = c.type == "horizontal" ? kHorizontal : kVertical; q.n = 2;
            q.v[0] = c.type == "horizontal" ? s.y1 : s.x1; q.v[1] = c.type == "horizontal" ? s.y2 : s.x2; out.push_back(q);
        }
        else if (c.type == "length" || c.type == "distance")
        {
            const int e = m.find(c.firstEntity);
            if (e < 0 || m.ents[(size_t) e]->type != "line" || !(c.value > 0.0)) { if (!fail("Invalid line length constraint.")) return false; continue; }
            const auto& s = m.slots[(size_t) e];
            q.kind = kLength; q.n = 4; q.v[0] = s.x1; q.v[1] = s.y1; q.v[2] = s.x2; q.v[3] = s.y2; q.value = c.value; out.push_back(q);
        }
        else if (c.type == "hdistance" || c.type == "vdistance" || c.type == "pdistance")
        {
            int ax = 0, ay = 0, bx = 0, by = 0;
            if (!m.point(c.firstEntity, ax, ay) || !m.point(c.secondEntity, bx, by) || !(c.value > 0.0) || !std::isfinite(c.value)) { if (!fail("Invalid distance dimension between " + c.firstEntity + " and " + c.secondEntity + ".")) return false; continue; }
            if (c.type == "pdistance") { q.kind = kLength; q.n = 4; q.v[0] = ax; q.v[1] = ay; q.v[2] = bx; q.v[3] = by; q.value = c.value; out.push_back(q); }
            else
            {
                // The distance along one axis keeps the direction it was drawn in (first point to second).
                const bool horizontal = c.type == "hdistance"; const double span = m.x[(size_t) (horizontal ? bx : by)] - m.x[(size_t) (horizontal ? ax : ay)], sign = span < 0.0 ? -1.0 : 1.0;
                q.kind = kLinear; q.n = 2; q.v[0] = horizontal ? ax : ay; q.v[1] = horizontal ? bx : by; q.w[0] = -sign; q.w[1] = sign; q.value = c.value; out.push_back(q);
            }
        }
        else if (c.type == "linedistance")
        {
            int px = 0, py = 0; const int le = m.find(c.secondEntity);
            if (!m.point(c.firstEntity, px, py) || le < 0 || m.ents[(size_t) le]->type != "line" || m.find(c.firstEntity) == le || !(c.value > 0.0) || !std::isfinite(c.value)) { if (!fail("Invalid point-to-line distance between " + c.firstEntity + " and " + c.secondEntity + ".")) return false; continue; }
            const auto& ls = m.slots[(size_t) le];
            const double dx = m.x[(size_t) ls.x2] - m.x[(size_t) ls.x1], dy = m.x[(size_t) ls.y2] - m.x[(size_t) ls.y1];
            const double side = dx * (m.x[(size_t) py] - m.x[(size_t) ls.y1]) - dy * (m.x[(size_t) px] - m.x[(size_t) ls.x1]);
            q.kind = kPointLineDist; q.n = 6; q.v[0] = px; q.v[1] = py; q.v[2] = ls.x1; q.v[3] = ls.y1; q.v[4] = ls.x2; q.v[5] = ls.y2; q.w[0] = side < 0.0 ? -1.0 : 1.0; q.value = c.value; out.push_back(q);
        }
        else if (c.type == "radius" || c.type == "diameter")
        {
            const int e = m.find(c.firstEntity);
            if (e < 0 || (m.ents[(size_t) e]->type != "circle" && m.ents[(size_t) e]->type != "arc") || !(c.value > 0.0)) { if (!fail("Invalid circle radius constraint.")) return false; continue; }
            q.kind = kRadius; q.n = 1; q.v[0] = m.slots[(size_t) e].r; q.value = c.type == "diameter" ? c.value / 2.0 : c.value; out.push_back(q);
        }
        else if (c.type == "coincident")
        {
            int ax = 0, ay = 0, bx = 0, by = 0;
            if (!m.point(c.firstEntity, ax, ay) || !m.point(c.secondEntity, bx, by)) { if (!fail("Coincident constraint references missing endpoints.")) return false; continue; }
            q.kind = kCoincidentAxis; q.n = 2; q.v[0] = ax; q.v[1] = bx; out.push_back(q);
            q.v[0] = ay; q.v[1] = by; out.push_back(q);
        }
        else if (c.type == "fixed")
        {
            const int e = m.find(c.firstEntity);
            if (e < 0) { if (!fail("Fixed constraint references missing entity: " + c.firstEntity)) return false; continue; }
            for (const int var : m.varsOf(e)) { Equation h; h.constraint = (int) i; h.kind = kHold; h.n = 1; h.v[0] = var; h.value = m.x[(size_t) var]; out.push_back(h); }
        }
        else if (isGeometric(c.type))
        {
            juce::String problem;
            if (!buildGeometric(m, c, (int) i, out, problem)) { if (!fail(problem)) return false; continue; }
        }
    }
    // An arc's two ends stay on its circle (its centre and radius are unknowns like any other).
    for (size_t e = 0; e < m.ents.size(); ++e)
    {
        if (m.ents[e]->type != "arc") continue;
        const auto& s = m.slots[e];
        for (int end = 0; end < 2; ++end)
        {
            Equation q; q.kind = kArcEnd; q.n = 5; q.group = m.ents[e]->id;
            q.v[0] = end == 0 ? s.x1 : s.x2; q.v[1] = end == 0 ? s.y1 : s.y2; q.v[2] = s.cx1; q.v[3] = s.cy1; q.v[4] = s.r;
            out.push_back(q);
        }
    }
    // A spline end made explicit by a tangent constraint is a direction: a unit vector.
    for (size_t e = 0; e < m.ents.size(); ++e)
    {
        if (m.ents[e]->type != "spline") continue;
        const auto& s = m.slots[e];
        if (s.cx1 >= 0) { Equation q; q.kind = kUnit; q.n = 2; q.group = m.ents[e]->id + " start direction"; q.v[0] = s.cx1; q.v[1] = s.cy1; out.push_back(q); }
        if (s.cx2 >= 0) { Equation q; q.kind = kUnit; q.n = 2; q.group = m.ents[e]->id + " end direction"; q.v[0] = s.cx2; q.v[1] = s.cy2; out.push_back(q); }
    }
    // The Rectangle tool's four lines keep their right angles (a rotated rectangle has no horizontal/vertical constraints to say so).
    std::map<juce::String, std::vector<int>> groups;
    for (size_t e = 0; e < m.ents.size(); ++e) if (m.ents[e]->type == "line" && m.ents[e]->groupId.isNotEmpty()) groups[m.ents[e]->groupId].push_back((int) e);
    for (const auto& [group, lines] : groups)
    {
        if (lines.size() != 4) continue;
        // Explicit Perpendicular constraints between the group's lines replace the implicit right angles (and can then be edited or deleted).
        bool explicitRight = false;
        for (const auto& c : m.sketch.constraints)
            if (c.type == "perpendicular" || c.type == "angle")
                for (const int l : lines) if (m.ents[(size_t) l]->id == c.firstEntity) explicitRight = true;
        if (explicitRight) continue;
        for (size_t k = 0; k < 3; ++k)
        {
            const auto& a = m.slots[(size_t) lines[k]]; const auto& b = m.slots[(size_t) lines[k + 1]];
            Equation q; q.kind = kRightAngle; q.n = 8; q.group = group;
            q.v[0] = a.x1; q.v[1] = a.y1; q.v[2] = a.x2; q.v[3] = a.y2; q.v[4] = b.x1; q.v[5] = b.y1; q.v[6] = b.x2; q.v[7] = b.y2;
            out.push_back(q);
        }
    }
    return true;
}

double dot(const std::vector<double>& a, const std::vector<double>& b) { double s = 0.0; for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i]; return s; }

// The span of unit gradient rows seen so far, kept as a Cholesky factor of their Gram matrix.
struct RowSpace
{
    struct Test { double rho = 1.0; std::vector<double> z, coefficients; };
    // b[j] = <row j, a> for a unit vector a. rho is a's distance from the span; coefficients express its projection in the rows.
    Test testGram(const std::vector<double>& b, bool withCoefficients) const
    {
        Test t; const size_t k = L.size();
        t.z.assign(k, 0.0);
        for (size_t i = 0; i < k; ++i) { double s = b[i]; for (size_t u = 0; u < i; ++u) s -= L[i][u] * t.z[u]; t.z[i] = s / L[i][i]; }
        double rho2 = 1.0; for (const double z : t.z) rho2 -= z * z;
        t.rho = std::sqrt(std::max(0.0, rho2));
        if (withCoefficients)
        {
            t.coefficients.assign(k, 0.0);
            for (size_t ii = k; ii-- > 0;) { double s = t.z[ii]; for (size_t u = ii + 1; u < k; ++u) s -= L[u][ii] * t.coefficients[u]; t.coefficients[ii] = s / L[ii][ii]; }
        }
        return t;
    }
    // `a` must be a unit vector.
    Test test(const std::vector<double>& a) const
    {
        std::vector<double> b(rows.size()); for (size_t j = 0; j < rows.size(); ++j) b[j] = dot(rows[j], a);
        return testGram(b, true);
    }
    void addFactor(const Test& t) { auto row = t.z; row.push_back(t.rho); L.push_back(std::move(row)); }
    void add(const std::vector<double>& a, const Test& t) { rows.push_back(a); addFactor(t); }
    size_t size() const { return L.size(); }
    std::vector<std::vector<double>> rows, L;
};

// Solves the symmetric positive-definite system A y = b in place (Cholesky); false when A is not positive definite.
bool choleskySolve(std::vector<std::vector<double>> A, std::vector<double>& b)
{
    const size_t n = b.size();
    for (size_t j = 0; j < n; ++j)
    {
        double d = A[j][j]; for (size_t k = 0; k < j; ++k) d -= A[j][k] * A[j][k];
        if (!(d > 1.0e-300)) return false;
        A[j][j] = std::sqrt(d);
        for (size_t i = j + 1; i < n; ++i) { double s = A[i][j]; for (size_t k = 0; k < j; ++k) s -= A[i][k] * A[j][k]; A[i][j] = s / A[j][j]; }
    }
    for (size_t i = 0; i < n; ++i) { double s = b[i]; for (size_t k = 0; k < i; ++k) s -= A[i][k] * b[k]; b[i] = s / A[i][i]; }
    for (size_t ii = n; ii-- > 0;) { double s = b[ii]; for (size_t k = ii + 1; k < n; ++k) s -= A[k][ii] * b[k]; b[ii] = s / A[ii][ii]; }
    return true;
}

// Rows grouped into clusters that share unknowns (variables that are not pinned).
std::vector<std::vector<int>> clusters(const std::vector<Equation>& eqs, const std::vector<int>& rows, const std::vector<char>& pinned, size_t variableCount)
{
    std::vector<int> parent(variableCount); std::iota(parent.begin(), parent.end(), 0);
    const std::function<int(int)> root = [&](int a) { while (parent[(size_t) a] != a) { parent[(size_t) a] = parent[(size_t) parent[(size_t) a]]; a = parent[(size_t) a]; } return a; };
    for (const int r : rows)
    {
        int first = -1;
        for (int k = 0; k < eqs[(size_t) r].n; ++k)
        {
            const int v = eqs[(size_t) r].v[k]; if (pinned[(size_t) v]) continue;
            if (first < 0) first = v; else parent[(size_t) root(v)] = root(first);
        }
    }
    std::map<int, std::vector<int>> by; std::vector<std::vector<int>> out; std::vector<int> constant;
    for (const int r : rows)
    {
        int anchor = -1; for (int k = 0; k < eqs[(size_t) r].n && anchor < 0; ++k) if (!pinned[(size_t) eqs[(size_t) r].v[k]]) anchor = eqs[(size_t) r].v[k];
        if (anchor < 0) constant.push_back(r); else by[root(anchor)].push_back(r);
    }
    for (auto& [key, list] : by) out.push_back(std::move(list));
    if (!constant.empty()) out.push_back(std::move(constant));   // rows with no unknowns: checked, never solved
    return out;
}

double worstResidual(const std::vector<Equation>& eqs, const std::vector<int>& rows, const std::vector<double>& x)
{
    double worst = 0.0; double g[kMaxVars];
    for (const int r : rows) worst = std::max(worst, std::abs(evaluate(eqs[(size_t) r], x, g)));
    return worst;
}

// Gauss-Newton with minimum-norm steps over the independent rows of one cluster, from the current values. Rows are sparse (an equation touches at
// most twelve unknowns), so the Gram matrix of the gradients is built from shared unknowns only. The independent rows are chosen once and kept while
// they keep working (choosing costs more than a step); a step that does not reduce the residual is retried with increasing damping (Levenberg-
// Marquardt style) and then with the rows chosen afresh before the cluster is declared unsolvable.
bool newton(const std::vector<Equation>& eqs, const std::vector<int>& rows, const std::vector<char>& pinned, const std::vector<double>& mobility, std::vector<double>& x, double& worst)
{
    std::unordered_map<int, int> colOf; std::vector<int> cols;
    for (const int r : rows) for (int k = 0; k < eqs[(size_t) r].n; ++k)
    {
        const int v = eqs[(size_t) r].v[k]; if (pinned[(size_t) v] || colOf.count(v) != 0) continue;
        colOf[v] = (int) cols.size(); cols.push_back(v);
    }
    const size_t m = rows.size(), n = cols.size();
    if (n == 0) { worst = worstResidual(eqs, rows, x); return worst < kTolerance; }
    const auto residuals = [&](const std::vector<double>& xx, std::vector<double>& r)
    {
        double g[kMaxVars]; r.assign(m, 0.0);
        for (size_t i = 0; i < m; ++i) r[i] = evaluate(eqs[(size_t) rows[i]], xx, g);
    };
    using Sparse = std::vector<std::pair<int, double>>;
    std::vector<double> r; std::vector<size_t> chosen; bool haveChosen = false;
    for (int iteration = 0; iteration < 150; ++iteration)
    {
        residuals(x, r);
        worst = 0.0; for (const double v : r) worst = std::max(worst, std::abs(v));
        if (!std::isfinite(worst)) return false;
        if (worst < kTolerance) return true;
        // Sparse gradient rows, their norms, and the Gram matrix of the rows that share unknowns.
        std::vector<Sparse> J(m); std::vector<double> norm(m, 0.0); std::vector<std::vector<std::pair<int, double>>> byColumn(n);
        {
            double g[kMaxVars];
            for (size_t i = 0; i < m; ++i)
            {
                const auto& q = eqs[(size_t) rows[i]]; evaluate(q, x, g);
                for (int k = 0; k < q.n; ++k)
                {
                    const auto found = colOf.find(q.v[k]); if (found == colOf.end()) continue;
                    bool merged = false; for (auto& entry : J[i]) if (entry.first == found->second) { entry.second += g[k]; merged = true; break; }
                    if (!merged) J[i].push_back({ found->second, g[k] });
                }
                for (auto& entry : J[i]) entry.second *= std::sqrt(mobility[(size_t) cols[(size_t) entry.first]]);   // minimum movement weighted by mobility: dx = sqrt(m) dz
                for (const auto& entry : J[i]) { norm[i] += entry.second * entry.second; byColumn[(size_t) entry.first].push_back({ (int) i, entry.second }); }
                norm[i] = std::sqrt(norm[i]);
            }
        }
        std::vector<double> G(m * m, 0.0);
        for (const auto& column : byColumn) for (const auto& p : column) for (const auto& q : column) G[(size_t) p.first * m + (size_t) q.first] += p.second * q.second;
        // The independent rows, in order; dependent rows are left to the final residual check.
        const auto selectRows = [&]
        {
            RowSpace space; chosen.clear();
            for (size_t i = 0; i < m; ++i)
            {
                if (norm[i] < 1.0e-12) continue;
                std::vector<double> b(chosen.size()); for (size_t j = 0; j < chosen.size(); ++j) b[j] = G[i * m + chosen[j]] / (norm[i] * norm[chosen[j]]);
                const auto t = space.testGram(b, false); if (t.rho < kDependent) continue;
                space.addFactor(t); chosen.push_back(i);
            }
            haveChosen = true;
        };
        double merit = 0.0; for (const double v : r) merit += v * v;
        bool accepted = false;
        for (int pass = 0; pass < 2 && !accepted; ++pass)
        {
            if (pass == 1 || !haveChosen) { selectRows(); }
            else if (std::any_of(chosen.begin(), chosen.end(), [&](size_t i) { return norm[i] < 1.0e-12; })) selectRows();   // a chosen row lost its direction
            const size_t k = chosen.size(); if (k == 0) return false;
            std::vector<std::vector<double>> base(k, std::vector<double>(k, 0.0)); double scale = 0.0;
            for (size_t a2 = 0; a2 < k; ++a2) for (size_t b2 = 0; b2 < k; ++b2) base[a2][b2] = G[chosen[a2] * m + chosen[b2]];
            for (size_t a2 = 0; a2 < k; ++a2) scale = std::max(scale, base[a2][a2]);
            for (const double damping : { 1.0e-12, 1.0e-8, 1.0e-5, 1.0e-3, 1.0e-1 })
            {
                auto A = base; for (size_t a2 = 0; a2 < k; ++a2) A[a2][a2] += damping * scale;
                std::vector<double> y(k); for (size_t a2 = 0; a2 < k; ++a2) y[a2] = r[chosen[a2]];
                if (!choleskySolve(A, y)) continue;
                std::vector<double> dx(n, 0.0);
                for (size_t a2 = 0; a2 < k; ++a2) for (const auto& entry : J[chosen[a2]]) dx[(size_t) entry.first] -= entry.second * y[a2];
                double alpha = 1.0; std::vector<double> trial, rt;
                for (int halving = 0; halving < 16 && !accepted; ++halving, alpha *= 0.5)
                {
                    trial = x; for (size_t j = 0; j < n; ++j) trial[(size_t) cols[j]] += alpha * dx[j] * std::sqrt(mobility[(size_t) cols[j]]);
                    residuals(trial, rt); double merit2 = 0.0; for (const double v : rt) merit2 += v * v;
                    if (std::isfinite(merit2) && merit2 < merit) { x = trial; accepted = true; }
                }
                if (accepted) break;
            }
        }
        if (!accepted) return false;
    }
    residuals(x, r); worst = 0.0; for (const double v : r) worst = std::max(worst, std::abs(v));
    return worst < kTolerance;
}

juce::String label(const CadSketchConstraint& c)
{
    if (c.type == "coincident") return "Coincident";
    if (c.type == "horizontal") return "Horizontal";
    if (c.type == "vertical") return "Vertical";
    if (c.type == "fixed") return "Fixed";
    if (c.type == "length" || c.type == "distance") return "Length";
    if (c.type == "hdistance") return "Horizontal distance";
    if (c.type == "vdistance") return "Vertical distance";
    if (c.type == "pdistance") return "Distance";
    if (c.type == "linedistance") return "Distance to line";
    if (c.type == "radius") return "Radius";
    if (c.type == "diameter") return "Diameter";
    if (isGeometric(c.type)) return displayName(c.type);
    return c.type;
}
juce::String number(double v) { auto s = juce::String(v, 4).trimCharactersAtEnd("0").trimCharactersAtEnd("."); return s.isEmpty() ? juce::String("0") : s; }

void annotate(CadSketchSolveReport& report, const CadSketch& sketch)
{
    const auto fill = [&](std::vector<CadSketchDiagnostic>& items)
    {
        for (auto& d : items)
        {
            d.entityIds.clear();
            for (const auto& id : d.constraintIds)
            {
                bool found = false;
                for (const auto& c : sketch.constraints)
                {
                    if (c.id != id) continue;
                    found = true;
                    for (const auto& token : { c.firstEntity, c.secondEntity, c.thirdEntity })
                        if (token.isNotEmpty() && !token.startsWith("axis:")) d.entityIds.addIfNotAlreadyThere(token.upToFirstOccurrenceOf(":", false, false));
                }
                if (!found) { const auto word = id.fromLastOccurrenceOf(" ", false, false); for (const auto& e : sketch.entities) if (e.id == word || id.contains(" " + e.id + " ") || id.endsWith(" " + e.id)) d.entityIds.addIfNotAlreadyThere(e.id); }
            }
        }
    };
    fill(report.redundant); fill(report.conflicts);
}

juce::String listOf(const CadSketch& sketch, const juce::StringArray& ids)
{
    juce::StringArray out;
    for (const auto& id : ids) { bool found = false; for (const auto& c : sketch.constraints) if (c.id == id) { out.add(describe(c)); found = true; } if (!found) out.add(id); }
    return out.joinIntoString("; ");
}
}

bool isGeometricType(const juce::String& type) { return isGeometric(type); }
bool isDimensionType(const juce::String& type)
{
    return type == "length" || type == "distance" || type == "radius" || type == "diameter" || type == "angle" || type == "hdistance" || type == "vdistance" || type == "pdistance" || type == "linedistance";
}

juce::String describe(const CadSketchConstraint& c)
{
    juce::String s = label(c);
    if (c.type == "length" || c.type == "distance" || c.type == "radius" || c.type == "diameter" || c.type == "hdistance" || c.type == "vdistance" || c.type == "pdistance" || c.type == "linedistance")
        s << " " << (c.expression.isNotEmpty() ? c.expression + " = " : juce::String()) << number(c.value) << " mm";
    if (c.type == "angle") s << " " << (c.expression.isNotEmpty() ? c.expression + " = " : juce::String()) << number(c.value) << " deg";
    s << " on " << c.firstEntity.upToFirstOccurrenceOf(":", false, false);
    if (c.secondEntity.isNotEmpty() && (c.type == "coincident" || isGeometric(c.type) || c.type == "hdistance" || c.type == "vdistance" || c.type == "pdistance" || c.type == "linedistance")) s << " and " << c.secondEntity.upToFirstOccurrenceOf(":", false, false);
    if (c.thirdEntity.isNotEmpty()) s << " about " << c.thirdEntity;
    return s + " (" + c.id + ")";
}

}

namespace djehuti::cad
{
juce::String CadSketchSolveReport::summary() const
{
    if (state == "conflicting") return conflicts.empty() ? juce::String("The constraints conflict.") : conflicts.front().message;
    if (state == "redundant") return juce::String((int) redundant.size()) + (redundant.size() == 1 ? " constraint is" : " constraints are") + " redundant. " + redundant.front().message;
    if (state == "fullyConstrained") return "Fully constrained.";
    return juce::String(degreesOfFreedom) + (degreesOfFreedom == 1 ? " degree of freedom remains." : " degrees of freedom remain.");
}

juce::var CadSketchSolveReport::toVar() const
{
    auto* o = new juce::DynamicObject(); juce::var result(o);
    o->setProperty("state", state); o->setProperty("variables", variables); o->setProperty("rank", rank); o->setProperty("degreesOfFreedom", degreesOfFreedom);
    const auto list = [](const std::vector<CadSketchDiagnostic>& items)
    {
        juce::Array<juce::var> out;
        for (const auto& d : items)
        {
            auto* e = new juce::DynamicObject(); juce::Array<juce::var> ids; for (const auto& id : d.constraintIds) ids.add(id);
            juce::Array<juce::var> entityList; for (const auto& id : d.entityIds) entityList.add(id);
            e->setProperty("kind", d.kind); e->setProperty("constraints", ids); e->setProperty("entities", entityList); e->setProperty("message", d.message); out.add(juce::var(e));
        }
        return out;
    };
    o->setProperty("redundant", list(redundant)); o->setProperty("conflicts", list(conflicts)); o->setProperty("summary", summary());
    juce::Array<juce::var> constrained, free;
    for (const auto& id : constrainedEntities) constrained.add(id);
    for (const auto& id : freeEntities) free.add(id);
    o->setProperty("constrainedEntities", constrained); o->setProperty("freeEntities", free);
    return result;
}
}

namespace djehuti::cad::sketchsolver
{
CadSketchSolveReport analyze(const CadSketch& original)
{
    CadSketch copy = original; Model m(copy); CadSketchSolveReport report; juce::String ignored;
    std::vector<Equation> eqs; build(m, eqs, ignored, false);
    report.variables = (int) m.x.size();
    const std::vector<char> none(m.x.size(), 0); std::vector<int> all(eqs.size()); std::iota(all.begin(), all.end(), 0);
    std::set<juce::String> seen;
    std::vector<char> determined(m.x.size(), 0), examined(m.x.size(), 0);
    for (const auto& rows : clusters(eqs, all, none, m.x.size()))
    {
        // Gradient rows (unit length) and residuals at the current configuration, in constraint order.
        std::unordered_map<int, int> colOf; std::vector<int> cols;
        for (const int r : rows) for (int k = 0; k < eqs[(size_t) r].n; ++k) { const int v = eqs[(size_t) r].v[k]; if (colOf.count(v) == 0) { colOf[v] = (int) cols.size(); cols.push_back(v); } }
        const size_t n = cols.size();
        RowSpace space; std::vector<int> independent; std::vector<double> independentResidual;
        for (const int r : rows)
        {
            const auto& q = eqs[(size_t) r]; double g[kMaxVars]; const double residual = evaluate(q, m.x, g);
            std::vector<double> row(n, 0.0); for (int k = 0; k < q.n; ++k) row[(size_t) colOf[q.v[k]]] += g[k];
            const double norm = std::sqrt(dot(row, row)); const double scaled = norm > 1.0e-12 ? residual / norm : residual;
            const auto own = q.constraint >= 0 ? copy.constraints[(size_t) q.constraint].id : groupLabel(q);
            const auto issue = [&](const juce::String& kind, const juce::StringArray& supporters, const juce::String& text)
            {
                if (!seen.insert(kind + "|" + own).second) return;
                CadSketchDiagnostic d; d.kind = kind; d.constraintIds.add(own); for (const auto& s : supporters) if (!d.constraintIds.contains(s)) d.constraintIds.add(s);
                d.message = text; (kind == "redundant" ? report.redundant : report.conflicts).push_back(d);
            };
            const auto name = q.constraint >= 0 ? describe(copy.constraints[(size_t) q.constraint]) : q.kind == kArcEnd ? "The ends of " + groupLabel(q) + " on its circle" : q.kind == kUnit ? "The direction of " + groupLabel(q) : "The right angles of " + groupLabel(q);
            if (norm < 1.0e-12)
            {
                if (std::abs(residual) > 1.0e-6) issue("unsatisfied", {}, name + " cannot be satisfied here (it has no direction to act in).");
                continue;
            }
            for (auto& v : row) v /= norm;
            auto t = space.test(row);
            if (t.rho >= kDependent) { space.add(row, t); independent.push_back(r); independentResidual.push_back(scaled); continue; }
            // Dependent: it follows from earlier rows. If their residuals do not add up to its own, nothing satisfies them all.
            juce::StringArray supporters; double predicted = 0.0;
            for (size_t j = 0; j < t.coefficients.size(); ++j)
            {
                predicted += t.coefficients[j] * independentResidual[j];
                if (std::abs(t.coefficients[j]) > 1.0e-6 && eqs[(size_t) independent[j]].constraint >= 0) supporters.add(copy.constraints[(size_t) eqs[(size_t) independent[j]].constraint].id);
            }
            const bool consistent = std::abs(scaled - predicted) <= 1.0e-6 * (1.0 + std::abs(scaled));
            if (!consistent) issue("conflict", supporters, name + (supporters.isEmpty() ? juce::String(" cannot be satisfied.") : " conflicts with " + listOf(copy, supporters) + ". Remove or change one of them."));
            else if (q.constraint >= 0 && eqs[(size_t) r].kind != kHold) issue("redundant", supporters, name + " adds nothing" + (supporters.isEmpty() ? juce::String(".") : ": " + listOf(copy, supporters) + " already determine it."));
            else if (q.constraint >= 0) issue("redundant", supporters, name + " repeats what the geometry's other constraints already fix.");
        }
        report.rank += (int) space.size();
        // A coordinate is determined when its unit direction lies in the span of the gradient rows; an entity is fully constrained when all of its are.
        if (n <= 600)
            for (const int v : cols)
            {
                std::vector<double> unit(n, 0.0); unit[(size_t) colOf[v]] = 1.0;
                if (space.test(unit).rho < kDependent) determined[(size_t) v] = 1;
                examined[(size_t) v] = 1;
            }
    }
    for (size_t e = 0; e < m.ents.size(); ++e)
    {
        const auto vars = m.varsOf((int) e); bool every = !vars.empty(), seenAll = true;
        for (const int v : vars) { if (!determined[(size_t) v]) every = false; if (!examined[(size_t) v]) seenAll = false; }
        if (every) report.constrainedEntities.add(m.ents[e]->id);
        else if (seenAll || std::none_of(vars.begin(), vars.end(), [&](int v) { return examined[(size_t) v] != 0; })) report.freeEntities.add(m.ents[e]->id);
    }
    annotate(report, original);
    report.degreesOfFreedom = std::max(0, report.variables - report.rank);
    report.state = !report.conflicts.empty() ? "conflicting" : !report.redundant.empty() ? "redundant" : report.degreesOfFreedom == 0 ? "fullyConstrained" : "underConstrained";
    return report;
}

bool solve(CadSketch& sketch, const Options& options, juce::String& error, CadSketchSolveReport* reportOut)
{
    Model m(sketch); std::vector<Equation> eqs;
    if (!build(m, eqs, error, true)) return false;
    const std::vector<double> start = m.x; const size_t nv = start.size();
    for (const double v : start) if (!std::isfinite(v)) { error = "Sketch coordinates must be finite."; return false; }
    const auto satisfied = [&](const std::vector<double>& x) { double g[kMaxVars]; for (const auto& q : eqs) if (q.kind != kHold && std::abs(evaluate(q, x, g)) >= kTolerance) return false; return true; };
    // What the edit in progress changed is what the user asked for. Fixed geometry is never moved by an edit.
    std::vector<char> changed(nv, 0); std::vector<double> origin = start;
    if (options.baseline != nullptr)
    {
        const auto& before = *options.baseline;
        for (size_t e = 0; e < m.ents.size(); ++e)
        {
            const CadSketchEntity* old = nullptr; for (const auto& candidate : before.entities) if (candidate.id == m.ents[e]->id) { old = &candidate; break; }
            if (old == nullptr) continue;
            const auto& s = m.slots[e];
            const auto differs = [&](int var, double was) { if (var >= 0 && std::abs(start[(size_t) var] - was) > 1.0e-12 * std::max(1.0, std::abs(was))) { changed[(size_t) var] = 1; origin[(size_t) var] = was; } };
            differs(s.x1, old->x1); differs(s.y1, old->y1); differs(s.x2, old->x2); differs(s.y2, old->y2); differs(s.cx1, old->cx1); differs(s.cy1, old->cy1);
            differs(s.cx2, old->cx2); differs(s.cy2, old->cy2); differs(s.r, old->radius); differs(s.ry, old->radiusY); differs(s.ang, old->angle);
            for (size_t k = 0; k < s.fit.size() && k < old->fit.size(); ++k) differs(s.fit[k], old->fit[k]);
        }
        for (const auto& q : eqs)
        {
            if (q.kind != kHold || changed[(size_t) q.v[0]] == 0) continue;
            const auto& id = sketch.constraints[(size_t) q.constraint].id;
            const bool existed = std::any_of(before.constraints.begin(), before.constraints.end(), [&](const CadSketchConstraint& c) { return c.id == id && c.type == "fixed"; });
            if (!existed) continue;
            error = sketch.constraints[(size_t) q.constraint].firstEntity.upToFirstOccurrenceOf(":", false, false) + " is Fixed and cannot be moved or reshaped. Remove its Fixed constraint first (" + id + ").";
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "conflict"; d.constraintIds.add(id); d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; annotate(*reportOut, sketch); }
            return false;
        }
    }
    const bool moved = !satisfied(start);

    if (moved)
    {
        // Held coordinates. Hard: Fixed geometry and whatever the edit itself moved. Soft: the anchor of a new or changed constraint.
        std::vector<char> hard = changed, soft(nv, 0), holds(nv, 0);
        for (const auto& q : eqs) if (q.kind == kHold) { hard[(size_t) q.v[0]] = 1; holds[(size_t) q.v[0]] = 1; }
        if (options.baseline != nullptr)
        {
            const auto& before = *options.baseline; std::vector<std::pair<int, int>> dimensionAnchors;
            // A new or changed relation keeps its reference geometry where it is and moves the rest: the first piece for most relations, the line or curve
            // for midpoint and point-on (the point moves), the axis and first point for symmetric.
            const auto pinAll = [&](const juce::String& token) { const int e = m.find(token); if (e >= 0) for (const int var : m.varsOf(e)) soft[(size_t) var] = 1; };
            const auto pinReference = [&](const CadSketchConstraint& c)
            {
                if (c.type == "linedistance") { pinAll(c.secondEntity); return true; }   // the line is the reference; the dimensioned point follows
                if (!isGeometric(c.type) || (c.type == "angle" && c.secondEntity.isEmpty())) return false;
                if (c.type == "midpoint" || c.type == "pointOn") pinAll(c.secondEntity);
                else if (c.type == "symmetric") { pinAll(c.firstEntity); pinAll(c.thirdEntity); }
                else pinAll(c.firstEntity);
                return true;
            };
            for (const auto& c : sketch.constraints)
            {
                const CadSketchConstraint* old = nullptr; for (const auto& candidate : before.constraints) if (candidate.id == c.id) { old = &candidate; break; }
                if (old != nullptr && old->type == c.type && old->firstEntity == c.firstEntity && old->secondEntity == c.secondEntity && old->thirdEntity == c.thirdEntity && std::abs(old->value - c.value) < 1.0e-12) continue;
                int xv = 0, yv = 0;
                if (pinReference(c)) continue;
                if (c.type != "fixed" && m.point(c.firstEntity, xv, yv)) { soft[(size_t) xv] = 1; soft[(size_t) yv] = 1; }
                if ((c.type == "length" || c.type == "distance" || c.type == "radius" || c.type == "diameter" || c.type == "hdistance" || c.type == "vdistance" || c.type == "pdistance") && m.point(c.firstEntity, xv, yv)) dimensionAnchors.push_back({ xv, yv });
            }
            // A dimension that was just set or changed decides the geometry connected to it: only its anchor point stays where the edit put it, however many
            // coordinates the same edit moved (an edit that translates a whole rectangle and widens it, for one).
            if (!dimensionAnchors.empty())
            {
                std::set<int> anchors; for (const auto& a : dimensionAnchors) { anchors.insert(a.first); anchors.insert(a.second); }
                std::vector<int> every; for (size_t i = 0; i < eqs.size(); ++i) if (!eqs[i].fixedHold()) every.push_back((int) i);
                for (const auto& cluster : clusters(eqs, every, std::vector<char>(nv, 0), nv))
                {
                    std::set<int> inCluster; for (const int r : cluster) for (int k = 0; k < eqs[(size_t) r].n; ++k) inCluster.insert(eqs[(size_t) r].v[k]);
                    bool touched = false; for (const int a : anchors) if (inCluster.count(a) != 0) touched = true;
                    if (touched) for (const int var : inCluster) if (anchors.count(var) == 0 && !holds[(size_t) var]) hard[(size_t) var] = 0;
                }
            }
        }
        std::vector<int> rows; for (size_t i = 0; i < eqs.size(); ++i) if (!eqs[i].fixedHold()) rows.push_back((int) i);
        // Where there is freedom the solver prefers to keep sizes (radii) and the reference geometry of relations (the first piece; the line or curve of
        // midpoint / point-on; the axis of symmetric) and to move the dependent geometry. It tries, in order: those held exactly; only sizes held; then
        // everything free but with sizes and references stiffer (a weighted minimum movement); then plain minimum movement.
        std::vector<char> references(nv, 0), sizes(nv, 0);
        std::vector<double> stiff(nv, 1.0);
        for (size_t e = 0; e < m.ents.size(); ++e) { const auto& sl = m.slots[e]; for (const int v : { sl.r, sl.ry }) if (v >= 0) { sizes[(size_t) v] = 1; stiff[(size_t) v] = 0.05; } }
        for (const auto& c : sketch.constraints)
        {
            if (!isGeometric(c.type)) continue;
            const auto stiffen = [&](const juce::String& token) { const int e = m.find(token); if (e >= 0) for (const int var : m.varsOf(e)) { references[(size_t) var] = 1; stiff[(size_t) var] = std::min(stiff[(size_t) var], 0.01); } };
            if (c.type == "midpoint" || c.type == "pointOn") stiffen(c.secondEntity);
            else if (c.type == "symmetric") stiffen(c.thirdEntity);
            else if (!(c.type == "angle" && c.secondEntity.isEmpty())) stiffen(c.firstEntity);
        }
        for (const auto& q : eqs) if (q.kind == kRadius) sizes[(size_t) q.v[0]] = 0;   // a dimensioned radius is solved for, not held
        const bool anyGeometric = std::any_of(sketch.constraints.begin(), sketch.constraints.end(), [](const CadSketchConstraint& c) { return isGeometric(c.type); });
        const std::vector<double> plain(nv, 1.0);
        struct Attempt { bool soft, references, sizes, weighted; };
        const std::vector<Attempt> attempts = anyGeometric
            ? std::vector<Attempt> { { true, true, true, false }, { true, false, true, false }, { true, false, false, true }, { false, false, false, true }, { false, false, false, false } }
            : std::vector<Attempt> { { true, false, false, false }, { false, false, false, false } };
        std::vector<double> x; std::vector<int> failed; bool solved = false;
        // Runs the attempts above from `from`, with the coordinates the edit moved held where `target` puts them.
        const auto attemptsFrom = [&](const std::vector<double>& from, std::vector<double>& result, std::vector<int>& failedRows)
        {
            bool done = false; std::vector<char> previousPins; bool previousWeighted = false, first = true;
            for (const auto& attempt : attempts)
            {
                if (done) break;
                std::vector<char> pinned = hard;
                for (size_t i = 0; i < nv; ++i) if ((attempt.soft && soft[i]) || (attempt.references && references[i]) || (attempt.sizes && sizes[i])) pinned[i] = 1;
                if (!first && pinned == previousPins && attempt.weighted == previousWeighted) continue;   // nothing new to try
                first = false; previousPins = pinned; previousWeighted = attempt.weighted;
                const auto& weights = attempt.weighted ? stiff : plain;
                result = from; failedRows.clear(); done = true;
                for (const auto& cluster : clusters(eqs, rows, pinned, nv))
                {
                    double worst = 0.0;
                    if (!newton(eqs, cluster, pinned, weights, result, worst)) { done = false; failedRows.insert(failedRows.end(), cluster.begin(), cluster.end()); }
                }
            }
            return done;
        };
        // A large edit (a vertex dragged a long way, released once) is followed in steps from where the geometry was, so the solution stays on the branch the
        // sketch was on (a slot does not flip into crossing tangents) instead of jumping to whichever solution is nearest the final position.
        double displacement = 0.0, lowest = 1.0e300, highest = -1.0e300;
        for (size_t i = 0; i < nv; ++i) if (changed[i]) displacement = std::max(displacement, std::abs(start[i] - origin[i]));
        for (size_t e = 0; e < m.ents.size(); ++e) for (const int v : { m.slots[e].x1, m.slots[e].y1, m.slots[e].x2, m.slots[e].y2 }) if (v >= 0) { lowest = std::min(lowest, start[(size_t) v]); highest = std::max(highest, start[(size_t) v]); }
        const double step = std::max(0.05 * std::max(highest - lowest, 1.0), 1.0e-3);
        const int steps = displacement > 0.0 && anyGeometric ? std::min(40, std::max(1, (int) std::ceil(displacement / step))) : 1;
        if (steps > 1)
        {
            std::vector<double> current = origin; solved = true;
            for (int k = 1; k <= steps && solved; ++k)
            {
                for (size_t i = 0; i < nv; ++i) if (changed[i]) current[i] = k == steps ? start[i] : origin[i] + (start[i] - origin[i]) * (double) k / (double) steps;
                std::vector<double> next; solved = attemptsFrom(current, next, failed);
                if (solved) current = next;
            }
            if (solved) x = current;
        }
        if (!solved) solved = attemptsFrom(start, x, failed);
        if (!solved)
        {
            const auto report = analyze(sketch);
            if (reportOut != nullptr) *reportOut = report;
            if (!report.conflicts.empty()) { error = "Conflicting constraints: " + report.conflicts.front().message; return false; }
            juce::StringArray ids; for (const int r : failed) if (eqs[(size_t) r].constraint >= 0) { const auto& id = sketch.constraints[(size_t) eqs[(size_t) r].constraint].id; if (!ids.contains(id)) ids.add(id); }
            error = "The constraints cannot all be satisfied together" + (ids.isEmpty() ? juce::String(".") : ": " + listOf(sketch, ids) + ".");
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "unsatisfied"; d.constraintIds = ids; d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; annotate(*reportOut, sketch); }
            return false;
        }
        // A configuration that collapses a line to a point is a conflict, not a solution.
        for (size_t e = 0; e < m.ents.size(); ++e)
        {
            if (m.ents[e]->type != "line") continue;
            const auto& s = m.slots[e];
            if (std::hypot(x[(size_t) s.x2] - x[(size_t) s.x1], x[(size_t) s.y2] - x[(size_t) s.y1]) >= kCollapsed) continue;
            if (std::hypot(start[(size_t) s.x2] - start[(size_t) s.x1], start[(size_t) s.y2] - start[(size_t) s.y1]) < kCollapsed) continue;   // already degenerate: not caused by the constraints
            juce::StringArray ids; for (const auto& c : sketch.constraints) if (c.firstEntity.upToFirstOccurrenceOf(":", false, false) == m.ents[e]->id || c.secondEntity.upToFirstOccurrenceOf(":", false, false) == m.ents[e]->id) ids.add(c.id);
            error = "The constraints collapse " + m.ents[e]->id + " to zero length" + (ids.isEmpty() ? juce::String(".") : ": " + listOf(sketch, ids) + ".");
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "degenerate"; d.constraintIds = ids; d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; annotate(*reportOut, sketch); }
            return false;
        }
        for (size_t e = 0; e < m.ents.size(); ++e)
        {
            const auto& type = m.ents[e]->type; if (type != "circle" && type != "arc") continue;
            const int rv = m.slots[e].r; if (x[(size_t) rv] >= 1.0e-6 || start[(size_t) rv] < 1.0e-6) continue;
            juce::StringArray ids; for (const auto& c : sketch.constraints) if (c.firstEntity.upToFirstOccurrenceOf(":", false, false) == m.ents[e]->id || c.secondEntity.upToFirstOccurrenceOf(":", false, false) == m.ents[e]->id || c.thirdEntity == m.ents[e]->id) ids.add(c.id);
            error = "The constraints collapse " + m.ents[e]->id + " to zero radius" + (ids.isEmpty() ? juce::String(".") : ": " + listOf(sketch, ids) + ".");
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "degenerate"; d.constraintIds = ids; d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; annotate(*reportOut, sketch); }
            return false;
        }
        for (size_t i = 0; i < nv; ++i) if (!std::isfinite(x[i])) { error = "The solution is not finite; the sketch was left unchanged."; return false; }
        for (size_t i = 0; i < nv; ++i) *m.ptr[i] = x[i];
    }
    if (reportOut != nullptr) *reportOut = analyze(sketch);
    return true;
}
}
