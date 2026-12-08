#include "CadDrawing.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepLib.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_Algo.hxx>
#include <HLRBRep_HLRToShape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <cmath>
#include <limits>

namespace djehuti::cad
{
namespace
{
struct Polyline { std::vector<gp_XY> points; bool closed = false; bool outer = false; juce::String style; };   // style: outline, visible, hidden
struct Sheet    { juce::String name; std::vector<Polyline> lines; double minX = 0, minY = 0, maxX = 0, maxY = 0; };

juce::var fail(const juce::String& message)
{
    auto* o = new juce::DynamicObject(); o->setProperty("ok", false); o->setProperty("error", message); return juce::var(o);
}

const CadFeature* resolveSolid(const CadDocument& doc, const juce::String& key, juce::String& error)
{
    const CadFeature* found = doc.find(key);
    if (found == nullptr)
        if (const auto* i = doc.mechanicsData().findInstance(key)) found = doc.find(i->featureId);
    if (found == nullptr)
    {
        std::vector<const CadFeature*> named;
        for (const auto& f : doc.features()) if (f.type != "sketch" && !f.shape.IsNull() && f.name == key) named.push_back(&f);
        if (named.size() > 1) { error = "More than one body is named " + key + "; give its id."; return nullptr; }
        if (!named.empty()) found = named.front();
    }
    if (found == nullptr || found->type == "sketch" || found->shape.IsNull()) { error = "Unknown solid body: " + key; return nullptr; }
    return found;
}

// Points along one edge in order, deflection in mm; reversed when the edge runs backwards in its wire.
std::vector<gp_Pnt> edgePoints(const TopoDS_Edge& edge, bool reversed, double deflection)
{
    std::vector<gp_Pnt> pts;
    BRepAdaptor_Curve curve(edge);
    const double a = curve.FirstParameter(), b = curve.LastParameter();
    GCPnts_QuasiUniformDeflection d(curve, deflection, a, b);
    if (d.IsDone() && d.NbPoints() >= 2) for (int i = 1; i <= d.NbPoints(); ++i) pts.push_back(d.Value(i));
    else { pts.push_back(curve.Value(a)); pts.push_back(curve.Value(b)); }
    if (reversed) std::reverse(pts.begin(), pts.end());
    return pts;
}

void grow(Sheet& s)
{
    s.minX = s.minY = std::numeric_limits<double>::max(); s.maxX = s.maxY = -std::numeric_limits<double>::max();
    for (const auto& l : s.lines) for (const auto& p : l.points)
    { s.minX = std::min(s.minX, p.X()); s.minY = std::min(s.minY, p.Y()); s.maxX = std::max(s.maxX, p.X()); s.maxY = std::max(s.maxY, p.Y()); }
    if (s.lines.empty()) s.minX = s.minY = s.maxX = s.maxY = 0;
}

double signedArea(const std::vector<gp_XY>& p)
{
    double a = 0; for (size_t i = 0; i < p.size(); ++i) { const auto& u = p[i]; const auto& v = p[(i + 1) % p.size()]; a += u.X() * v.Y() - v.X() * u.Y(); }
    return a / 2;
}
double length(const Polyline& l)
{
    double d = 0; for (size_t i = 1; i < l.points.size(); ++i) d += (l.points[i] - l.points[i - 1]).Modulus();
    if (l.closed && l.points.size() > 2) d += (l.points.front() - l.points.back()).Modulus();
    return d;
}

bool findFace(const CadFeature& f, const juce::var& args, TopoDS_Face& face, juce::String& error)
{
    if (args.hasProperty("face") && args["face"].toString().isNotEmpty())
    {
        const auto token = args["face"].toString();
        std::vector<TopoDS_Shape> matches;
        for (const auto& [candidate, tokens] : f.faceOrigins) if (tokens.contains(token)) matches.push_back(candidate);
        if (matches.empty()) { error = "Face " + token + " does not exist on " + f.name + " (see cad_list_faces)."; return false; }
        if (matches.size() > 1) { error = "Face " + token + " of " + f.name + " is split into " + juce::String((int) matches.size()) + " faces; give faceIndex."; return false; }
        for (TopExp_Explorer ex(f.shape, TopAbs_FACE); ex.More(); ex.Next())
            if (ex.Current().IsSame(matches.front())) { face = TopoDS::Face(ex.Current()); return true; }
        error = "Face " + token + " is not present in " + f.name + "."; return false;
    }
    if (!args.hasProperty("faceIndex")) { error = "Give face (a persistent face name) or faceIndex (from cad_list_faces)."; return false; }
    const int wanted = (int) args["faceIndex"]; int index = -1;
    for (TopExp_Explorer ex(f.shape, TopAbs_FACE); ex.More(); ex.Next())
        if (++index == wanted) { face = TopoDS::Face(ex.Current()); return true; }
    error = "Face " + juce::String(wanted) + " does not exist on " + f.name + "."; return false;
}

bool faceSheet(const CadFeature& f, const juce::var& args, double deflection, Sheet& sheet, juce::var& frame, juce::String& error)
{
    TopoDS_Face face;
    if (!findFace(f, args, face, error)) return false;
    BRepAdaptor_Surface surface(face, true);
    if (surface.GetType() != GeomAbs_Plane) { error = "That face is not planar, so it has no flat outline."; return false; }
    const gp_Ax3 ax = surface.Plane().Position();
    gp_Dir n = ax.Direction(); if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
    // Up on the sheet is world +Z for any face that is not horizontal (a wall reads the way it stands); a horizontal face
    // keeps world +Y up (plan view, or seen from below for a downward face). x is right-handed with the normal towards the viewer.
    const gp_Dir worldUp = std::abs(n.Z()) < 0.9 ? gp_Dir(0, 0, 1) : gp_Dir(0, 1, 0);
    gp_Vec yv = gp_Vec(worldUp) - gp_Vec(n) * gp_Vec(n).Dot(gp_Vec(worldUp));
    gp_Dir y(yv);
    gp_Dir x = y.Crossed(n);
    const bool mirror = (bool) args.getProperty("mirror", false);
    if (mirror) x.Reverse();                // seen from inside the body
    const gp_Pnt o = ax.Location();
    const auto toUv = [&](const gp_Pnt& p) { const gp_Vec v(o, p); return gp_XY(v.Dot(gp_Vec(x)), v.Dot(gp_Vec(y))); };
    const TopoDS_Wire outerWire = BRepTools::OuterWire(face);
    for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next())
    {
        Polyline line; line.closed = true; line.style = "outline"; line.outer = w.Current().IsSame(outerWire);
        for (BRepTools_WireExplorer e(TopoDS::Wire(w.Current()), face); e.More(); e.Next())
            for (const auto& p : edgePoints(e.Current(), e.Orientation() == TopAbs_REVERSED, deflection))
            {
                const auto uv = toUv(p);
                if (line.points.empty() || (line.points.back() - uv).Modulus() > 1e-6) line.points.push_back(uv);
            }
        if (line.points.size() > 2 && (line.points.front() - line.points.back()).Modulus() < 1e-6) line.points.pop_back();
        if (line.points.size() >= 3) sheet.lines.push_back(std::move(line));
    }
    if (sheet.lines.empty()) { error = "The face has no boundary to draw."; return false; }
    grow(sheet);
    auto* fr = new juce::DynamicObject();
    fr->setProperty("origin", juce::Array<juce::var> { o.X() + x.X() * sheet.minX + y.X() * sheet.minY, o.Y() + x.Y() * sheet.minX + y.Y() * sheet.minY, o.Z() + x.Z() * sheet.minX + y.Z() * sheet.minY });
    fr->setProperty("u", juce::Array<juce::var> { x.X(), x.Y(), x.Z() }); fr->setProperty("v", juce::Array<juce::var> { y.X(), y.Y(), y.Z() });
    fr->setProperty("normal", juce::Array<juce::var> { n.X(), n.Y(), n.Z() }); fr->setProperty("mirror", mirror);
    frame = juce::var(fr);
    return true;
}

bool viewAxes(const juce::String& name, gp_Ax2& ax)
{
    const gp_Pnt o(0, 0, 0);
    if (name == "front")       ax = gp_Ax2(o, gp_Dir(0, -1, 0), gp_Dir(1, 0, 0));
    else if (name == "back")   ax = gp_Ax2(o, gp_Dir(0, 1, 0), gp_Dir(-1, 0, 0));
    else if (name == "top")    ax = gp_Ax2(o, gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    else if (name == "bottom") ax = gp_Ax2(o, gp_Dir(0, 0, -1), gp_Dir(1, 0, 0));
    else if (name == "right")  ax = gp_Ax2(o, gp_Dir(1, 0, 0), gp_Dir(0, 1, 0));
    else if (name == "left")   ax = gp_Ax2(o, gp_Dir(-1, 0, 0), gp_Dir(0, -1, 0));
    else if (name == "iso")    ax = gp_Ax2(o, gp_Dir(1, -1, 1), gp_Dir(1, 1, 0));
    else return false;
    return true;
}

void addEdges(const TopoDS_Shape& compound, const juce::String& style, double deflection, Sheet& sheet)
{
    if (compound.IsNull()) return;
    TopoDS_Shape shape = compound;
    BRepLib::BuildCurves3d(shape);
    for (TopExp_Explorer e(shape, TopAbs_EDGE); e.More(); e.Next())
    {
        Polyline line; line.style = style;
        for (const auto& p : edgePoints(TopoDS::Edge(e.Current()), false, deflection)) line.points.emplace_back(p.X(), p.Y());
        if (line.points.size() >= 2) sheet.lines.push_back(std::move(line));
    }
}

bool viewSheet(const CadFeature& f, const juce::String& name, bool hidden, double deflection, Sheet& sheet, juce::String& error)
{
    gp_Ax2 ax;
    if (!viewAxes(name, ax)) { error = "Unknown view " + name + ": use front, back, top, bottom, left, right or iso."; return false; }
    Handle(HLRBRep_Algo) algo = new HLRBRep_Algo();
    algo->Add(f.shape);
    algo->Projector(HLRAlgo_Projector(ax));
    algo->Update();
    algo->Hide();
    HLRBRep_HLRToShape result(algo);
    sheet.name = name;
    addEdges(result.VCompound(), "visible", deflection, sheet);
    addEdges(result.OutLineVCompound(), "visible", deflection, sheet);
    addEdges(result.Rg1LineVCompound(), "visible", deflection, sheet);
    if (hidden) { addEdges(result.HCompound(), "hidden", deflection, sheet); addEdges(result.OutLineHCompound(), "hidden", deflection, sheet); }
    if (sheet.lines.empty()) { error = "The " + name + " view has no edges."; return false; }
    grow(sheet);
    return true;
}

juce::String num(double v) { return juce::String(v, 3); }

// One SVG in millimetres: sheets side by side, a margin round them, optional caption under each and a label.
juce::String svgFor(const std::vector<Sheet>& sheets, double margin, double strokeMm, bool fillFace, const juce::String& label, bool captions, double& widthMm, double& heightMm)
{
    const double gap = 12.0, captionH = captions ? 6.0 : 0.0, labelH = label.isNotEmpty() ? 7.0 : 0.0;
    double w = margin, h = 0;
    for (const auto& s : sheets) { w += (s.maxX - s.minX) + gap; h = std::max(h, s.maxY - s.minY); }
    w += margin - gap; widthMm = std::max(w, 1.0); heightMm = h + 2 * margin + captionH + labelH;
    juce::String svg;
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << num(widthMm) << "mm\" height=\"" << num(heightMm) << "mm\" viewBox=\"0 0 "
        << num(widthMm) << " " << num(heightMm) << "\">\n"
        << "  <!-- DjehutiCAD drawing at 1:1, units mm. Print at 100% (actual size). -->\n"
        << "  <style>.outline{fill:" << (fillFace ? "#f2efe8" : "none") << ";fill-rule:evenodd;stroke:#000;stroke-width:" << num(strokeMm) << ";stroke-linejoin:round}"
        << ".visible{fill:none;stroke:#000;stroke-width:" << num(strokeMm) << ";stroke-linecap:round}"
        << ".hidden{fill:none;stroke:#555;stroke-width:" << num(strokeMm * 0.6) << ";stroke-dasharray:1.5,1}"
        << ".caption{font-family:sans-serif;font-size:3.5px;fill:#222}</style>\n";
    double x0 = margin;
    for (const auto& s : sheets)
    {
        const double sw = s.maxX - s.minX, sh = s.maxY - s.minY, top = margin + (h - sh);
        const auto px = [&](const gp_XY& p) { return num(x0 + p.X() - s.minX) + "," + num(top + (s.maxY - p.Y())); };
        svg << "  <g id=\"" << (s.name.isNotEmpty() ? s.name : juce::String("face")) << "\">\n";
        juce::String closedPath;
        for (const auto& l : s.lines)
        {
            if (l.closed)
            {
                closedPath << "M" << px(l.points.front());
                for (size_t i = 1; i < l.points.size(); ++i) closedPath << " L" << px(l.points[i]);
                closedPath << " Z ";
                continue;
            }
            svg << "    <polyline class=\"" << l.style << "\" points=\"";
            for (size_t i = 0; i < l.points.size(); ++i) svg << (i ? " " : "") << px(l.points[i]);
            svg << "\"/>\n";
        }
        if (closedPath.isNotEmpty()) svg << "    <path class=\"outline\" d=\"" << closedPath.trimEnd() << "\"/>\n";
        if (captions && s.name.isNotEmpty())
            svg << "    <text class=\"caption\" x=\"" << num(x0) << "\" y=\"" << num(margin + h + 5.0) << "\">" << s.name.toUpperCase() << "  "
                << juce::String(sw, 1) << " x " << juce::String(sh, 1) << " mm</text>\n";
        svg << "  </g>\n";
        x0 += sw + gap;
    }
    if (label.isNotEmpty())
        svg << "  <text class=\"caption\" x=\"" << num(margin) << "\" y=\"" << num(heightMm - 2.5) << "\">" << label.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;") << "</text>\n";
    svg << "</svg>\n";
    return svg;
}

juce::var linesVar(const Sheet& s, bool withPoints)
{
    juce::Array<juce::var> list;
    for (const auto& l : s.lines)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("style", l.style); o->setProperty("closed", l.closed);
        if (l.closed) { o->setProperty("outer", l.outer); o->setProperty("areaMm2", std::abs(signedArea(l.points))); }
        o->setProperty("lengthMm", length(l));
        if (withPoints)
        {
            juce::Array<juce::var> pts;
            for (const auto& p : l.points) pts.add(juce::Array<juce::var> { std::round((p.X() - s.minX) * 1e4) / 1e4, std::round((p.Y() - s.minY) * 1e4) / 1e4 });
            o->setProperty("points", pts);
        }
        list.add(juce::var(o));
    }
    return list;
}

bool writeSvg(const juce::var& args, const juce::String& svg, juce::DynamicObject& reply, juce::String& error)
{
    const auto path = args.getProperty("path", "").toString();
    if (path.isEmpty()) { reply.setProperty("svg", svg); return true; }
    if (!juce::File::isAbsolutePath(path) || !path.endsWithIgnoreCase(".svg")) { error = "path must be an absolute .svg file path."; return false; }
    const juce::File file(path);
    if (file.existsAsFile() && !(bool) args.getProperty("overwrite", false)) { error = "The file exists; pass overwrite true to replace it."; return false; }
    if (!file.getParentDirectory().createDirectory() || !file.replaceWithText(svg)) { error = "Could not write " + path; return false; }
    reply.setProperty("file", file.getFullPathName());
    return true;
}
}

