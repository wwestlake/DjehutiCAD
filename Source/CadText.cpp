#include "CadText.h"
#include "FontData.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Geom_BezierCurve.hxx>
#include <ShapeFix_Face.hxx>
#include <ShapeFix_Shape.hxx>
#include <Standard_Failure.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Trsf.hxx>

#include <cmath>
#include <map>
#include <memory>
#include <mutex>

namespace djehuti::cad::text
{
namespace
{
constexpr int kMaxCharacters = 600, kMaxLines = 12;
const juce::StringArray kFonts { "sans", "condensed", "monospaced", "stencil" };
const juce::StringArray kOperations { "extrude", "emboss", "engrave", "inlay", "inlay_body" };

juce::var object() { return juce::var(new juce::DynamicObject()); }
bool numeric(const juce::var& v) { return (v.isInt() || v.isInt64() || v.isDouble()) && std::isfinite((double) v); }

struct GlyphOutline { double advance = 0.0; std::vector<std::vector<double>> contours; };   // contours: x, y, on-curve triplets in font units
struct FontOutlines { double upm = 1000.0, cap = 700.0; std::map<int, GlyphOutline> glyphs; };

std::mutex fontLock;
std::map<juce::String, std::shared_ptr<const FontOutlines>> fontCache;

// Glyph outlines of the four bundled fonts, read once from the embedded outlines.json (tools/generate_font_outlines.py).
std::shared_ptr<const FontOutlines> outlinesFor(const juce::String& font)
{
    const std::lock_guard<std::mutex> guard(fontLock);
    if (fontCache.empty())
    {
        const auto root = juce::JSON::parse(juce::String::fromUTF8(FontData::outlines_json, FontData::outlines_jsonSize));
        if (auto* fonts = root.getDynamicObject())
            for (const auto& entry : fonts->getProperties())
            {
                auto outlines = std::make_shared<FontOutlines>();
                outlines->upm = (double) entry.value["upm"]; outlines->cap = (double) entry.value["cap"];
                if (auto* glyphs = entry.value["glyphs"].getDynamicObject())
                    for (const auto& g : glyphs->getProperties())
                    {
                        GlyphOutline glyph; glyph.advance = (double) g.value["a"];
                        if (const auto* contours = g.value["c"].getArray())
                            for (const auto& contour : *contours) { std::vector<double> flat; if (const auto* values = contour.getArray()) for (const auto& v : *values) flat.push_back((double) v); glyph.contours.push_back(std::move(flat)); }
                        outlines->glyphs[g.name.toString().getIntValue()] = std::move(glyph);
                    }
                fontCache[entry.name.toString()] = outlines;
            }
    }
    const auto found = fontCache.find(font);
    return found == fontCache.end() ? nullptr : found->second;
}

struct Segment { int kind = 1; gp_Pnt2d p[3]; };   // 1 line to p[0]; 2 quadratic via p[0] to p[1]; 3 cubic via p[0], p[1] to p[2]
struct Loop
{
    gp_Pnt2d start;
    std::vector<Segment> segments;
    std::vector<gp_Pnt2d> polygon;
    double area = 0.0;
};
const gp_Pnt2d& endOf(const Segment& s) { return s.p[s.kind - 1]; }

double signedArea(const std::vector<gp_Pnt2d>& polygon)
{
    double sum = 0.0;
    for (size_t i = 0, n = polygon.size(); i < n; ++i) { const auto& a = polygon[i]; const auto& b = polygon[(i + 1) % n]; sum += a.X() * b.Y() - b.X() * a.Y(); }
    return 0.5 * sum;
}
bool inside(const std::vector<gp_Pnt2d>& polygon, const gp_Pnt2d& q)
{
    bool in = false;
    for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++)
    {
        const auto& a = polygon[i]; const auto& b = polygon[j];
        if (((a.Y() > q.Y()) != (b.Y() > q.Y())) && q.X() < (b.X() - a.X()) * (q.Y() - a.Y()) / (b.Y() - a.Y()) + a.X()) in = !in;
    }
    return in;
}
double faceArea(const TopoDS_Shape& s) { GProp_GProps props; BRepGProp::SurfaceProperties(s, props); return props.Mass(); }

// Face from one outer wire and its holes in the local XY plane, orientation repaired so the outer runs counter-clockwise.
bool makeFace(const TopoDS_Wire& outer, const std::vector<TopoDS_Wire>& holes, TopoDS_Face& face)
{
    BRepBuilderAPI_MakeFace maker(gp_Pln(gp::Origin(), gp::DZ()), outer, true);
    if (!maker.IsDone()) return false;
    for (const auto& hole : holes) maker.Add(hole);
    ShapeFix_Face fix(maker.Face()); fix.Perform(); fix.FixOrientation();
    face = fix.Face();
    if (!face.IsNull() && BRepCheck_Analyzer(face, true).IsValid()) return true;
    ShapeFix_Shape general(maker.Face()); general.Perform();   // outlines that touch themselves: let the general fixer repair them
    if (general.Shape().IsNull() || general.Shape().ShapeType() != TopAbs_FACE) return false;
    face = TopoDS::Face(general.Shape());
    return BRepCheck_Analyzer(face, true).IsValid();
}

// Offsets one letter face inward; a face that vanishes (a stroke thinner than twice the inset) yields a null face.
// The offset runs on a finely faceted copy of the outlines (curve chords well under a micron of the true outline), which the offset
// algorithm handles reliably; the curved original is kept for everything else.
TopoDS_Face facetedCopy(const TopoDS_Face& face)
{
    const auto wireOf = [](const TopoDS_Wire& wire, bool& ok) -> TopoDS_Wire
    {
        BRepBuilderAPI_MakePolygon polygon;
        for (BRepTools_WireExplorer ex(wire); ex.More(); ex.Next())
        {
            BRepAdaptor_Curve curve(ex.Current());
            const bool line = curve.GetType() == GeomAbs_Line;
            const int steps = line ? 1 : 3;
            const bool reversed = ex.Current().Orientation() == TopAbs_REVERSED;
            for (int i = 0; i < steps; ++i)
            {
                const double t = (double) i / steps;
                polygon.Add(curve.Value(curve.FirstParameter() + (reversed ? 1.0 - t : t) * (curve.LastParameter() - curve.FirstParameter())));
            }
        }
        polygon.Close();
        ok = polygon.IsDone();
        return ok ? polygon.Wire() : TopoDS_Wire();
    };
    bool ok = true; TopoDS_Wire outer; std::vector<TopoDS_Wire> holes;
    const auto outerOriginal = BRepTools::OuterWire(face);
    outer = wireOf(outerOriginal, ok);
    for (TopExp_Explorer ex(face, TopAbs_WIRE); ex.More() && ok; ex.Next())
        if (!ex.Current().IsSame(outerOriginal)) holes.push_back(wireOf(TopoDS::Wire(ex.Current()), ok));
    TopoDS_Face result;
    return (ok && makeFace(outer, holes, result)) ? result : TopoDS_Face();
}

TopoDS_Face insetFace(const TopoDS_Face& original, double inset)
{
    const auto face = facetedCopy(original);
    if (face.IsNull()) return {};
    BRepOffsetAPI_MakeOffset offset(face, GeomAbs_Arc, false);
    offset.Perform(-inset);
    if (!offset.IsDone() || offset.Shape().IsNull()) return {};
    std::vector<TopoDS_Wire> wires;
    for (TopExp_Explorer ex(offset.Shape(), TopAbs_WIRE); ex.More(); ex.Next()) wires.push_back(TopoDS::Wire(ex.Current()));
    if (wires.empty()) return {};
    size_t outer = 0; double best = -1.0;
    for (size_t i = 0; i < wires.size(); ++i)
    {
        Bnd_Box box; BRepBndLib::Add(wires[i], box); double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1);
        const double extent = (x1 - x0) * (y1 - y0); if (extent > best) { best = extent; outer = i; }
    }
    std::vector<TopoDS_Wire> holes;
    for (size_t i = 0; i < wires.size(); ++i) if (i != outer) holes.push_back(wires[i]);
    TopoDS_Face result;
    return (makeFace(wires[outer], holes, result) && faceArea(result) > 1e-8) ? result : TopoDS_Face();
}
}

