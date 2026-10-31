// Advanced Sketching Order 2: the sketch geometry added to the main modeling sketcher (point, arc, polygon, slot, fit-point
// spline, construction flag). Every function is one undoable CadDocument::mutate command that ends in the Order 1 solver.
#include "CadDocument.h"
#include "CadSketchGeometry.h"

namespace djehuti::cad
{
namespace
{
constexpr double kMinimumRadius = 1.0e-6;
constexpr double kMinimumSpan = 1.0e-6;

bool finite(std::initializer_list<double> values) { for (const auto v : values) if (!std::isfinite(v)) return false; return true; }

void connect(CadSketch& sketch, const std::function<juce::String()>& makeId, const juce::String& endpoint, const juce::String& target)
{
    if (target.isEmpty()) return;
    CadSketchConstraint c; c.id = makeId(); c.type = "coincident"; c.firstEntity = endpoint; c.secondEntity = target;
    sketch.constraints.push_back(c);
}
}

bool CadDocument::addSketchPoint(const juce::String& sketchId, double x, double y, juce::String& entityId, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!finite({ x, y })) { e = "A sketch point must have finite coordinates."; return false; }
        CadSketchEntity entity; entity.id = newId("point", nextNumber++); entity.type = "point"; entity.x1 = x; entity.y1 = y; entity.construction = true;
        sketch->entities.push_back(entity); entityId = entity.id; registerSketchSymmetry(*sketch, { entity.id });
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::addSketchArc(const juce::String& sketchId, double cx, double cy, double startX, double startY, double endX, double endY, juce::String& entityId, juce::String& error, const juce::String& firstConnection, const juce::String& secondConnection)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!finite({ cx, cy, startX, startY, endX, endY })) { e = "Arc coordinates must be finite."; return false; }
        const double radius = std::hypot(startX - cx, startY - cy), endDistance = std::hypot(endX - cx, endY - cy);
        if (radius < kMinimumRadius) { e = "An arc's start point must be away from its centre (radius at least 0.000001 mm)."; return false; }
        if (endDistance < kMinimumRadius) { e = "An arc's end point must be away from its centre; it only gives the direction of the end."; return false; }
        CadSketchEntity entity; entity.id = newId("arc", nextNumber++); entity.type = "arc";
        entity.x1 = startX; entity.y1 = startY; entity.cx1 = cx; entity.cy1 = cy; entity.radius = radius;
        entity.x2 = cx + (endX - cx) * radius / endDistance; entity.y2 = cy + (endY - cy) * radius / endDistance;   // the end is placed on the circle through the start
        if (std::hypot(entity.x2 - entity.x1, entity.y2 - entity.y1) < kMinimumSpan) { e = "An arc's start and end coincide; use a circle for a full turn."; return false; }
        sketch->entities.push_back(entity); entityId = entity.id; registerSketchSymmetry(*sketch, { entity.id });
        const auto makeId = [&] { return newId("constraint", nextNumber++); };
        connect(*sketch, makeId, entity.id + ":p1", firstConnection); connect(*sketch, makeId, entity.id + ":p2", secondConnection);
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::addSketchArcThrough(const juce::String& sketchId, double x1, double y1, double xm, double ym, double x2, double y2, juce::String& entityId, juce::String& error, const juce::String& firstConnection, const juce::String& secondConnection)
{
    if (!finite({ x1, y1, xm, ym, x2, y2 })) { error = "Arc coordinates must be finite."; return false; }
    double cx = 0, cy = 0;
    if (!sketchgeom::circleThrough(x1, y1, xm, ym, x2, y2, cx, cy)) { error = "The three points of an arc must not be on one line."; return false; }
    const auto norm = [](double a) { while (a < 0.0) a += 2.0 * sketchgeom::kPi; while (a >= 2.0 * sketchgeom::kPi) a -= 2.0 * sketchgeom::kPi; return a; };
    const double a1 = std::atan2(y1 - cy, x1 - cx), am = std::atan2(ym - cy, xm - cx), a3 = std::atan2(y2 - cy, x2 - cx);
    const bool forward = norm(am - a1) < norm(a3 - a1);   // the middle point lies on the counter-clockwise arc from the first to the last point
    return forward ? addSketchArc(sketchId, cx, cy, x1, y1, x2, y2, entityId, error, firstConnection, secondConnection)
                   : addSketchArc(sketchId, cx, cy, x2, y2, x1, y1, entityId, error, secondConnection, firstConnection);
}

