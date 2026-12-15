// Advanced Sketching Order 2: sketch planes anywhere in 3D space (docs/SKETCH_PLANES.md).
//
// A sketch stays two-dimensional in its own (u, v) axes; its plane is one of
//   XY / XZ / YZ  origin planes (plus an offset along the normal)
//   FACE          attached to a model face by its persistent token (associative, optionally offset and spun)
//   REF           attached to a construction plane or coordinate system (associative, optionally offset and spun)
//   CUSTOM        an explicit frame (origin, u, normal) placed once: freely, or aligned once to a face, edge, vertex, sketch or
//                 construction reference. A CUSTOM plane never follows what it was aligned to; alignedTo says what it was.
// Only FACE and REF are associative, and createSketchPlane refuses `associate` for anything else rather than pretending.
#include "CadSketchGeometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>

namespace djehuti::cad
{
namespace
{
bool dict(const juce::var& v) { return v.getDynamicObject() != nullptr; }   // a juce array is also an "object"

bool readVector(const juce::var& value, gp_Vec& out)
{
    const auto* a = value.getArray();
    if (a == nullptr || a->size() != 3) return false;
    for (const auto& v : *a) if (!(v.isDouble() || v.isInt() || v.isInt64()) || !std::isfinite((double) v)) return false;
    out = gp_Vec((double) (*a)[0], (double) (*a)[1], (double) (*a)[2]);
    return true;
}

juce::var vectorVar(const gp_XYZ& v) { juce::Array<juce::var> a; a.add(v.X()); a.add(v.Y()); a.add(v.Z()); return juce::var(a); }
juce::var vectorVar(const gp_Pnt& p) { return vectorVar(p.XYZ()); }
juce::var vectorVar(const gp_Dir& d) { return vectorVar(d.XYZ()); }

bool hasNumber(const juce::var& spec, const char* key, double& out)
{
    if (!spec.hasProperty(key)) return false;
    const auto v = spec[key];
    if (!(v.isDouble() || v.isInt() || v.isInt64()) || !std::isfinite((double) v)) return false;
    out = (double) v; return true;
}

CadSketchFrame rotatedAbout(const CadSketchFrame& f, const gp_Ax1& axis, double radians)
{
    gp_Trsf t; t.SetRotation(axis, radians);
    CadSketchFrame r; r.origin = f.origin.Transformed(t); r.u = f.u.Transformed(t); r.v = f.v.Transformed(t); r.normal = f.normal.Transformed(t);
    return r;
}

// Right-handed, orthonormal frame from an origin, an in-plane direction and the normal (u is made perpendicular to the normal).
bool makeFrame(const gp_Pnt& origin, const gp_Vec& u, const gp_Vec& normal, CadSketchFrame& out)
{
    if (normal.Magnitude() < 1.0e-9) return false;
    const gp_Dir n(normal);
    gp_Vec in = u - gp_Vec(n) * u.Dot(gp_Vec(n));
    if (in.Magnitude() < 1.0e-9)
    {
        for (const auto& axis : { gp_Dir(1, 0, 0), gp_Dir(0, 1, 0), gp_Dir(0, 0, 1) })
        {
            in = gp_Vec(axis) - gp_Vec(n) * gp_Vec(axis).Dot(gp_Vec(n));
            if (in.Magnitude() > 0.5) break;
        }
    }
    out.origin = origin; out.normal = n; out.u = gp_Dir(in); out.v = n.Crossed(out.u);
    return true;
}

juce::String degrees(double d) { return juce::String(d, 3).trimCharactersAtEnd("0").trimCharactersAtEnd("."); }
}

void CadDocument::adjustFrame(CadSketchFrame& frame, double offset, double spinDegrees)
{
    if (offset != 0.0) frame.origin.Translate(gp_Vec(frame.normal) * offset);
    if (spinDegrees != 0.0)
    {
        const auto spun = rotatedAbout(frame, gp_Ax1(frame.origin, frame.normal), spinDegrees * sketchgeom::kPi / 180.0);
        frame = spun;
    }
}

bool CadDocument::resolvePlacedFrame(const CadSketch& sketch, CadSketchFrame& frame, juce::String& error) const
{
    if (sketch.plane == "CUSTOM")
    {
        const auto& f = sketch.frame;
        if (!makeFrame(gp_Pnt(f[0], f[1], f[2]), gp_Vec(f[3], f[4], f[5]), gp_Vec(f[6], f[7], f[8]), frame)) { error = "Sketch " + sketch.id + " has an invalid plane frame."; return false; }
        return true;
    }
    const auto ref = resolveConstruction(sketch.planeReference);
    if (!ref.ok) { error = "Sketch " + sketch.id + " is placed on construction reference " + sketch.planeReference + ", which is unavailable: " + ref.problem + " The plane was not moved elsewhere."; return false; }
    const auto* source = findConstruction(sketch.planeReference);
    if (source == nullptr || (source->kind != "plane" && source->kind != "cs")) { error = "Sketch " + sketch.id + " needs a construction plane or coordinate system; " + sketch.planeReference + " is not one."; return false; }
    const auto trsf = ref.world.toTrsf();
    const gp_Vec x = gp_Vec(1, 0, 0).Transformed(trsf), z = gp_Vec(0, 0, 1).Transformed(trsf);
    if (!makeFrame(gp_Pnt(ref.world.x, ref.world.y, ref.world.z), x, z, frame)) { error = "Construction reference " + sketch.planeReference + " has no usable orientation."; return false; }
    adjustFrame(frame, sketch.offset, sketch.planeSpin);
    return true;
}

bool CadDocument::planeFromSpec(const juce::var& spec, CadSketch& plane, juce::String& error)
{
    if (!dict(spec)) { error = "A sketch plane specification must be an object."; return false; }
    CadSketchFrame frame;   // XY at the origin
    juce::String description, kind = "free";
    juce::String featureId, faceToken, referenceId;
    const auto base = spec["base"];
    const juce::String mode = spec["mode"].toString();
    bool associate = (bool) spec["associate"] || mode == "reference";
    double number = 0.0;
    std::vector<juce::String> steps;
    const auto vectorProblem = [&](const char* key) { error = juce::String("\"") + key + "\" must be an array of three finite numbers (mm)."; return false; };

    // ---- the frame everything else is relative to
    const auto reference = mode == "reference" ? juce::var(spec["reference"]) : juce::var();
    const juce::var effective = mode == "reference" ? [&] { auto* o = new juce::DynamicObject(); o->setProperty("type", "construction"); o->setProperty("id", reference); return juce::var(o); }() : base;
    if (dict(effective))
    {
        const juce::String type = effective["type"].toString();
        if (type == "origin")
        {
            const juce::String name = effective["plane"].toString().toUpperCase();
            if (name != "XY" && name != "XZ" && name != "YZ") { error = "An origin plane base is XY, XZ or YZ."; return false; }
            CadSketch origin; origin.plane = name; frame = originPlaneFrame(origin);
            makeFrame(frame.origin, gp_Vec(frame.u), gp_Vec(frame.normal), frame);   // right-handed copy: v = normal x u
            description = name + " plane"; kind = "origin";
        }
        else if (type == "world") { description = "the world axes"; kind = "world"; }
        else if (type == "face")
        {
            featureId = effective["feature"].toString(); faceToken = effective["face"].toString();
            if (featureId.isEmpty() || faceToken.isEmpty()) { error = "A face base needs {feature, face} (a face token from cad_list_faces)."; return false; }
            CadSketch attached; attached.id = "plane"; attached.plane = "FACE"; attached.supportFeature = featureId; attached.supportFace = faceToken;
            juce::StringArray active;
            if (!resolveSketchFrame(attached, frame, error, active)) return false;
            description = "face " + faceToken; kind = "face";
        }
        else if (type == "construction")
        {
            referenceId = effective["id"].toString();
            const auto* source = findConstruction(referenceId);
            if (source == nullptr) { error = "Unknown construction reference " + referenceId + "."; return false; }
            if (source->kind != "plane" && source->kind != "cs") { error = "Construction reference " + referenceId + " is a " + source->kind + "; a sketch plane needs a plane or a coordinate system."; return false; }
            CadSketch placed; placed.id = "plane"; placed.plane = "REF"; placed.planeReference = referenceId;
            if (!resolvePlacedFrame(placed, frame, error)) return false;
            description = "construction " + (source->name.isNotEmpty() ? source->name : referenceId); kind = "construction";
        }
        else if (type == "sketch")
        {
            const auto id = effective["sketch"].toString();
            if (!sketchFrame(id, frame)) { error = "Unknown sketch " + id + " (or its plane is not available)."; return false; }
            makeFrame(frame.origin, gp_Vec(frame.u), gp_Vec(frame.normal), frame);
            description = "sketch " + id; kind = "sketch";
        }
        else if (type == "edge")
        {
            // A straight edge: the plane is perpendicular to it, at its start, middle or end.
            const auto* f = find(effective["feature"].toString());
            if (f == nullptr || f->shape.IsNull()) { error = "Unknown solid feature " + effective["feature"].toString() + "."; return false; }
            TopTools_IndexedMapOfShape edges; TopExp::MapShapes(f->shape, TopAbs_EDGE, edges);
            const int index = (int) effective["edge"];
            if (index < 0 || index >= edges.Extent()) { error = "Edge " + juce::String(index) + " does not exist on " + f->name + "."; return false; }
            BRepAdaptor_Curve curve(TopoDS::Edge(edges(index + 1)));
            if (curve.GetType() != GeomAbs_Line) { error = "Edge " + juce::String(index) + " of " + f->name + " is not straight, so it does not define a plane normal. Pick a straight edge, or a face."; return false; }
            const auto a = curve.Value(curve.FirstParameter()), b = curve.Value(curve.LastParameter());
            const juce::String at = effective["at"].toString().isEmpty() ? juce::String("start") : effective["at"].toString();
            const gp_Pnt origin = at == "end" ? b : at == "mid" ? gp_Pnt((a.X() + b.X()) / 2, (a.Y() + b.Y()) / 2, (a.Z() + b.Z()) / 2) : a;
            if (!makeFrame(origin, gp_Vec(0, 0, 1), gp_Vec(a, b), frame)) { error = "Edge has no direction."; return false; }
            description = "edge " + juce::String(index) + " of " + f->name + " (" + at + ")"; kind = "edge";
        }
        else if (type == "point" || type == "vertex")
        {
            gp_Vec p;
            if (type == "point") { if (!readVector(effective["position"], p)) return vectorProblem("position"); description = "a point"; }
            else
            {
                const auto* f = find(effective["feature"].toString());
                if (f == nullptr || f->shape.IsNull()) { error = "Unknown solid feature " + effective["feature"].toString() + "."; return false; }
                TopTools_IndexedMapOfShape vertices; TopExp::MapShapes(f->shape, TopAbs_VERTEX, vertices);
                const int index = (int) effective["vertex"];
                if (index < 0 || index >= vertices.Extent()) { error = "Vertex " + juce::String(index) + " does not exist on " + f->name + "."; return false; }
                const auto v = BRep_Tool::Pnt(TopoDS::Vertex(vertices(index + 1)));
                p = gp_Vec(v.X(), v.Y(), v.Z()); description = "vertex " + juce::String(index) + " of " + f->name;
            }
            frame.origin = gp_Pnt(p.X(), p.Y(), p.Z()); kind = "point";   // orientation stays the world axes
        }
        else { error = "Unknown plane base \"" + type + "\" (origin, world, face, construction, sketch, edge, vertex or point)."; return false; }
    }
    else if (mode == "points")
    {
        gp_Vec p0, p1, p2; const auto points = spec["points"];
        if (!points.isArray() || points.size() != 3 || !readVector(points[0], p0) || !readVector(points[1], p1) || !readVector(points[2], p2)) { error = "A three-point plane needs \"points\": [[x,y,z],[x,y,z],[x,y,z]]."; return false; }
        const auto first = p1 - p0, second = p2 - p0;
        if (first.Magnitude() < 1.0e-6 || second.Magnitude() < 1.0e-6 || first.Crossed(second).Magnitude() < 1.0e-6 * first.Magnitude() * second.Magnitude()) { error = "The three points are on one line (or repeat), so they do not define a plane."; return false; }
        if (!makeFrame(gp_Pnt(p0.X(), p0.Y(), p0.Z()), first, first.Crossed(second), frame)) { error = "The three points do not define a plane."; return false; }
        description = "three points"; kind = "points";
    }

    // ---- placement of a free plane: an origin and either Euler angles or a normal
    gp_Vec origin;
    if (spec.hasProperty("origin"))
    {
        if (dict(spec["origin"]))   // the plane moves to a point on the model
        {
            CadSketch dummy; juce::var wrapped = spec["origin"]; juce::var holder(new juce::DynamicObject()); holder.getDynamicObject()->setProperty("base", wrapped);
            CadSketch via; if (!planeFromSpec(holder, via, error)) return false;
            frame.origin = gp_Pnt(via.frame[0], via.frame[1], via.frame[2]); steps.push_back("through " + (via.alignedTo.isNotEmpty() ? via.alignedTo : juce::String("a point")));
        }
        else { if (!readVector(spec["origin"], origin)) return vectorProblem("origin"); frame.origin = gp_Pnt(origin.X(), origin.Y(), origin.Z()); }
    }
    if (spec.hasProperty("normal"))
    {
        gp_Vec n, u(frame.u); if (!readVector(spec["normal"], n)) return vectorProblem("normal");
        if (spec.hasProperty("uDirection") && !readVector(spec["uDirection"], u)) return vectorProblem("uDirection");
        if (!makeFrame(frame.origin, u, n, frame)) { error = "The plane normal must not be zero."; return false; }
        steps.push_back("normal set");
    }
    if (spec.hasProperty("rotation"))
    {
        if (dict(effective)) { error = "\"rotation\" (Euler angles) places a free plane; with a base use \"relation\"/\"angle\" or \"rotate\"."; return false; }
        gp_Vec r; if (!readVector(spec["rotation"], r)) return vectorProblem("rotation");
        gp_Trsf rx, ry, rz; const double k = sketchgeom::kPi / 180.0;
        rx.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), r.X() * k); ry.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 1, 0)), r.Y() * k); rz.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), r.Z() * k);
        const gp_Trsf all = rz.Multiplied(ry).Multiplied(rx);   // extrinsic XYZ, as body placement
        const auto o = frame.origin; frame.u = frame.u.Transformed(all); frame.v = frame.v.Transformed(all); frame.normal = frame.normal.Transformed(all); frame.origin = o;
        steps.push_back("rotated " + degrees(r.X()) + ", " + degrees(r.Y()) + ", " + degrees(r.Z()) + " deg");
    }

    // ---- relation to the base, then explicit rotations, offset, shift, spin, flip
    const auto axisOf = [&](const juce::var& axis, gp_Ax1& out, juce::String& label) -> bool
    {
        if (axis.isString())
        {
            const auto name = axis.toString();
            if (name == "u" || name.isEmpty()) { out = gp_Ax1(frame.origin, frame.u); label = "u"; return true; }
            if (name == "v") { out = gp_Ax1(frame.origin, frame.v); label = "v"; return true; }
            if (name == "normal") { out = gp_Ax1(frame.origin, frame.normal); label = "normal"; return true; }
            error = "A rotation axis is u, v, normal, an edge, or {direction, through}."; return false;
        }
        if (dict(axis) && axis["type"].toString() == "edge")
        {
            const auto* f = find(axis["feature"].toString());
            if (f == nullptr || f->shape.IsNull()) { error = "Unknown solid feature " + axis["feature"].toString() + "."; return false; }
            TopTools_IndexedMapOfShape edges; TopExp::MapShapes(f->shape, TopAbs_EDGE, edges);
            const int index = (int) axis["edge"];
            if (index < 0 || index >= edges.Extent()) { error = "Edge " + juce::String(index) + " does not exist on " + f->name + "."; return false; }
            BRepAdaptor_Curve curve(TopoDS::Edge(edges(index + 1)));
            if (curve.GetType() != GeomAbs_Line) { error = "Edge " + juce::String(index) + " of " + f->name + " is not straight, so it cannot be a rotation axis."; return false; }
            const auto a = curve.Value(curve.FirstParameter()), b = curve.Value(curve.LastParameter());
            if (a.Distance(b) < 1.0e-9) { error = "Edge has no length."; return false; }
            out = gp_Ax1(a, gp_Dir(gp_Vec(a, b))); label = "edge " + juce::String(index) + " of " + f->name; return true;
        }
        if (dict(axis))
        {
            gp_Vec d, through; if (!readVector(axis["direction"], d) || d.Magnitude() < 1.0e-9) return vectorProblem("direction");
            if (axis.hasProperty("through") && !readVector(axis["through"], through)) return vectorProblem("through");
            out = gp_Ax1(gp_Pnt(through.X(), through.Y(), through.Z()), gp_Dir(d)); label = "an axis"; return true;
        }
        error = "A rotation axis is u, v, normal, an edge, or {direction, through}."; return false;
    };
    const auto rotate = [&](const juce::var& axis, double angle) -> bool
    {
        gp_Ax1 line; juce::String label; if (!axisOf(axis, line, label)) return false;
        frame = rotatedAbout(frame, line, angle * sketchgeom::kPi / 180.0);
        steps.push_back("rotated " + degrees(angle) + " deg about " + label); return true;
    };
    const juce::String relation = spec["relation"].toString();
    if (relation == "perpendicular") { if (!rotate(spec.hasProperty("about") ? spec["about"] : juce::var("u"), 90.0)) return false; }
    else if (relation == "angle" || (relation.isEmpty() && hasNumber(spec, "angle", number)))
    {
        if (!hasNumber(spec, "angle", number)) { error = "An angled plane needs \"angle\" in degrees."; return false; }
        if (!rotate(spec.hasProperty("about") ? spec["about"] : juce::var("u"), number)) return false;
    }
    else if (!relation.isEmpty() && relation != "parallel") { error = "\"relation\" is parallel, perpendicular or angle."; return false; }
    if (const auto* list = spec["rotate"].getArray())
        for (const auto& item : *list) { if (!hasNumber(item, "angle", number)) { error = "Each rotation needs an angle in degrees."; return false; } if (!rotate(item["axis"], number)) return false; }
    const bool placedExplicitly = !steps.empty();
    double offset = 0.0, spin = 0.0; hasNumber(spec, "offset", offset); hasNumber(spec, "spin", spin);
    if (spec.hasProperty("offset") && !hasNumber(spec, "offset", offset)) { error = "\"offset\" must be a finite number (mm)."; return false; }
    if (spec.hasProperty("spin") && !hasNumber(spec, "spin", spin)) { error = "\"spin\" must be a finite number (degrees)."; return false; }
    bool shifted = false;
    if (spec.hasProperty("shift"))
    {
        gp_Vec s; const auto* a = spec["shift"].getArray();
        if (a == nullptr || a->size() != 2 || !std::isfinite((double) (*a)[0]) || !std::isfinite((double) (*a)[1])) { error = "\"shift\" is [u, v] in mm."; return false; }
        s = gp_Vec((double) (*a)[0], (double) (*a)[1], 0); shifted = s.Magnitude() > 0.0;
        if (shifted) { frame.origin.Translate(gp_Vec(frame.u) * s.X() + gp_Vec(frame.v) * s.Y()); steps.push_back("shifted " + degrees(s.X()) + ", " + degrees(s.Y()) + " mm in the plane"); }
    }
    const bool flip = (bool) spec["flip"];

    // ---- associative placement is only what the sketch can follow: a face or a construction plane, with an offset and a spin
    if (associate)
    {
        if (kind != "face" && kind != "construction") { error = "Only a face or a construction plane can be followed. This plane is placed from " + (description.isEmpty() ? juce::String("free values") : description) + ", so it can only be placed once; leave out \"associate\" to place it without claiming it follows anything."; return false; }
        if (placedExplicitly || shifted || flip || spec.hasProperty("origin") || spec.hasProperty("normal")) { error = "An associative plane follows its " + kind + " exactly, with at most an offset and a spin. To follow an angled plane, make a construction plane at that angle (cad_reference) and place the sketch on it; to tilt this one in place, leave out \"associate\"."; return false; }
        plane = CadSketch(); plane.offset = offset; plane.planeSpin = spin;
        if (kind == "face") { plane.plane = "FACE"; plane.supportFeature = featureId; plane.supportFace = faceToken; }
        else { plane.plane = "REF"; plane.planeReference = referenceId; }
        return true;
    }
    if (offset != 0.0) { frame.origin.Translate(gp_Vec(frame.normal) * offset); steps.push_back("offset " + degrees(offset) + " mm"); }
    if (spin != 0.0) { frame = rotatedAbout(frame, gp_Ax1(frame.origin, frame.normal), spin * sketchgeom::kPi / 180.0); steps.push_back("spun " + degrees(spin) + " deg"); }
    if (flip) { frame.normal = frame.normal.Reversed(); frame.v = frame.v.Reversed(); steps.push_back("flipped"); }   // u kept: v = normal x u still holds

    plane = CadSketch(); plane.plane = "CUSTOM";
    plane.frame = { frame.origin.X(), frame.origin.Y(), frame.origin.Z(), frame.u.X(), frame.u.Y(), frame.u.Z(), frame.normal.X(), frame.normal.Y(), frame.normal.Z() };
    if (kind != "free" && kind != "world" || !steps.empty())
    {
        juce::String text = description.isNotEmpty() ? description : juce::String("the world axes");
        for (const auto& s : steps) text << ", " << s;
        plane.alignedTo = "aligned once to " + text + " (does not follow it)";
    }
    return true;
}