juce::var defaults()
{
    auto p = object(); auto* o = p.getDynamicObject();
    o->setProperty("text", "TEXT"); o->setProperty("font", "sans"); o->setProperty("heightMm", 10.0);
    o->setProperty("spacingPercent", 0.0); o->setProperty("lineSpacingPercent", 160.0); o->setProperty("align", "center");
    o->setProperty("operation", "extrude"); o->setProperty("depthMm", 2.0); o->setProperty("clearanceMm", 0.15);
    o->setProperty("target", ""); o->setProperty("inlayOf", "");
    auto r = object(); auto* ro = r.getDynamicObject();
    ro->setProperty("type", "XY"); ro->setProperty("feature", ""); ro->setProperty("face", ""); ro->setProperty("reverse", false);
    o->setProperty("reference", r);
    o->setProperty("uMm", 0.0); o->setProperty("vMm", 0.0); o->setProperty("rotationDegrees", 0.0);
    return p;
}

juce::String operationLabel(const juce::String& operation)
{
    if (operation == "emboss") return "Raised text";
    if (operation == "engrave") return "Engraved text";
    if (operation == "inlay") return "Inlay recess";
    if (operation == "inlay_body") return "Inlay lettering";
    return "Extruded text";
}

bool validate(const juce::var& p, juce::String& error)
{
    const auto fail = [&](const juce::String& e) { error = e; return false; };
    if (!p.isObject()) return fail("Invalid text definition.");
    const auto base = defaults();
    for (const auto& v : p.getDynamicObject()->getProperties()) if (!base.hasProperty(v.name)) return fail("Unknown text parameter: " + v.name.toString());
    const auto range = [&](const char* key, double lo, double hi, const char* what) -> bool
    {
        if (!numeric(p[key]) || (double) p[key] < lo || (double) p[key] > hi) { error = juce::String(what) + " must be between " + juce::String(lo) + " and " + juce::String(hi) + "."; return false; }
        return true;
    };
    if (!p["text"].isString()) return fail("Text must be a string.");
    const auto content = p["text"].toString();
    if (content.trim().isEmpty()) return fail("Enter some text.");
    if (content.length() > kMaxCharacters) return fail("Text is limited to " + juce::String(kMaxCharacters) + " characters.");
    if (juce::StringArray::fromLines(content).size() > kMaxLines) return fail("Text is limited to " + juce::String(kMaxLines) + " lines.");
    if (!p["font"].isString() || !kFonts.contains(p["font"].toString())) return fail("Font must be sans, condensed, monospaced or stencil.");
    if (!range("heightMm", 0.3, 2000.0, "Text height") || !range("spacingPercent", -30.0, 300.0, "Character spacing") || !range("lineSpacingPercent", 80.0, 500.0, "Line spacing")) return false;
    if (!p["align"].isString() || !juce::StringArray { "left", "center", "right" }.contains(p["align"].toString())) return fail("Alignment must be left, center or right.");
    const auto operation = p["operation"].toString();
    if (!kOperations.contains(operation)) return fail("Operation must be extrude, emboss, engrave or inlay.");
    if (!range("depthMm", 0.01, 2000.0, "Depth") || !range("clearanceMm", 0.0, 2.0, "Clearance")) return false;
    if ((operation == "inlay" || operation == "inlay_body") && (double) p["clearanceMm"] * 4.0 > (double) p["heightMm"]) return fail("The inlay clearance is too large for this text height.");
    if (!numeric(p["uMm"]) || !numeric(p["vMm"]) || !numeric(p["rotationDegrees"])) return fail("Position and rotation must be finite numbers.");
    const auto r = p["reference"];
    if (!r.isObject()) return fail("The placement reference must be an object.");
    const auto type = r["type"].toString();
    if (!juce::StringArray { "XY", "XZ", "YZ", "face" }.contains(type)) return fail("Place the text on XY, XZ, YZ or a planar face.");
    if (type == "face" && (r["feature"].toString().isEmpty() || r["face"].toString().isEmpty())) return fail("Choose the planar face the text lies on.");
    if ((operation == "emboss" || operation == "engrave" || operation == "inlay") && p["target"].toString().isEmpty()) return fail("Choose the body to put the lettering on.");
    if (operation == "inlay_body" && p["inlayOf"].toString().isEmpty()) return fail("An inlay lettering solid belongs to its recess feature.");
    return true;
}

