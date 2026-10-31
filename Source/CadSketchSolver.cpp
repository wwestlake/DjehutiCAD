#include "CadSketchSolver.h"

#include <algorithm>
#include <cmath>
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
            if (e.type == "spline") for (auto& v : e.fit) sl.fit.push_back(add(v));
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
    CadSketch& sketch;
    std::vector<double*> ptr; std::vector<double> x;
    std::vector<CadSketchEntity*> ents; std::vector<Slots> slots; std::map<juce::String, int> byId;
};

enum Kind { kHorizontal, kVertical, kLength, kRadius, kCoincidentAxis, kHold, kRightAngle, kArcEnd };

struct Equation
{
    int constraint = -1;      // index into sketch.constraints; -1 for the implicit right angles of a rectangle group
    Kind kind = kHorizontal;
    int v[8] {}; int n = 0;
    double value = 0.0;
    juce::String group;       // rectangle group (kRightAngle) or arc id (kArcEnd)
    bool fixedHold() const { return kind == kHold; }
};

// Residual of one equation, and its gradient in the order of its variables.
double evaluate(const Equation& q, const std::vector<double>& x, double* g)
{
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

juce::String groupLabel(const Equation& q) { return q.kind == kArcEnd ? "arc " + q.group : "rectangle " + q.group; }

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
    // The Rectangle tool's four lines keep their right angles (a rotated rectangle has no horizontal/vertical constraints to say so).
    std::map<juce::String, std::vector<int>> groups;
    for (size_t e = 0; e < m.ents.size(); ++e) if (m.ents[e]->type == "line" && m.ents[e]->groupId.isNotEmpty()) groups[m.ents[e]->groupId].push_back((int) e);
    for (const auto& [group, lines] : groups)
    {
        if (lines.size() != 4) continue;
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
    double worst = 0.0; double g[8];
    for (const int r : rows) worst = std::max(worst, std::abs(evaluate(eqs[(size_t) r], x, g)));
    return worst;
}

// Gauss-Newton with minimum-norm steps over the independent rows of one cluster, from the current values. Rows are sparse (an equation touches at
// most eight unknowns), so the Gram matrix of the gradients is built from shared unknowns only.
bool newton(const std::vector<Equation>& eqs, const std::vector<int>& rows, const std::vector<char>& pinned, std::vector<double>& x, double& worst)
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
        double g[8]; r.assign(m, 0.0);
        for (size_t i = 0; i < m; ++i) r[i] = evaluate(eqs[(size_t) rows[i]], xx, g);
    };
    using Sparse = std::vector<std::pair<int, double>>;
    std::vector<double> r;
    for (int iteration = 0; iteration < 100; ++iteration)
    {
        residuals(x, r);
        worst = 0.0; for (const double v : r) worst = std::max(worst, std::abs(v));
        if (worst < kTolerance) return true;
        // Sparse gradient rows, their norms, and the Gram matrix of the rows that share unknowns.
        std::vector<Sparse> J(m); std::vector<double> norm(m, 0.0); std::vector<std::vector<std::pair<int, double>>> byColumn(n);
        {
            double g[8];
            for (size_t i = 0; i < m; ++i)
            {
                const auto& q = eqs[(size_t) rows[i]]; evaluate(q, x, g);
                for (int k = 0; k < q.n; ++k)
                {
                    const auto found = colOf.find(q.v[k]); if (found == colOf.end()) continue;
                    bool merged = false; for (auto& entry : J[i]) if (entry.first == found->second) { entry.second += g[k]; merged = true; break; }
                    if (!merged) J[i].push_back({ found->second, g[k] });
                }
                for (const auto& entry : J[i]) { norm[i] += entry.second * entry.second; byColumn[(size_t) entry.first].push_back({ (int) i, entry.second }); }
                norm[i] = std::sqrt(norm[i]);
            }
        }
        std::vector<double> G(m * m, 0.0);
        for (const auto& column : byColumn) for (const auto& p : column) for (const auto& q : column) G[(size_t) p.first * m + (size_t) q.first] += p.second * q.second;
        // The independent rows, in order; dependent rows are left to the final residual check.
        RowSpace space; std::vector<size_t> chosen;
        for (size_t i = 0; i < m; ++i)
        {
            if (norm[i] < 1.0e-12) continue;
            std::vector<double> b(chosen.size()); for (size_t j = 0; j < chosen.size(); ++j) b[j] = G[i * m + chosen[j]] / (norm[i] * norm[chosen[j]]);
            const auto t = space.testGram(b, false); if (t.rho < kDependent) continue;
            space.addFactor(t); chosen.push_back(i);
        }
        const size_t k = chosen.size(); if (k == 0) return false;
        std::vector<std::vector<double>> A(k, std::vector<double>(k, 0.0)); double scale = 0.0;
        for (size_t a2 = 0; a2 < k; ++a2) for (size_t b2 = 0; b2 < k; ++b2) A[a2][b2] = G[chosen[a2] * m + chosen[b2]];
        for (size_t a2 = 0; a2 < k; ++a2) scale = std::max(scale, A[a2][a2]);
        for (size_t a2 = 0; a2 < k; ++a2) A[a2][a2] += 1.0e-12 * scale;
        std::vector<double> y(k); for (size_t a2 = 0; a2 < k; ++a2) y[a2] = r[chosen[a2]];
        if (!choleskySolve(A, y)) return false;
        std::vector<double> dx(n, 0.0);
        for (size_t a2 = 0; a2 < k; ++a2) for (const auto& entry : J[chosen[a2]]) dx[(size_t) entry.first] -= entry.second * y[a2];
        double merit = 0.0; for (const double v : r) merit += v * v;
        bool accepted = false; double alpha = 1.0; std::vector<double> trial, rt;
        for (int halving = 0; halving < 20 && !accepted; ++halving, alpha *= 0.5)
        {
            trial = x; for (size_t j = 0; j < n; ++j) trial[(size_t) cols[j]] += alpha * dx[j];
            residuals(trial, rt); double merit2 = 0.0; for (const double v : rt) merit2 += v * v;
            if (merit2 < merit) { x = trial; accepted = true; }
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
    if (c.type == "radius") return "Radius";
    if (c.type == "diameter") return "Diameter";
    return c.type;
}
juce::String number(double v) { auto s = juce::String(v, 4).trimCharactersAtEnd("0").trimCharactersAtEnd("."); return s.isEmpty() ? juce::String("0") : s; }

juce::String listOf(const CadSketch& sketch, const juce::StringArray& ids)
{
    juce::StringArray out;
    for (const auto& id : ids) { bool found = false; for (const auto& c : sketch.constraints) if (c.id == id) { out.add(describe(c)); found = true; } if (!found) out.add(id); }
    return out.joinIntoString("; ");
}
}