bool CadDocument::createSketchPlane(const juce::var& spec, juce::String& id, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        CadSketch plane;
        if (!planeFromSpec(spec, plane, e)) return false;
        plane.id = newId("sketch", nextNumber++);
        sketches.push_back(plane);
        CadFeature feature; feature.id = plane.id; feature.name = spec["name"].toString().isNotEmpty() ? spec["name"].toString() : "Sketch " + juce::String(nextNumber - 1);
        feature.type = "sketch"; feature.sketchId = plane.id; feature.visible = true; items.push_back(feature); id = feature.id;
        return true;
    }, error);
}

bool CadDocument::setSketchPlane(const juce::String& sketchId, const juce::var& spec, juce::String& error)
{
    return mutate([&](juce::String& e)
    {
        auto* sketch = mutableSketch(sketchId);
        if (sketch == nullptr) { e = "Unknown sketch id: " + sketchId; return false; }
        if (!dict(spec)) { e = "A sketch plane specification must be an object."; return false; }
        double number = 0.0;
        // An associative sketch that is only offset or spun keeps following its face or construction plane.
        const bool onlyAdjust = (sketch->plane == "FACE" || sketch->plane == "REF") && !spec.hasProperty("base") && !spec.hasProperty("mode") && !spec.hasProperty("origin") && !spec.hasProperty("normal") && !spec.hasProperty("rotation") && !spec.hasProperty("relation") && !spec.hasProperty("rotate") && !spec.hasProperty("angle") && !spec.hasProperty("shift") && !spec.hasProperty("flip") && !spec.hasProperty("points");
        if (onlyAdjust)
        {
            if (spec.hasProperty("offset")) { if (!hasNumber(spec, "offset", number)) { e = "\"offset\" must be a finite number (mm)."; return false; } sketch->offset = number; }
            if (spec.hasProperty("spin")) { if (!hasNumber(spec, "spin", number)) { e = "\"spin\" must be a finite number (degrees)."; return false; } sketch->planeSpin = number; }
            return true;
        }
        juce::var working = spec;
        if (!spec.hasProperty("base") && spec["mode"].toString() != "points" && spec["mode"].toString() != "free" && spec["mode"].toString() != "reference")
        {
            auto* object = new juce::DynamicObject(); for (const auto& p : spec.getDynamicObject()->getProperties()) object->setProperty(p.name, p.value);
            auto* base = new juce::DynamicObject(); base->setProperty("type", "sketch"); base->setProperty("sketch", sketchId); object->setProperty("base", juce::var(base)); working = juce::var(object);
        }
        CadSketch plane;
        if (!planeFromSpec(working, plane, e)) return false;
        sketch->plane = plane.plane; sketch->offset = plane.offset; sketch->planeSpin = plane.planeSpin; sketch->supportFeature = plane.supportFeature; sketch->supportFace = plane.supportFace;
        sketch->frame = plane.frame; sketch->planeReference = plane.planeReference; sketch->alignedTo = plane.alignedTo;
        return true;
    }, error);
}