bool buildLetterFaces(const juce::var& p, LetterFaces& result, juce::String& error)
{
    try
    {
        const auto outlines = outlinesFor(p["font"].toString());
        if (outlines == nullptr) { error = "The " + p["font"].toString() + " font could not be loaded."; return false; }
        const double scale = (double) p["heightMm"] / outlines->cap;
        const double tracking = (double) p["spacingPercent"] / 100.0 * outlines->cap;   // font units
        const double pitch = (double) p["heightMm"] * (double) p["lineSpacingPercent"] / 100.0;
        const auto align = p["align"].toString();
        const auto lines = juce::StringArray::fromLines(p["text"].toString());
        const int count = lines.size();
        const double firstBaseline = (count - 1) * pitch * 0.5 - (double) p["heightMm"] * 0.5;   // the block is centred on the anchor

        std::vector<Loop> loops;
        for (int row = 0; row < count; ++row)
        {
            const auto line = lines[row];
            if (line.trim().isEmpty()) continue;
            double width = 0.0; int characters = 0;
            for (auto c = line.getCharPointer(); !c.isEmpty();)
            {
                const auto code = (int) c.getAndAdvance();
                const auto found = outlines->glyphs.find(code);
                if (found == outlines->glyphs.end()) { error = "The character '" + juce::String::charToString((juce::juce_wchar) code) + "' is not available in the " + p["font"].toString() + " font."; return false; }
                width += found->second.advance; ++characters;
            }
            width += tracking * juce::jmax(0, characters - 1);
            double pen = align == "center" ? -width * 0.5 : align == "right" ? -width : 0.0;
            const double baseline = firstBaseline - row * pitch;
            for (auto c = line.getCharPointer(); !c.isEmpty();)
            {
                const auto& glyph = outlines->glyphs.at((int) c.getAndAdvance());
                const auto map = [&](double x, double y) { return gp_Pnt2d((x + pen) * scale, baseline + y * scale); };
                if (!glyph.contours.empty()) ++result.glyphs;
                for (const auto& flat : glyph.contours)
                {
                    // TrueType contour: quadratic curves, with an implied on-curve point between consecutive off-curve points.
                    struct Pt { double x, y; bool on; };
                    std::vector<Pt> pts; for (size_t i = 0; i + 2 < flat.size(); i += 3) pts.push_back({ flat[i], flat[i + 1], flat[i + 2] != 0.0 });
                    if (pts.size() < 3) continue;
                    int first = -1; for (size_t i = 0; i < pts.size(); ++i) if (pts[i].on) { first = (int) i; break; }
                    Pt start { 0, 0, true }; std::vector<Pt> sequence;
                    if (first >= 0) { start = pts[(size_t) first]; for (size_t k = 1; k < pts.size(); ++k) sequence.push_back(pts[((size_t) first + k) % pts.size()]); }
                    else { start = { (pts.front().x + pts.back().x) * 0.5, (pts.front().y + pts.back().y) * 0.5, true }; sequence = pts; }
                    Loop current; current.start = map(start.x, start.y); gp_Pnt2d last = current.start;
                    const auto line_to = [&](const gp_Pnt2d& end) { if (last.Distance(end) > 1e-6) { Segment s; s.kind = 1; s.p[0] = end; current.segments.push_back(s); last = end; } };
                    const auto quad_to = [&](const gp_Pnt2d& control, const gp_Pnt2d& end) { if (last.Distance(end) > 1e-6 || last.Distance(control) > 1e-6) { Segment s; s.kind = 2; s.p[0] = control; s.p[1] = end; current.segments.push_back(s); last = end; } };
                    bool hasControl = false; Pt control { 0, 0, false };
                    for (const auto& q : sequence)
                    {
                        if (q.on) { if (hasControl) quad_to(map(control.x, control.y), map(q.x, q.y)); else line_to(map(q.x, q.y)); hasControl = false; }
                        else if (hasControl) { const Pt mid { (control.x + q.x) * 0.5, (control.y + q.y) * 0.5, true }; quad_to(map(control.x, control.y), map(mid.x, mid.y)); control = q; }
                        else { control = q; hasControl = true; }
                    }
                    if (hasControl) quad_to(map(control.x, control.y), current.start); else line_to(current.start);
                    if (last.Distance(current.start) > 1e-6) line_to(current.start);
                    if (current.segments.size() >= 2) loops.push_back(std::move(current));
                }
                pen += glyph.advance + tracking;
            }
        }
        if (loops.empty()) { error = "The text has no printable outlines."; return false; }

        // Sampled outline of each loop: its area and orientation, and the containment test that assigns holes to letters.
        for (auto& loop : loops)
        {
            gp_Pnt2d at = loop.start; loop.polygon.push_back(at);
            for (const auto& s : loop.segments)
            {
                const int steps = s.kind == 1 ? 1 : 8;
                for (int i = 1; i <= steps; ++i)
                {
                    const double t = (double) i / steps, u = 1.0 - t; gp_Pnt2d q;
                    if (s.kind == 1) q = s.p[0];
                    else if (s.kind == 2) q = gp_Pnt2d(u * u * at.X() + 2 * u * t * s.p[0].X() + t * t * s.p[1].X(), u * u * at.Y() + 2 * u * t * s.p[0].Y() + t * t * s.p[1].Y());
                    else q = gp_Pnt2d(u * u * u * at.X() + 3 * u * u * t * s.p[0].X() + 3 * u * t * t * s.p[1].X() + t * t * t * s.p[2].X(), u * u * u * at.Y() + 3 * u * u * t * s.p[0].Y() + 3 * u * t * t * s.p[1].Y() + t * t * t * s.p[2].Y());
                    loop.polygon.push_back(q);
                }
                at = endOf(s);
            }
            if (loop.polygon.size() > 1) loop.polygon.pop_back();   // the final sample returns to the start
            loop.area = signedArea(loop.polygon);
        }

        const auto wireOf = [&](const Loop& loop, bool counterClockwise, TopoDS_Wire& wire) -> bool
        {
            const size_t n = loop.segments.size();
            std::vector<gp_Pnt2d> starts(n);
            std::vector<TopoDS_Vertex> vertices(n);
            gp_Pnt2d at = loop.start;
            for (size_t i = 0; i < n; ++i)
            {
                starts[i] = at; at = endOf(loop.segments[i]);
                vertices[i] = BRepBuilderAPI_MakeVertex(gp_Pnt(starts[i].X(), starts[i].Y(), 0.0)).Vertex();
            }
            BRepBuilderAPI_MakeWire builder;
            for (size_t i = 0; i < n; ++i)
            {
                const auto& s = loop.segments[i]; const auto& v1 = vertices[i]; const auto& v2 = vertices[(i + 1) % n];
                if (s.kind == 1) { BRepBuilderAPI_MakeEdge e(v1, v2); if (!e.IsDone()) return false; builder.Add(e.Edge()); continue; }
                const int poles = s.kind + 1;
                TColgp_Array1OfPnt array(1, poles);
                array.SetValue(1, gp_Pnt(starts[i].X(), starts[i].Y(), 0.0));
                for (int k = 0; k < s.kind; ++k) array.SetValue(k + 2, gp_Pnt(s.p[k].X(), s.p[k].Y(), 0.0));
                // The last pole is the end point itself, which is the next vertex.
                BRepBuilderAPI_MakeEdge e(Handle(Geom_Curve)(new Geom_BezierCurve(array)), v1, v2);
                if (!e.IsDone()) return false;
                builder.Add(e.Edge());
            }
            if (!builder.IsDone()) return false;
            wire = builder.Wire();
            if ((loop.area > 0.0) != counterClockwise) wire = TopoDS::Wire(wire.Reversed());
            return true;
        };

        // The orientation of the largest loop marks the letter outlines; the opposite orientation marks holes.
        size_t largest = 0; for (size_t i = 1; i < loops.size(); ++i) if (std::abs(loops[i].area) > std::abs(loops[largest].area)) largest = i;
        const bool outerPositive = loops[largest].area > 0.0;
        std::vector<size_t> outers, holes;
        for (size_t i = 0; i < loops.size(); ++i) (((loops[i].area > 0.0) == outerPositive) ? outers : holes).push_back(i);
        std::vector<std::vector<size_t>> holesOf(outers.size());
        for (const auto h : holes)
        {
            int owner = -1;
            for (size_t o = 0; o < outers.size(); ++o)
            {
                const double outerArea = std::abs(loops[outers[o]].area);
                if (outerArea > std::abs(loops[h].area) && inside(loops[outers[o]].polygon, loops[h].polygon[0]) && (owner < 0 || outerArea < std::abs(loops[outers[(size_t) owner]].area))) owner = (int) o;
            }
            if (owner >= 0) holesOf[(size_t) owner].push_back(h);
            else { outers.push_back(h); holesOf.emplace_back(); }   // a stray inner contour is treated as its own shape
        }

        bool first = true;
        for (size_t o = 0; o < outers.size(); ++o)
        {
            TopoDS_Wire outer; std::vector<TopoDS_Wire> inner;
            if (!wireOf(loops[outers[o]], true, outer)) { error = "A letter outline could not be turned into a closed wire."; return false; }
            for (const auto h : holesOf[o]) { TopoDS_Wire w; if (!wireOf(loops[h], false, w)) { error = "A letter counter (hole) could not be turned into a closed wire."; return false; } inner.push_back(w); }
            TopoDS_Face face;
            if (!makeFace(outer, inner, face)) { error = "A letter outline produced invalid geometry. Try another font or a larger height."; return false; }
            const double area = faceArea(face);
            if (!(area > 1e-8)) continue;
            Bnd_Box box; BRepBndLib::Add(face, box); double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1);
            if (first) { result.minX = x0; result.minY = y0; result.maxX = x1; result.maxY = y1; first = false; }
            else { result.minX = std::min(result.minX, x0); result.minY = std::min(result.minY, y0); result.maxX = std::max(result.maxX, x1); result.maxY = std::max(result.maxY, y1); }
            result.area += area; result.faces.push_back(face);
        }
        if (result.faces.empty()) { error = "The text has no printable outlines."; return false; }
        return true;
    }
    catch (const Standard_Failure& failure) { error = juce::String("The font outlines could not be converted: ") + failure.GetMessageString(); return false; }
}

TopoDS_Shape extrudeLetters(const LetterFaces& letters, double below, double above, double inset, juce::String& error)
{
    try
    {
        TopoDS_Compound compound; BRep_Builder builder; builder.MakeCompound(compound);
        int made = 0;
        for (const auto& original : letters.faces)
        {
            TopoDS_Face face = original;
            if (inset > 1e-9)
            {
                face = insetFace(original, inset);
                if (face.IsNull()) { error = "The clearance is larger than half of the thinnest letter stroke. Reduce the clearance or increase the text height."; return {}; }
            }
            gp_Trsf down; down.SetTranslation(gp_Vec(0, 0, -below));
            const auto base = BRepBuilderAPI_Transform(face, down, true).Shape();
            BRepPrimAPI_MakePrism prism(base, gp_Vec(0, 0, below + above));
            if (!prism.IsDone() || prism.Shape().IsNull()) { error = "A letter could not be extruded."; return {}; }
            builder.Add(compound, prism.Shape()); ++made;
        }
        if (made == 0) { error = "The text has no printable outlines."; return {}; }
        return compound;
    }
    catch (const Standard_Failure& failure) { error = juce::String("The lettering could not be extruded: ") + failure.GetMessageString(); return {}; }
}
}