bool CadDocument::addSketchPolygon(const juce::String& sketchId, double cx, double cy, int sides, double circumradius, double rotationDegrees, juce::String& groupId, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!finite({ cx, cy, circumradius, rotationDegrees })) { e = "Polygon values must be finite."; return false; }
        if (sides < 3 || sides > 128) { e = "A polygon needs between 3 and 128 sides."; return false; }
        if (circumradius < kMinimumRadius * 1000.0) { e = "A polygon's circumradius must be at least 0.001 mm."; return false; }
        const auto group = newId("poly", nextNumber++);
        const double start = rotationDegrees * sketchgeom::kPi / 180.0;
        std::vector<juce::String> ids;
        for (int k = 0; k < sides; ++k)
        {
            const double a0 = start + 2.0 * sketchgeom::kPi * k / sides, a1 = start + 2.0 * sketchgeom::kPi * (k + 1) / sides;
            CadSketchEntity line; line.id = newId("line", nextNumber++); line.type = "line"; line.groupId = group;
            line.x1 = cx + circumradius * std::cos(a0); line.y1 = cy + circumradius * std::sin(a0);
            line.x2 = cx + circumradius * std::cos(a1); line.y2 = cy + circumradius * std::sin(a1);
            sketch->entities.push_back(line); ids.push_back(line.id);
        }
        for (int k = 0; k < sides; ++k)
        {
            CadSketchConstraint c; c.id = newId("constraint", nextNumber++); c.type = "coincident";
            c.firstEntity = ids[(size_t) k] + ":p2"; c.secondEntity = ids[(size_t) ((k + 1) % sides)] + ":p1"; sketch->constraints.push_back(c);
        }
        // The corners lie on one circle (a construction circle the polygon is sized by) and all sides are equal: regular, with four degrees of freedom.
        CadSketchEntity circle; circle.id = newId("circle", nextNumber++); circle.type = "circle"; circle.groupId = group; circle.construction = true;
        circle.x1 = cx; circle.y1 = cy; circle.radius = circumradius; sketch->entities.push_back(circle);
        for (int k = 0; k < sides; ++k)
        {
            CadSketchConstraint c; c.id = newId("constraint", nextNumber++); c.type = "pointOn"; c.firstEntity = ids[(size_t) k] + ":p1"; c.secondEntity = circle.id; sketch->constraints.push_back(c);
            if (k + 1 < sides) { CadSketchConstraint s2; s2.id = newId("constraint", nextNumber++); s2.type = "equalLength"; s2.firstEntity = ids[(size_t) k]; s2.secondEntity = ids[(size_t) (k + 1)]; sketch->constraints.push_back(s2); }
        }
        groupId = group; registerSketchSymmetry(*sketch, juce::StringArray(ids.data(), (int) ids.size()));
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::addSketchSlot(const juce::String& sketchId, double x1, double y1, double x2, double y2, double width, juce::String& groupId, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!finite({ x1, y1, x2, y2, width })) { e = "Slot values must be finite."; return false; }
        const double length = std::hypot(x2 - x1, y2 - y1);
        if (length < 1.0e-4) { e = "A slot's end centres must be at least 0.0001 mm apart."; return false; }
        if (width < 1.0e-3) { e = "A slot's width must be at least 0.001 mm."; return false; }
        const double r = width / 2.0, dx = (x2 - x1) / length, dy = (y2 - y1) / length, nx = -dy, ny = dx;
        const auto group = newId("slot", nextNumber++);
        const auto line = [&](double ax, double ay, double bx, double by)
        { CadSketchEntity l; l.id = newId("line", nextNumber++); l.type = "line"; l.groupId = group; l.x1 = ax; l.y1 = ay; l.x2 = bx; l.y2 = by; sketch->entities.push_back(l); return l.id; };
        const auto arc = [&](double cx, double cy, double ax, double ay, double bx, double by)
        { CadSketchEntity a; a.id = newId("arc", nextNumber++); a.type = "arc"; a.groupId = group; a.cx1 = cx; a.cy1 = cy; a.radius = r; a.x1 = ax; a.y1 = ay; a.x2 = bx; a.y2 = by; sketch->entities.push_back(a); return a.id; };
        // Counter-clockwise: the near side, the far end cap, the far side back, the near end cap.
        const auto bottom = line(x1 - nx * r, y1 - ny * r, x2 - nx * r, y2 - ny * r);
        const auto farCap = arc(x2, y2, x2 - nx * r, y2 - ny * r, x2 + nx * r, y2 + ny * r);
        const auto top = line(x2 + nx * r, y2 + ny * r, x1 + nx * r, y1 + ny * r);
        const auto nearCap = arc(x1, y1, x1 + nx * r, y1 + ny * r, x1 - nx * r, y1 - ny * r);
        const auto join = [&](const juce::String& a, const juce::String& b)
        { CadSketchConstraint c; c.id = newId("constraint", nextNumber++); c.type = "coincident"; c.firstEntity = a; c.secondEntity = b; sketch->constraints.push_back(c); };
        join(bottom + ":p2", farCap + ":p1"); join(farCap + ":p2", top + ":p1"); join(top + ":p2", nearCap + ":p1"); join(nearCap + ":p2", bottom + ":p1");
        // Straight sides tangent to both end arcs, and equal end radii: the slot stays a slot (five degrees of freedom: centre line and width).
        const auto relate = [&](const char* type, const juce::String& a, const juce::String& b)
        { CadSketchConstraint c; c.id = newId("constraint", nextNumber++); c.type = type; c.firstEntity = a; c.secondEntity = b; sketch->constraints.push_back(c); };
        relate("tangent", bottom, farCap); relate("tangent", top, farCap); relate("tangent", top, nearCap); relate("tangent", bottom, nearCap); relate("equalRadius", farCap, nearCap);
        groupId = group; registerSketchSymmetry(*sketch, { bottom, farCap, top, nearCap });
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::addSketchSpline(const juce::String& sketchId, const std::vector<std::pair<double, double>>& points, juce::String& entityId, juce::String& error, const juce::String& firstConnection, const juce::String& secondConnection)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (points.size() < 2) { e = "A spline needs at least two points."; return false; }
        for (size_t i = 0; i < points.size(); ++i)
        {
            if (!finite({ points[i].first, points[i].second })) { e = "Spline points must be finite."; return false; }
            if (i > 0 && std::hypot(points[i].first - points[i - 1].first, points[i].second - points[i - 1].second) < kMinimumSpan) { e = "Spline points " + juce::String((int) i) + " and " + juce::String((int) i + 1) + " coincide; each fit point must be distinct."; return false; }
        }
        if (points.size() > 2 && std::hypot(points.front().first - points.back().first, points.front().second - points.back().second) < kMinimumSpan) { e = "A spline's first and last points coincide. Closed splines are not supported; end it at a different point."; return false; }
        CadSketchEntity entity; entity.id = newId("spline", nextNumber++); entity.type = "spline";
        entity.x1 = points.front().first; entity.y1 = points.front().second; entity.x2 = points.back().first; entity.y2 = points.back().second;
        for (size_t i = 1; i + 1 < points.size(); ++i) { entity.fit.push_back(points[i].first); entity.fit.push_back(points[i].second); }
        TopoDS_Edge probe;
        if (!sketchgeom::makeSegmentEdge(entity, CadSketchFrame(), probe, e)) return false;
        sketch->entities.push_back(entity); entityId = entity.id; registerSketchSymmetry(*sketch, { entity.id });
        const auto makeId = [&] { return newId("constraint", nextNumber++); };
        connect(*sketch, makeId, entity.id + ":p1", firstConnection); connect(*sketch, makeId, entity.id + ":p2", secondConnection);
        return solveSketch(*sketch, e);
    }, error);
}