juce::var CadDocument::sketchPlaneInfo(const juce::String& sketchId) const
{
    auto* result = new juce::DynamicObject();
    const auto* sketch = findSketch(sketchId);
    CadSketchFrame frame;
    if (sketch == nullptr || !sketchFrame(sketchId, frame)) { result->setProperty("ok", false); result->setProperty("error", "Unknown sketch " + sketchId + "."); return juce::var(result); }
    result->setProperty("ok", true); result->setProperty("sketch", sketchId); result->setProperty("plane", sketch->plane);
    result->setProperty("origin", vectorVar(frame.origin)); result->setProperty("u", vectorVar(frame.u)); result->setProperty("v", vectorVar(frame.v)); result->setProperty("normal", vectorVar(frame.normal));
    const gp_Mat basis(frame.u.X(), frame.v.X(), frame.normal.X(), frame.u.Y(), frame.v.Y(), frame.normal.Y(), frame.u.Z(), frame.v.Z(), frame.normal.Z());
    if (std::abs(frame.u.Crossed(frame.v).Dot(frame.normal) - 1.0) < 1.0e-6)   // right-handed frames have Euler angles
    {
        double rx = 0, ry = 0, rz = 0; gp_Quaternion(basis).GetEulerAngles(gp_Extrinsic_XYZ, rx, ry, rz);
        juce::Array<juce::var> euler; for (const auto a : { rx, ry, rz }) euler.add(a * 180.0 / sketchgeom::kPi); result->setProperty("rotationDegrees", juce::var(euler));
    }
    const bool associative = sketch->plane == "FACE" || sketch->plane == "REF";
    result->setProperty("associative", associative);
    juce::String relationship;
    if (sketch->plane == "FACE") relationship = "follows face " + sketch->supportFace + " (persistent)";
    else if (sketch->plane == "REF") relationship = "follows construction reference " + sketch->planeReference + " (persistent)";
    else if (sketch->plane == "CUSTOM") relationship = sketch->alignedTo.isNotEmpty() ? sketch->alignedTo : "free placement (not tied to anything)";
    else relationship = "origin plane " + sketch->plane;
    result->setProperty("relationship", relationship);
    if (sketch->offset != 0.0) result->setProperty("offset", sketch->offset);
    if (sketch->planeSpin != 0.0) result->setProperty("spin", sketch->planeSpin);
    if (sketch->plane == "REF") result->setProperty("reference", sketch->planeReference);
    if (sketch->onFace()) { result->setProperty("feature", sketch->supportFeature); result->setProperty("face", sketch->supportFace); }
    return juce::var(result);
}
}