juce::var drawingCommand(const CadCommandService& service, const juce::var& args)
{
    const auto& doc = service.document();
    const auto action = args.getProperty("action", "").toString();
    juce::String error;
    const auto* f = resolveSolid(doc, args.getProperty("feature", "").toString(), error);
    if (f == nullptr) return fail(error);
    const double deflection = juce::jlimit(0.001, 1.0, (double) args.getProperty("deflectionMm", 0.01));
    const double margin = juce::jlimit(0.0, 100.0, (double) args.getProperty("marginMm", action == "face" ? 2.0 : 10.0));
    const double stroke = juce::jlimit(0.01, 2.0, (double) args.getProperty("strokeMm", 0.2));
    const auto label = args.getProperty("label", "").toString();
    auto reply = std::make_unique<juce::DynamicObject>();
    reply->setProperty("ok", true); reply->setProperty("feature", f->id); reply->setProperty("name", f->name); reply->setProperty("units", "mm");
    std::vector<Sheet> sheets;
    try
    {
        if (action == "face")
        {
            Sheet s; juce::var frame;
            if (!faceSheet(*f, args, deflection, s, frame, error)) return fail(error);
            sheets.push_back(s);
            reply->setProperty("widthMm", s.maxX - s.minX); reply->setProperty("heightMm", s.maxY - s.minY);
            double area = 0; int holes = 0;
            for (const auto& l : s.lines) { area += (l.outer ? 1 : -1) * std::abs(signedArea(l.points)); if (!l.outer) ++holes; }
            reply->setProperty("areaMm2", area); reply->setProperty("holes", holes); reply->setProperty("frame", frame);
            reply->setProperty("loops", linesVar(s, (bool) args.getProperty("includeGeometry", true)));
        }
        else if (action == "view")
        {
            juce::StringArray names;
            if (args["views"].isArray()) for (const auto& v : *args["views"].getArray()) names.add(v.toString());
            else names.add(args.getProperty("view", "front").toString());
            if (names.isEmpty() || names.size() > 7) return fail("Give view or views (1 to 7 of front, back, top, bottom, left, right, iso).");
            juce::Array<juce::var> list;
            for (const auto& n : names)
            {
                Sheet s;
                if (!viewSheet(*f, n, (bool) args.getProperty("hidden", false), deflection, s, error)) return fail(error);
                auto* o = new juce::DynamicObject(); o->setProperty("view", n); o->setProperty("widthMm", s.maxX - s.minX); o->setProperty("heightMm", s.maxY - s.minY);
                o->setProperty("edges", (int) s.lines.size());
                if ((bool) args.getProperty("includeGeometry", false)) o->setProperty("lines", linesVar(s, true));
                list.add(juce::var(o)); sheets.push_back(s);
            }
            reply->setProperty("views", list);
        }
        else return fail("action is face or view.");
    }
    catch (const Standard_Failure& e) { return fail(juce::String("The drawing failed in the geometry kernel: ") + e.GetMessageString()); }
    double w = 0, h = 0;
    const auto svg = svgFor(sheets, margin, stroke, action == "face" && (bool) args.getProperty("fill", false), label, action == "view", w, h);
    reply->setProperty("sheetWidthMm", w); reply->setProperty("sheetHeightMm", h);
    if (!writeSvg(args, svg, *reply, error)) return fail(error);
    return juce::var(reply.release());
}

bool writePartDrawing(const CadCommandService& service, const juce::String& featureId, const juce::File& file, juce::String& error)
{
    auto* a = new juce::DynamicObject();
    a->setProperty("action", "view"); a->setProperty("feature", featureId);
    a->setProperty("views", juce::Array<juce::var> { "front", "top", "right" }); a->setProperty("hidden", true);
    a->setProperty("path", file.getFullPathName()); a->setProperty("overwrite", true);
    if (const auto* f = service.document().find(featureId)) a->setProperty("label", f->name + " - front, top, right - 1:1 mm");
    const auto result = drawingCommand(service, juce::var(a));
    if (!(bool) result.getProperty("ok", false)) { error = result.getProperty("error", "The drawing failed.").toString(); return false; }
    return true;
}
}