juce::String describe(const CadSketchConstraint& c)
{
    juce::String s = label(c);
    if (c.type == "length" || c.type == "distance" || c.type == "radius" || c.type == "diameter") s << " " << number(c.value) << " mm";
    s << " on " << c.firstEntity.upToFirstOccurrenceOf(":", false, false);
    if (c.secondEntity.isNotEmpty() && c.type == "coincident") s << " and " << c.secondEntity.upToFirstOccurrenceOf(":", false, false);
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
            e->setProperty("kind", d.kind); e->setProperty("constraints", ids); e->setProperty("message", d.message); out.add(juce::var(e));
        }
        return out;
    };
    o->setProperty("redundant", list(redundant)); o->setProperty("conflicts", list(conflicts)); o->setProperty("summary", summary());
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
    for (const auto& rows : clusters(eqs, all, none, m.x.size()))
    {
        // Gradient rows (unit length) and residuals at the current configuration, in constraint order.
        std::unordered_map<int, int> colOf; std::vector<int> cols;
        for (const int r : rows) for (int k = 0; k < eqs[(size_t) r].n; ++k) { const int v = eqs[(size_t) r].v[k]; if (colOf.count(v) == 0) { colOf[v] = (int) cols.size(); cols.push_back(v); } }
        const size_t n = cols.size();
        RowSpace space; std::vector<int> independent; std::vector<double> independentResidual;
        for (const int r : rows)
        {
            const auto& q = eqs[(size_t) r]; double g[8]; const double residual = evaluate(q, m.x, g);
            std::vector<double> row(n, 0.0); for (int k = 0; k < q.n; ++k) row[(size_t) colOf[q.v[k]]] += g[k];
            const double norm = std::sqrt(dot(row, row)); const double scaled = norm > 1.0e-12 ? residual / norm : residual;
            const auto own = q.constraint >= 0 ? copy.constraints[(size_t) q.constraint].id : groupLabel(q);
            const auto issue = [&](const juce::String& kind, const juce::StringArray& supporters, const juce::String& text)
            {
                if (!seen.insert(kind + "|" + own).second) return;
                CadSketchDiagnostic d; d.kind = kind; d.constraintIds.add(own); for (const auto& s : supporters) if (!d.constraintIds.contains(s)) d.constraintIds.add(s);
                d.message = text; (kind == "redundant" ? report.redundant : report.conflicts).push_back(d);
            };
            const auto name = q.constraint >= 0 ? describe(copy.constraints[(size_t) q.constraint]) : q.kind == kArcEnd ? "The ends of " + groupLabel(q) + " on its circle" : "The right angles of " + groupLabel(q);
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
    }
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
    const auto satisfied = [&](const std::vector<double>& x) { double g[8]; for (const auto& q : eqs) if (q.kind != kHold && std::abs(evaluate(q, x, g)) >= kTolerance) return false; return true; };
    // What the edit in progress changed is what the user asked for. Fixed geometry is never moved by an edit.
    std::vector<char> changed(nv, 0);
    if (options.baseline != nullptr)
    {
        const auto& before = *options.baseline;
        for (size_t e = 0; e < m.ents.size(); ++e)
        {
            const CadSketchEntity* old = nullptr; for (const auto& candidate : before.entities) if (candidate.id == m.ents[e]->id) { old = &candidate; break; }
            if (old == nullptr) continue;
            const auto& s = m.slots[e];
            const auto differs = [&](int var, double was) { if (var >= 0 && std::abs(start[(size_t) var] - was) > 1.0e-12 * std::max(1.0, std::abs(was))) changed[(size_t) var] = 1; };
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
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "conflict"; d.constraintIds.add(id); d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; }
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
            for (const auto& c : sketch.constraints)
            {
                const CadSketchConstraint* old = nullptr; for (const auto& candidate : before.constraints) if (candidate.id == c.id) { old = &candidate; break; }
                if (old != nullptr && old->type == c.type && old->firstEntity == c.firstEntity && old->secondEntity == c.secondEntity && std::abs(old->value - c.value) < 1.0e-12) continue;
                int xv = 0, yv = 0;
                if (c.type != "fixed" && m.point(c.firstEntity, xv, yv)) { soft[(size_t) xv] = 1; soft[(size_t) yv] = 1; }
                if ((c.type == "length" || c.type == "distance" || c.type == "radius" || c.type == "diameter") && m.point(c.firstEntity, xv, yv)) dimensionAnchors.push_back({ xv, yv });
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
        std::vector<double> x; std::vector<int> failed; bool solved = false;
        for (int attempt = 0; attempt < 2 && !solved; ++attempt)
        {
            std::vector<char> pinned = hard; if (attempt == 0) for (size_t i = 0; i < nv; ++i) if (soft[i]) pinned[i] = 1;
            if (attempt == 1 && std::none_of(soft.begin(), soft.end(), [](char c) { return c != 0; })) break;   // identical to the first attempt
            x = start; failed.clear(); solved = true;
            for (const auto& cluster : clusters(eqs, rows, pinned, nv))
            {
                double worst = 0.0;
                if (!newton(eqs, cluster, pinned, x, worst)) { solved = false; failed.insert(failed.end(), cluster.begin(), cluster.end()); }
            }
        }
        if (!solved)
        {
            const auto report = analyze(sketch);
            if (reportOut != nullptr) *reportOut = report;
            if (!report.conflicts.empty()) { error = "Conflicting constraints: " + report.conflicts.front().message; return false; }
            juce::StringArray ids; for (const int r : failed) if (eqs[(size_t) r].constraint >= 0) { const auto& id = sketch.constraints[(size_t) eqs[(size_t) r].constraint].id; if (!ids.contains(id)) ids.add(id); }
            error = "The constraints cannot all be satisfied together" + (ids.isEmpty() ? juce::String(".") : ": " + listOf(sketch, ids) + ".");
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "unsatisfied"; d.constraintIds = ids; d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; }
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
            if (reportOut != nullptr) { CadSketchDiagnostic d; d.kind = "degenerate"; d.constraintIds = ids; d.message = error; reportOut->conflicts.push_back(d); reportOut->state = "conflicting"; }
            return false;
        }
        for (size_t i = 0; i < nv; ++i) *m.ptr[i] = x[i];
    }
    if (reportOut != nullptr) *reportOut = analyze(sketch);
    return true;
}
}