bool CadDocument::moveSketchSplinePoint(const juce::String& sketchId, const juce::String& splineId, int index, double x, double y, juce::String& error)
{
    const auto* sketch = findSketch(sketchId);
    if (sketch == nullptr) { error = "Unknown sketch id: " + sketchId; return false; }
    const CadSketchEntity* spline = nullptr; for (const auto& entity : sketch->entities) if (entity.id == splineId) spline = &entity;
    if (spline == nullptr || spline->type != "spline") { error = "Choose an existing spline."; return false; }
    const int count = (int) sketchgeom::splinePoints(*spline).size();
    if (index < 0 || index >= count) { error = "A spline point index is 0 to " + juce::String(count - 1) + "."; return false; }
    if (index == 0 || index == count - 1) return moveSketchPoint(sketchId, splineId + (index == 0 ? ":p1" : ":p2"), x, y, error);
    return mutate([&](juce::String& e)
    {
        auto* s = mutableSketch(sketchId);
        CadSketchEntity* target = nullptr; for (auto& entity : s->entities) if (entity.id == splineId) target = &entity;
        if (target == nullptr) { e = "Unknown spline."; return false; }
        if (target->mirrorOwner.isNotEmpty()) { e = "Linked mirror geometry is driven by its source."; return false; }
        if (!finite({ x, y })) { e = "A spline point must have finite coordinates."; return false; }
        auto moved = *target; moved.fit[(size_t) (index - 1) * 2] = x; moved.fit[(size_t) (index - 1) * 2 + 1] = y;
        TopoDS_Edge probe; if (!sketchgeom::makeSegmentEdge(moved, CadSketchFrame(), probe, e)) return false;
        *target = moved;
        return solveSketch(*s, e);
    }, error);
}

bool CadDocument::setSketchConstruction(const juce::String& sketchId, const juce::StringArray& entityIds, bool construction, juce::String& error)
{
    if (entityIds.isEmpty()) { error = "Select sketch geometry first."; return false; }
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        for (const auto& id : entityIds)
        {
            CadSketchEntity* entity = nullptr; for (auto& candidate : sketch->entities) if (candidate.id == id) entity = &candidate;
            if (entity == nullptr) { e = "Unknown sketch entity id: " + id; return false; }
            if (entity->mirrorOwner.isNotEmpty()) { e = "Linked mirror geometry follows its source; change the source."; return false; }
            entity->construction = construction;
        }
        return solveSketch(*sketch, e);
    }, error);
}
}
