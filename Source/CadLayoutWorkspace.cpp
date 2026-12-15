#include "CadLayoutWorkspace.h"
#include "CadFloatingToolbar.h"
#include "CadExport.h"
#include "CadExportMesh.h"

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Bnd_Box.hxx>

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

using namespace djehuti::cad;

namespace
{
const juce::Colour kBack(0xff171b20), kPanel(0xff1d2329), kLine(0xff2f3a44), kText(0xffd7dde3), kDim(0xff8b97a3), kError(0xffff8a80), kGood(0xff8fd19e), kAccent(0xffffd34d);
constexpr juce::uint32 kDefaultPartColour = 0xff2e9ec7;   // the viewport's default body colour
constexpr juce::uint64 kLayoutDocumentInstance = 0x4c41594f55540001ull;   // "LAYOUT": not a CAD document instance
const juce::String kPartPrefix = "part:", kPlatePrefix = "plate:", kFramePrefix = "frame:", kZonePrefix = "zone:", kTabPrefix = "tab:", kLabelPrefix = "label:", kTabTextPrefix = "tabtext:", kRimPrefix = "rim:", kGridPrefix = "grid";   // grid1: .. grid4: (tier)
constexpr float kRim = 6.0f, kRimTop = -0.4f, kBodyBottom = -3.4f;   // the plate body around the printable surface (surface top is z = 0)

void addBox(CadMesh& mesh, float x0, float y0, float z0, float x1, float y1, float z1)
{
    const auto face = [&](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, std::array<float, 3> d, std::array<float, 3> n)
    {
        const auto base = (std::uint32_t) (mesh.vertices.size() / 6);
        for (const auto& p : { a, b, c, d }) { for (float v : p) mesh.vertices.push_back(v); for (float v : n) mesh.vertices.push_back(v); }
        for (auto i : { 0u, 1u, 2u, 0u, 2u, 3u }) mesh.indices.push_back(base + i);
    };
    face({ x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 });
    face({ x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y0, z0 }, { 0, 0, -1 });
    face({ x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 }, { 1, 0, 0 });
    face({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 });
    face({ x0, y1, z0 }, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { 0, 1, 0 });
    face({ x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 });
}

CadMesh boxMesh(const juce::String& id, float x0, float y0, float z0, float x1, float y1, float z1)
{
    CadMesh mesh; mesh.featureId = id; addBox(mesh, x0, y0, z0, x1, y1, z1);
    return mesh;
}

// A flat upward-facing rectangle (the printed grid lines: they have no thickness worth modelling).
void addQuad(CadMesh& mesh, float x0, float y0, float x1, float y1, float z)
{
    const auto base = (std::uint32_t) (mesh.vertices.size() / 6);
    for (const auto& p : { std::array<float, 2> { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }) mesh.vertices.insert(mesh.vertices.end(), { p[0], p[1], z, 0.0f, 0.0f, 1.0f });
    for (auto i : { 0u, 1u, 2u, 0u, 2u, 3u }) mesh.indices.push_back(base + i);
}

// A plain stroke font for the lettering engraved on the plate (the tab text and the rim numbers). Each glyph is a list of strokes, four digits
// each (x1 y1 x2 y2) on a 4 x 6 grid; the strokes become thin flat quads, so the lettering is plate geometry like the grid.
const char* glyphStrokes(juce::juce_wchar c)
{
    switch (c)
    {
        case 'A': return "0004" "0426" "2644" "4440" "0343";
        case 'B': return "0006" "0636" "3645" "4544" "4433" "0333" "3342" "4241" "4130" "3000";
        case 'C': return "4536" "3616" "1605" "0501" "0110" "1030" "3041";
        case 'D': return "0006" "0626" "2644" "4442" "4220" "2000";
        case 'E': return "4606" "0600" "0040" "0333";
        case 'F': return "4606" "0600" "0333";
        case 'G': return "4536" "3616" "1605" "0501" "0110" "1030" "3041" "4143" "4323";
        case 'H': return "0006" "4046" "0343";
        case 'I': return "1636" "2620" "1030";
        case 'J': return "4641" "4130" "3010" "1001";
        case 'K': return "0006" "4603" "0340";
        case 'L': return "0600" "0040";
        case 'M': return "0006" "0623" "2346" "4640";
        case 'N': return "0006" "0640" "4046";
        case 'O': case '0': return "1030" "3041" "4145" "4536" "3616" "1605" "0501" "0110";
        case 'P': return "0006" "0636" "3645" "4544" "4433" "3303";
        case 'Q': return "1030" "3041" "4145" "4536" "3616" "1605" "0501" "0110" "2240";
        case 'R': return "0006" "0636" "3645" "4544" "4433" "3303" "2340";
        case 'S': return "4536" "3616" "1605" "0504" "0413" "1333" "3342" "4241" "4130" "3010" "1001";
        case 'T': return "0646" "2620";
        case 'U': return "0601" "0110" "1030" "3041" "4146";
        case 'V': return "0620" "2046";
        case 'W': return "0610" "1023" "2330" "3046";
        case 'X': return "0046" "0640";
        case 'Y': return "0623" "4623" "2320";
        case 'Z': return "0646" "4600" "0040";
        case '1': return "1526" "2620" "1030";
        case '2': return "0516" "1636" "3645" "4544" "4400" "0040";
        case '3': return "0516" "1636" "3645" "4544" "4433" "3313" "3342" "4241" "4130" "3010" "1001";
        case '4': return "3036" "3602" "0242";
        case '5': return "4606" "0603" "0333" "3342" "4241" "4130" "3000";
        case '6': return "3616" "1605" "0501" "0110" "1030" "3041" "4142" "4233" "3303";
        case '7': return "0646" "4610";
        case '8': return "1030" "3041" "4145" "4536" "3616" "1605" "0501" "0110" "0343";
        case '9': return "4313" "1304" "0405" "0516" "1636" "3645" "4541" "4130" "3010";
        case '-': case 0x2014: return "0343";
        default: return "";
    }
}

float textWidth(const juce::String& text, float unit) { return text.isEmpty() ? 0.0f : ((float) text.length() * 5.5f - 1.5f) * unit; }

// Engraves `text` as flat strokes at height z. Text space is (u along the reading direction, v up); toWorld places it on the plate.
void addText(CadMesh& mesh, const juce::String& text, float unit, float thickness, float z, float startU, float baseV, const std::function<std::array<float, 2>(float, float)>& toWorld)
{
    float pen = startU;
    for (auto c : text)
    {
        const char* strokes = glyphStrokes(c);
        for (int i = 0; strokes[i] != 0 && strokes[i + 1] != 0 && strokes[i + 2] != 0 && strokes[i + 3] != 0; i += 4)
        {
            float ax = pen + (float) (strokes[i] - '0') * unit, ay = baseV + (float) (strokes[i + 1] - '0') * unit, bx = pen + (float) (strokes[i + 2] - '0') * unit, by = baseV + (float) (strokes[i + 3] - '0') * unit;
            float dx = bx - ax, dy = by - ay; const float n = std::sqrt(dx * dx + dy * dy); if (n < 1e-4f) continue;
            dx /= n; dy /= n; const float h = thickness * 0.5f;
            ax -= dx * h; ay -= dy * h; bx += dx * h; by += dy * h;   // extend the ends so strokes join without gaps
            const float nx = -dy * h, ny = dx * h;
            const auto base = (std::uint32_t) (mesh.vertices.size() / 6);
            for (const auto& p : { toWorld(ax - nx, ay - ny), toWorld(bx - nx, by - ny), toWorld(bx + nx, by + ny), toWorld(ax + nx, ay + ny) }) mesh.vertices.insert(mesh.vertices.end(), { p[0], p[1], z, 0.0f, 0.0f, 1.0f });
            for (auto k : { 0u, 1u, 2u, 0u, 2u, 3u }) mesh.indices.push_back(base + k);
        }
        pen += 5.5f * unit;
    }
}

// The identification tab: a small tab on the +X side of the plate body, with a label face on top. World coordinates of a plate whose origin is (x0, y0).
struct TabGeometry { float bodyX0, bodyX1, bodyY0, bodyY1, labelX0, labelX1, labelY0, labelY1, bodyTop, labelTop; };
TabGeometry tabGeometry(float x0, float y0, float width, float depth)
{
    const float length = juce::jmin(depth, juce::jlimit(60.0f, 170.0f, depth * 0.66f)), centre = y0 + depth * 0.5f, x1 = x0 + width;
    return { x1 + kRim - 1.0f, x1 + kRim + 17.0f, centre - length * 0.5f, centre + length * 0.5f, x1 + kRim + 3.0f, x1 + kRim + 15.0f, centre - length * 0.5f + 4.0f, centre + length * 0.5f - 4.0f, -0.9f, -0.75f };
}

// The colour of the printing surface as it looks in the viewport (before lighting), from the surface's name.
juce::Colour surfaceTint(const mfg::BuildSurface* surface)
{
    constexpr float kDarken = 0.14f;   // the printing surface is about 12% darker than before, so the printed grid stands out
    if (surface == nullptr) return juce::Colour(0xff6f757c).darker(kDarken);
    const auto name = surface->name.toLowerCase();
    if (name.contains("textured")) return juce::Colour(0xff6c675c).darker(kDarken);
    if (name.contains("smooth")) return juce::Colour(0xff8c7d52).darker(kDarken);
    if (name.contains("cool")) return juce::Colour(0xff7e8993).darker(kDarken);
    if (name.contains("engineering")) return juce::Colour(0xff636a72).darker(kDarken);
    if (name.contains("high temp")) return juce::Colour(0xff70665c).darker(kDarken);
    return juce::Colour(0xff6f757c).darker(kDarken);
}

// "PLATE 01 - TEXTURED PEI": the plate's number and its chosen surface, which is what the identification tab shows.
juce::String plateDesignation(size_t index, const mfg::BuildSurface* surface)
{
    auto name = surface != nullptr ? surface->name.trim() : juce::String();
    if (name.containsIgnoreCase("PEI") && name.endsWithIgnoreCase(" plate")) name = name.dropLastCharacters(6);   // "Textured PEI Plate" reads TEXTURED PEI; "Engineering Plate" keeps PLATE
    return "PLATE " + juce::String((int) index + 1).paddedLeft('0', 2) + " " + juce::String::charToString((juce::juce_wchar) 0x2014) + " " + (name.isNotEmpty() ? name.toUpperCase() : juce::String("SURFACE NOT SET"));
}

std::array<float, 16> columnMajor(const gp_Trsf& t, double dx, double dy)
{
    std::array<float, 16> m {};
    for (int r = 0; r < 3; ++r) { for (int c = 0; c < 3; ++c) m[(size_t) (c * 4 + r)] = (float) t.Value(r + 1, c + 1); }
    m[12] = (float) (t.Value(1, 4) + dx); m[13] = (float) (t.Value(2, 4) + dy); m[14] = (float) t.Value(3, 4); m[15] = 1.0f;
    return m;
}

juce::TextButton* styled(juce::TextButton& b, const juce::String& tip) { b.setTooltip(tip); return &b; }

// The surfaces offered for a printer: the maker's own, then the project's custom ones.
std::vector<mfg::BuildSurface> surfaceChoices(const mfg::Layout& layout, const mfg::PrinterProfile& printer)
{
    auto choices = mfg::builtInSurfaces(printer);
    choices.insert(choices.end(), layout.customSurfaces.begin(), layout.customSurfaces.end());
    return choices;
}
}

//==============================================================================
// Names and counts of the plates, drawn over the 3-D scene where the plates are, with the active plate outlined.
// The scrolling column behind the property inspector: it draws the thin rules under the section titles and the colour swatch.
class CadLayoutWorkspace::InspectorContent final : public juce::Component
{
public:
    explicit InspectorContent(CadLayoutWorkspace& o) : owner(o) {}
    std::vector<juce::Rectangle<int>> rules; juce::Rectangle<int> swatch;
    void paint(juce::Graphics& g) override
    {
        g.setColour(kLine); for (const auto& r : rules) g.fillRect(r);
        if (!swatch.isEmpty())
        {
            const auto partId = owner.selectedPartId();
            if (partId.isNotEmpty()) { g.setColour(owner.effectiveColour(partId)); g.fillRoundedRectangle(swatch.toFloat(), 4.0f); }
            g.setColour(juce::Colours::white.withAlpha(0.55f)); g.drawRoundedRectangle(swatch.toFloat(), 4.0f, 1.0f);
        }
    }
private:
    CadLayoutWorkspace& owner;
};

class CadLayoutWorkspace::Overlay final : public juce::Component
{
public:
    explicit Overlay(CadLayoutWorkspace& o) : owner(o) { setInterceptsMouseClicks(false, false); }
    void paint(juce::Graphics& g) override
    {
        const auto* printer = owner.printer();
        if (printer == nullptr) return;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            const auto origin = owner.plateOrigin((int) k);
            const bool active = owner.current.plates[k].id == owner.activePlate;
            const std::array<std::array<float, 3>, 4> corners { { { (float) origin.first, (float) origin.second, 0.0f }, { (float) (origin.first + printer->bedWidthMm), (float) origin.second, 0.0f },
                                                                   { (float) (origin.first + printer->bedWidthMm), (float) (origin.second + printer->bedDepthMm), 0.0f }, { (float) origin.first, (float) (origin.second + printer->bedDepthMm), 0.0f } } };
            juce::Point<float> s[4]; bool ok = true;
            for (int i = 0; i < 4; ++i) ok = ok && owner.view.worldToScreen(corners[(size_t) i], s[i]);
            if (!ok) continue;
            if (active) { juce::Path p; p.startNewSubPath(s[0]); for (int i = 1; i < 4; ++i) p.lineTo(s[i]); p.closeSubPath(); g.setColour(kAccent.withAlpha(0.9f)); g.strokePath(p, juce::PathStrokeType(2.0f)); }
            int count = 0, bad = 0;
            for (const auto& item : owner.current.items) if (item.plateId == owner.current.plates[k].id) { ++count; const auto f = owner.issues.find(item.id); if (f != owner.issues.end() && f->second != 0) ++bad; }
            const auto text = owner.current.plates[k].name + "  (" + juce::String(count) + ")" + (bad > 0 ? "   ! " + juce::String(bad) : juce::String());
            const juce::Point<float> anchor { juce::jmin(s[0].x, s[3].x), juce::jmax(s[0].y, s[1].y) + 16.0f };
            const auto box = juce::Rectangle<float>(anchor.x, anchor.y, (float) juce::jmax(60, (int) g.getCurrentFont().getStringWidth(text) + 16), 20.0f);
            g.setColour(juce::Colour(0xd0151d24)); g.fillRoundedRectangle(box, 4.0f);
            g.setColour(bad > 0 ? kError : active ? kAccent : kText); g.setFont(13.0f); g.drawText(text, box.toNearestInt(), juce::Justification::centred);
        }
        g.setColour(juce::Colour(0xff8fa4ad)); g.setFont(12.0f);
        g.drawFittedText("Drag a part to move it | selected part: arrows move along X, Y, Z and rings turn about X, Y, Z | P places on the plate, PgUp/PgDn raise or lower | R turns 90 deg about Z | Del, Ctrl+D, A | drag empty space to orbit, wheel zooms",
                         10, 26, getWidth() - 20, 18, juce::Justification::left, 1);
    }
private:
    CadLayoutWorkspace& owner;
};

//==============================================================================
// The workspace toolbar, in DjehutiCAD's own style: the icon buttons of the CAD toolbars (CadFloatingToolbar::Icon) in grouped panels.
// Every icon drives an existing command (the button it stands for is kept, hidden, as the command); nothing here has its own logic.
class CadLayoutWorkspace::Toolbar final : public juce::Component
{
public:
    explicit Toolbar(CadLayoutWorkspace& o) : owner(o) {}
    void addGroup() { groups.emplace_back(); }
    // "Name (shortcut): what it does". A description that already begins with the name (most of them do) is used as it is.
    static juce::String tipFor(const juce::String& label, const juce::String& description)
    {
        const auto words = [](const juce::String& s) { juce::StringArray w; w.addTokens(s.replaceCharacters("():,", "    "), " ", ""); w.removeEmptyStrings(); return w; };
        const auto a = words(label), b = words(description);
        const int common = juce::jmin(2, juce::jmin(a.size(), b.size()));
        bool same = common > 0; for (int i = 0; i < common; ++i) same = same && a[i].equalsIgnoreCase(b[i]);
        return same ? description : label + ": " + description;
    }
    void addCommand(const juce::String& key, const juce::String& label, juce::TextButton& source)
    {
        auto item = makeIcon(key, tipFor(label, source.getTooltip()));
        item.source = &source; auto* icon = item.icon.get();
        icon->onClick = [&source] { if (source.isEnabled() && source.onClick) source.onClick(); };
        add(std::move(item));
    }
    void addToggle(const juce::String& key, const juce::String& label, const juce::String& tip, std::function<void()> click, std::function<bool()> active)
    {
        auto item = makeIcon(key, tipFor(label, tip));
        item.active = std::move(active); item.icon->onClick = std::move(click);
        add(std::move(item));
    }
    void addCombo(juce::ComboBox& box, int width)
    {
        Item item; item.component = &box; item.width = width; addAndMakeVisible(box);
        add(std::move(item));
    }
    // Lays the groups out in rows no wider than `width`; returns the height they need.
    int arrange(int width, bool place)
    {
        int x = kPad, y = kPad, rowStart = kPad;
        for (auto& group : groups)
        {
            int w = 2 * kInset; for (auto& item : group.items) w += item.width + kGap; w -= kGap;
            if (x > rowStart && x + w > width - kPad) { x = rowStart; y += kRow + kGap; }
            group.bounds = { x, y, w, kRow };
            if (place)
            {
                int ix = x + kInset;
                for (auto& item : group.items) { auto* c = item.icon != nullptr ? static_cast<juce::Component*>(item.icon.get()) : item.component; c->setBounds(ix, y + (kRow - (item.icon != nullptr ? kIcon : 26)) / 2, item.width, item.icon != nullptr ? kIcon : 26); ix += item.width + kGap; }
            }
            x += w + kSeparation;
        }
        return y + kRow + kPad;
    }
    int heightFor(int width) { return arrange(juce::jmax(200, width), false); }
    void refresh()
    {
        for (auto& group : groups) for (auto& item : group.items)
            if (item.icon != nullptr) { item.icon->setEnabled(item.source == nullptr || item.source->isEnabled()); item.icon->setToggleState(item.active != nullptr && item.active(), juce::dontSendNotification); }
    }
    juce::StringArray keys() const { juce::StringArray k; for (const auto& g : groups) for (const auto& i : g.items) if (i.icon != nullptr) k.add(i.icon->getName()); return k; }
    juce::Component* icon(const juce::String& key)
    {
        for (auto& group : groups) for (auto& item : group.items) if (item.icon != nullptr && item.icon->getName() == key) return item.icon.get();
        return nullptr;
    }
    void resized() override { arrange(getWidth(), true); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff141b21)); g.setColour(juce::Colour(0xff2f3a44)); g.drawHorizontalLine(getHeight() - 1, 0.0f, (float) getWidth());
        for (const auto& group : groups) { g.setColour(juce::Colour(0xff19262e)); g.fillRoundedRectangle(group.bounds.toFloat(), 5.0f); g.setColour(juce::Colour(0xff2f4350)); g.drawRoundedRectangle(group.bounds.toFloat().reduced(0.5f), 5.0f, 1.0f); }
    }
private:
    static constexpr int kPad = 6, kInset = 4, kGap = 3, kSeparation = 8, kIcon = 30, kRow = 38;
    struct Item { std::unique_ptr<CadFloatingToolbar::Icon> icon; juce::Component* component = nullptr; juce::TextButton* source = nullptr; std::function<bool()> active; int width = kIcon; };
    struct Group { std::vector<Item> items; juce::Rectangle<int> bounds; };
    Item makeIcon(const juce::String& key, const juce::String& tip)
    {
        Item item; item.icon = std::make_unique<CadFloatingToolbar::Icon>(key); item.icon->setTooltip(tip); item.icon->setTitle(tip.upToFirstOccurrenceOf(":", false, false));
        addAndMakeVisible(*item.icon); return item;
    }
    void add(Item item) { if (groups.empty()) groups.emplace_back(); groups.back().items.push_back(std::move(item)); }
    CadLayoutWorkspace& owner;
    std::vector<Group> groups;
};

// A row of plate chips under the scene: click to select, double-click to focus, wheel to scroll many plates.
class CadLayoutWorkspace::PlateStrip final : public juce::Component
{
public:
    explicit PlateStrip(CadLayoutWorkspace& o) : owner(o) {}
    void paint(juce::Graphics& g) override
    {
        g.fillAll(kPanel);
        int x = 8 - scroll;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            const auto& plate = owner.current.plates[k];
            const bool active = plate.id == owner.activePlate;
            int count = 0, bad = 0; for (const auto& i : owner.current.items) if (i.plateId == plate.id) { ++count; const auto f = owner.issues.find(i.id); if (f != owner.issues.end() && f->second != 0) ++bad; }
            const auto text = plate.name + " - " + juce::String(count);
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(text) + 20);
            const juce::Rectangle<float> r((float) x, 4.0f, (float) w, (float) getHeight() - 8.0f);
            g.setColour(active ? juce::Colour(0xff3a4a2a) : juce::Colour(0xff252d35)); g.fillRoundedRectangle(r, 5.0f);
            g.setColour(bad > 0 ? kError : active ? kAccent : kLine); g.drawRoundedRectangle(r, 5.0f, active || bad > 0 ? 2.0f : 1.0f);
            g.setColour(kText); g.setFont(13.0f); g.drawText(text, r.toNearestInt(), juce::Justification::centred);
            x += w + 6;
        }
        total = x + scroll;
    }
    void mouseDown(const juce::MouseEvent& e) override { pick(e.position, e.getNumberOfClicks() > 1, e.mods.isPopupMenu()); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { scroll = juce::jlimit(0, juce::jmax(0, total - getWidth()), scroll - (int) (w.deltaY * 200.0f) - (int) (w.deltaX * 200.0f)); repaint(); }
    void reveal(int index)
    {
        int x = 8;
        for (int k = 0; k < (int) owner.current.plates.size(); ++k)
        {
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(owner.current.plates[(size_t) k].name + " - 00") + 20);
            if (k == index) { if (x - scroll < 0) scroll = x - 8; else if (x + w - scroll > getWidth()) scroll = x + w - getWidth() + 8; scroll = juce::jmax(0, scroll); repaint(); return; }
            x += w + 6;
        }
    }
private:
    void pick(juce::Point<float> p, bool focus, bool popup)
    {
        int x = 8 - scroll;
        for (size_t k = 0; k < owner.current.plates.size(); ++k)
        {
            int count = 0; for (const auto& i : owner.current.items) if (i.plateId == owner.current.plates[k].id) ++count;
            const int w = juce::jmax(80, (int) juce::Font(13.0f).getStringWidth(owner.current.plates[k].name + " - " + juce::String(count)) + 20);
            if (p.x >= x && p.x < x + w)
            {
                owner.activePlate = owner.current.plates[k].id; owner.selected.clear();
                owner.updateControls(); owner.updateColours(); owner.updateGizmo();
                if (popup) owner.contextMenu(kPlatePrefix + owner.activePlate, localPointToGlobal(p.roundToInt()));
                else if (focus || true) owner.focusPlate((int) k);
                repaint(); return;
            }
            x += w + 6;
        }
    }
    CadLayoutWorkspace& owner;
    int scroll = 0, total = 0;
};

class CadLayoutWorkspace::PartsModel final : public juce::ListBoxModel
{
public:
    explicit PartsModel(CadLayoutWorkspace& o) : owner(o) {}
    int getNumRows() override { return (int) owner.current.parts.size(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) owner.current.parts.size()) return;
        const auto& part = owner.current.parts[(size_t) row];
        if (selected) g.fillAll(juce::Colour(0xff2b3a47));
        g.setColour(owner.effectiveColour(part.partId)); g.fillRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(0.5f)); g.drawRoundedRectangle(4.0f, 4.0f, 16.0f, (float) h - 8.0f, 3.0f, 1.0f);
        const auto g2 = owner.geometry.find(part.partId);
        g.setColour(g2 == owner.geometry.end() ? kError : kText); g.setFont(13.0f);
        g.drawText(owner.partName(part.partId), 28, 0, w - 28 - 134, h, juce::Justification::centredLeft, true);
        g.setColour(kDim); g.setFont(12.0f);
        g.drawText(g2 != owner.geometry.end() ? g2->second.materialName : juce::String(), w - 128, 0, 76, h, juce::Justification::centredRight, true);
        g.setColour(kText); g.setFont(13.0f); g.drawText("x " + juce::String(owner.current.quantity(part.partId)), w - 52, 0, 46, h, juce::Justification::centredRight);
    }
    juce::String getTooltipForRow(int row) override
    {
        if (row < 0 || row >= (int) owner.current.parts.size()) return {};
        const auto& id = owner.current.parts[(size_t) row].partId;
        for (const auto& s : owner.sourceStatesCache) if ((s.resolvedId == id || s.id == id) && s.message.isNotEmpty()) return s.message;
        for (const auto& p : owner.problemsCache) if (p.id == id) return p.message;
        const auto g = owner.geometry.find(id); return g != owner.geometry.end() ? "CAD body " + id + " (" + g->second.name + ")" : "CAD body " + id;
    }
    void selectedRowsChanged(int row) override
    {
        if (owner.updating) return;
        owner.selectPartRows(owner.partsList.getSelectedRows());
    }
private:
    CadLayoutWorkspace& owner;
};

class CadLayoutWorkspace::PlatesModel final : public juce::ListBoxModel
{
public:
    explicit PlatesModel(CadLayoutWorkspace& o) : owner(o) {}
    int getNumRows() override { return (int) owner.current.plates.size(); }
    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= (int) owner.current.plates.size()) return;
        const auto& plate = owner.current.plates[(size_t) row];
        if (selected) g.fillAll(juce::Colour(0xff2b3a47));
        int count = 0; for (const auto& i : owner.current.items) if (i.plateId == plate.id) ++count;
        g.setColour(kText); g.setFont(13.0f); g.drawText(plate.name, 8, 0, w - 70, h, juce::Justification::centredLeft, true);
        g.setColour(kDim); g.drawText(juce::String(count) + (count == 1 ? " part" : " parts"), w - 70, 0, 62, h, juce::Justification::centredRight);
    }
    void selectedRowsChanged(int row) override
    {
        if (owner.updating || row < 0 || row >= (int) owner.current.plates.size()) return;
        owner.activePlate = owner.current.plates[(size_t) row].id; owner.selected.clear();
        owner.updateControls(); owner.updateColours(); owner.updateGizmo(); owner.focusPlate(row);
    }
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && row >= 0 && row < (int) owner.current.plates.size()) { owner.activePlate = owner.current.plates[(size_t) row].id; owner.contextMenu(kPlatePrefix + owner.activePlate, e.getScreenPosition()); }
    }
private:
    CadLayoutWorkspace& owner;
};

//==============================================================================
CadLayoutWorkspace::CadLayoutWorkspace(std::shared_ptr<CadCommandService> serviceIn) : service(std::move(serviceIn)), catalog(mfg::PrinterCatalog::defaultUserFile())
{
    buildUi();
    view.setObjectDragEnabled(true);
    if (view.guideEnabled("floor")) view.toggleGuide("floor");   // the plates are the floor here
    view.setPoseSource([this] { return pose; });
    view.onFrameRequested = [this] { wake(); };
    view.onObjectPressed = [this](const juce::String& id, const juce::ModifierKeys& mods) { return pressed(id, mods); };
    view.onObjectDragged = [this](const juce::String&, const std::array<float, 3>& delta, bool finished) { dragged(delta, finished); };
    view.onObjectContext = [this](const juce::String& id, juce::Point<int> screen) { contextMenu(id, screen); return true; };
    view.onManipulated = [this](const Viewport3D::Manipulation& m) { return manipulated(m); };
    view.onWorkspaceKey = [this](const juce::KeyPress& key) { return handleKey(key); };
    view.setTitle("Manufacturing Layout");
    partsList.setMultipleSelectionEnabled(true);
    syncFromDocument(true);
    startTimerHz(60);
}

CadLayoutWorkspace::~CadLayoutWorkspace() { stopTimer(); if (keyHost != nullptr) keyHost->removeKeyListener(this); }

// Keyboard focus is often outside the viewport (a list, a button, nothing at all) and JUCE then delivers keys to the window's
// top-level component. Listening there lets the history and editing keys work wherever focus is while this tab is showing.
void CadLayoutWorkspace::parentHierarchyChanged()
{
    auto* top = getTopLevelComponent();
    if (top == this) top = nullptr;
    if (top == keyHost.getComponent()) return;
    if (keyHost != nullptr) keyHost->removeKeyListener(this);
    keyHost = top;
    if (keyHost != nullptr) keyHost->addKeyListener(this);
}

namespace
{
bool textFieldHasFocus()
{
    auto* focus = juce::Component::getCurrentlyFocusedComponent();
    return focus != nullptr && (dynamic_cast<juce::TextEditor*>(focus) != nullptr || focus->findParentComponentOfClass<juce::TextEditor>() != nullptr);
}
}

bool CadLayoutWorkspace::keyPressed(const juce::KeyPress& key) { return !textFieldHasFocus() && handleKey(key); }

bool CadLayoutWorkspace::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    if (!isShowing() || textFieldHasFocus()) return false;
    auto* focus = juce::Component::getCurrentlyFocusedComponent();
    const bool inside = focus != nullptr && (focus == this || isParentOf(focus));
    const auto mods = key.getModifiers();
    // Undo and redo work wherever focus is while this tab is showing; the single-letter and Delete keys only with focus here.
    return (inside || (mods.isCommandDown() && !mods.isAltDown())) && handleKey(key);
}

void CadLayoutWorkspace::visibilityChanged() { if (isShowing()) { wake(); syncFromDocument(false); } }

void CadLayoutWorkspace::wake() { idleTicks = 0; if (!fastFrames) { fastFrames = true; startTimerHz(60); } }

void CadLayoutWorkspace::timerCallback()
{
    if (!isShowing()) return;
    syncFromDocument(false);
    if (gridKey() != lastGridKey) regenerateScene();   // zoom crossed a detail threshold, or a plate scrolled into view
    const bool published = view.prepareFrame(0.0f, ++frameSerial);
    const auto invalidations = (std::uint64_t) view.overlayInvalidations();
    if (invalidations != shownOverlay) { shownOverlay = invalidations; if (overlay != nullptr) overlay->repaint(); }
    if (published) wake();
    else if (fastFrames && ++idleTicks >= 60) { fastFrames = false; startTimerHz(10); }
}

void CadLayoutWorkspace::paint(juce::Graphics& g)
{
    g.fillAll(kBack);
}

//==============================================================================
void CadLayoutWorkspace::buildUi()
{
    partsModel = std::make_unique<PartsModel>(*this); platesModel = std::make_unique<PlatesModel>(*this);
    partsList.setModel(partsModel.get()); platesList.setModel(platesModel.get());
    for (auto* l : { &partsList, &platesList }) { l->setRowHeight(24); l->setColour(juce::ListBox::backgroundColourId, juce::Colour(0xff10151a)); addAndMakeVisible(*l); }
    addAndMakeVisible(view);
    overlay = std::make_unique<Overlay>(*this); addAndMakeVisible(*overlay);
    strip = std::make_unique<PlateStrip>(*this); addAndMakeVisible(*strip);

    for (auto* l : { &partTitle, &itemTitle, &colourTitle, &plateTitle, &exportTitle, &spacingLabel, &snapLabel, &qtyLabel }) { l->setColour(juce::Label::textColourId, kDim); l->setFont(juce::Font(13.0f, juce::Font::bold)); addAndMakeVisible(*l); }
    partTitle.setText("Parts and quantities", juce::dontSendNotification); itemTitle.setText("Selected part", juce::dontSendNotification); colourTitle.setText("Colour (material is separate)", juce::dontSendNotification);
    plateTitle.setText("Plates", juce::dontSendNotification); exportTitle.setText("Bambu Studio project", juce::dontSendNotification); spacingLabel.setText("Spacing mm", juce::dontSendNotification); snapLabel.setText("Snap mm", juce::dontSendNotification); qtyLabel.setText("Quantity", juce::dontSendNotification);
    nameLabel.setText("Name", juce::dontSendNotification); nameLabel.setColour(juce::Label::textColourId, kDim); nameLabel.setFont(juce::Font(13.0f, juce::Font::bold)); addAndMakeVisible(nameLabel);
    for (auto* l : { &printerNote, &status }) { l->setColour(juce::Label::textColourId, kText); l->setJustificationType(juce::Justification::topLeft); addAndMakeVisible(*l); }
    printerNote.setFont(juce::Font(12.0f)); status.setFont(juce::Font(13.0f));
    // The quantity is typed directly (Return or leaving the field applies it); the + and - buttons step it. With several component types
    // selected, the field is empty when their quantities differ, a typed number applies to every selected type and the buttons add or subtract one each.
    qtyValue.setInputRestrictions(3, "0123456789"); qtyValue.setJustification(juce::Justification::centred); qtyValue.setTextToShowWhenEmpty("mixed", kDim);
    qtyValue.onReturnKey = [this] { applyQuantityText(); }; qtyValue.onFocusLost = [this] { if (!updating) applyQuantityText(); };
    qtyValue.onEscapeKey = [this] { updateControls(); };
    qtyValue.setTooltip("Number of copies of the selected components (0 to 999). Type a number and press Return."); addAndMakeVisible(qtyValue);
    partNameEdit.setTextToShowWhenEmpty("Manufacturing name", kDim); partNameEdit.onReturnKey = [this] { applyPartName(); }; partNameEdit.onFocusLost = [this] { if (!updating) applyPartName(); };
    partNameEdit.onEscapeKey = [this] { updateControls(); };
    partNameEdit.setTooltip("Name used in this layout and in the exported project. The CAD feature keeps its own name; clear the field to show it again."); addAndMakeVisible(partNameEdit);

    for (const auto& p : catalog.all()) printerBox.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : " (custom)"), (int) (&p - catalog.all().data()) + 1);
    printerBox.setTooltip("The printer whose build plate, height and restricted areas the layout follows.");
    printerBox.onChange = [this]
    {
        const int index = printerBox.getSelectedId() - 1;
        if (updating || index < 0 || index >= (int) catalog.all().size()) return;
        const auto id = catalog.all()[(size_t) index].id;
        edit([id](Layout& l, juce::String&) { l.printerId = id; return true; });
    };
    const char* names[] = { "Black", "White", "Grey", "Red", "Orange", "Yellow", "Green", "Blue", "Purple", "Pink", "Brown", "Metallic blue", "Silver", "Natural", "Signal red" };
    namedColours.addItem("Named colour...", 1000); for (int i = 0; i < (int) std::size(names); ++i) namedColours.addItem(names[i], i + 1);
    namedColours.onChange = [this] { juce::uint32 argb = 0; if (!updating && namedColours.getSelectedId() != 1000 && mfg::colourFromText(namedColours.getText(), argb)) setOverride(argb); };
    addAndMakeVisible(namedColours);
    colourHex.setTextToShowWhenEmpty("#RRGGBB", kDim); colourHex.onReturnKey = [this] { applyColourText(); }; colourHex.onFocusLost = [this] { if (!updating) applyColourText(); };
    colourHex.setTooltip("Manufacturing colour as #RRGGBB or a colour name. Leave it to use the colour of the CAD part."); addAndMakeVisible(colourHex);
    for (auto* e : { &poseX, &poseY, &poseZ, &poseRot, &rotXField, &rotYField }) { e->setInputRestrictions(9, "-0123456789."); e->setJustification(juce::Justification::centredLeft); addAndMakeVisible(*e); }
    for (auto* e : { &poseX, &poseY, &poseZ }) e->onReturnKey = [this] { applyPose(); };
    for (auto* e : { &poseRot, &rotXField, &rotYField }) e->onReturnKey = [this] { applyRotation(); };
    poseX.setTooltip("X position: the centre of the part's footprint, measured from the plate's left edge. Press Return to apply."); poseY.setTooltip("Y position: the centre of the part's footprint, measured from the plate's front edge. Press Return to apply.");
    poseZ.setTooltip("Z position: the height of the part's lowest point above the plate surface. 0 rests on the plate; more raises it for a supported print. Press Return to apply.");
    rotXField.setTooltip("Rotation about the plate's X axis (degrees). Orientation is turned about X first, then Y, then Z, about fixed plate axes. Press Return to apply."); rotYField.setTooltip("Rotation about the plate's Y axis (degrees), after X. Press Return to apply.");
    poseRot.setTooltip("Rotation about the plate's vertical Z axis (degrees), after X and Y. Press Return to apply.");
    plateName.onReturnKey = [this] { const auto name = plateName.getText(); edit([this, name](Layout& l, juce::String& e) { return mfg::renamePlate(l, activePlate, name, e); }); };
    plateName.setTooltip("Rename the active plate (press Return)."); addAndMakeVisible(plateName);
    for (auto* e : { &spacing, &snap }) { e->setInputRestrictions(6, "0123456789."); addAndMakeVisible(*e); }
    const auto settingsEdited = [this]
    {
        if (updating) return;
        // Typed in the display unit; an untouched field (still showing the rounded stored value) changes nothing.
        const double s = spacing.getText().trim() == mfg::formatNumber(current.spacingMm, current) ? current.spacingMm : mfg::fromDisplay(spacing.getText().getDoubleValue(), current);
        const double n = snap.getText().trim() == mfg::formatNumber(current.snapMm, current) ? current.snapMm : mfg::fromDisplay(snap.getText().getDoubleValue(), current);
        if (std::abs(s - current.spacingMm) < 1e-9 && std::abs(n - current.snapMm) < 1e-9) return;
        edit([s, n](Layout& l, juce::String& e) { if (s < 0.0 || s > 100.0 || n <= 0.0 || n > 100.0) { e = "Spacing must be 0 to 100 mm and snap more than 0 up to 100 mm."; return false; } l.spacingMm = s; l.snapMm = n; return true; });
    };
    spacing.onReturnKey = settingsEdited; spacing.onFocusLost = settingsEdited; snap.onReturnKey = settingsEdited; snap.onFocusLost = settingsEdited;
    spacing.setTooltip("Minimum gap between parts when arranging."); snap.setTooltip("Grid used by snapping and by dragging.");
    // Build surface of the active plate, display units, and the two viewport aids. All of them are saved in the layout (undoable).
    surfaceBox.setTooltip("The physical printing surface on the active plate (textured PEI, engineering plate, your own). The printer profile still owns the machine size.");
    surfaceBox.onChange = [this]
    {
        if (updating) return;
        const auto* p = printer(); if (p == nullptr) return;
        const auto choices = surfaceChoices(current, *p); const int index = surfaceBox.getSelectedId() - 2;
        const juce::String id = index >= 0 && index < (int) choices.size() ? choices[(size_t) index].id : juce::String(), plate = activePlate;
        edit([&](Layout& l, juce::String& e) { return mfg::setPlateSurface(l, plate, id, *p, e); });
    };
    surfaceLabel.setText("Surface", juce::dontSendNotification); surfaceLabel.setColour(juce::Label::textColourId, kDim); surfaceLabel.setFont(juce::Font(13.0f, juce::Font::bold)); addAndMakeVisible(surfaceLabel);
    customSurfaceButton.setTooltip("Define your own build surface (name, maker, coating, bed temperature, usable size) and use it on the active plate."); customSurfaceButton.onClick = [this] { editSurfaceDialog(); }; addAndMakeVisible(customSurfaceButton);
    allSurfacesButton.setTooltip("Use the active plate's surface on every plate."); addAndMakeVisible(allSurfacesButton);
    allSurfacesButton.onClick = [this]
    {
        const auto* source = current.findPlate(activePlate); const auto* p = printer(); if (source == nullptr || p == nullptr) return;
        const auto id = source->surfaceId;
        edit([&](Layout& l, juce::String& e) { for (const auto& plate : l.plates) if (!mfg::setPlateSurface(l, plate.id, id, *p, e)) return false; return true; });
    };
    unitBox.addItem("Millimetres", 1); unitBox.addItem("Inches", 2);
    unitBox.setTooltip("Units shown and typed in this workspace. Positions are stored and exported in millimetres either way.");
    unitBox.onChange = [this] { if (updating) return; const juce::String unit = unitBox.getSelectedId() == 2 ? "in" : "mm"; edit([unit](Layout& l, juce::String& e) { return mfg::setDisplayUnit(l, unit, e); }); };
    addAndMakeVisible(unitBox);
    gridToggle.setTooltip("Plate grid: shows or hides the graph-paper grid printed on the build plates, with coordinate labels on their rims. A view aid; it is not exported.");
    cardToggle.setTooltip("Plate tab: shows or hides the identification tab on the side of each build plate (plate number and surface). A view aid; it is not exported.");
    gridToggle.onClick = [this] { if (!updating) { const bool on = gridToggle.getToggleState(); edit([on](Layout& l, juce::String&) { l.showGrid = on; return true; }); } };
    cardToggle.onClick = [this] { if (!updating) { const bool on = cardToggle.getToggleState(); edit([on](Layout& l, juce::String&) { l.showCards = on; return true; }); } };
    snapToggle.setToggleState(true, juce::dontSendNotification); snapToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(snapToggle);
    snapToggle.setTooltip("Snap: when on, dropped and nudged parts snap to the snap grid (set its size in the left panel). Click to turn it on or off.");
    bambuToggle.setToggleState(true, juce::dontSendNotification); bambuToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(bambuToggle);
    bambuToggle.setTooltip("On: also write plates, instances and filament numbers for Bambu Studio. Off: a standard 3MF.");
    filaments.setTextToShowWhenEmpty("PETG - Standard = 1; TPU 95A = 2 external", kDim);
    filaments.setTooltip("Which filament number each CAD material prints with: the position of that filament in your slicer project's filament list. Leave a material out and it takes the next free number, in the order shown below. Nothing is guessed from AMS slots. Add \"external\" after a number for an external spool. Press Return to keep the map with the layout.");
    filaments.onReturnKey = [this] { commitFilamentMap(); }; filaments.onFocusLost = [this] { commitFilamentMap(); };
    addAndMakeVisible(filaments);

    const auto add = [this](juce::TextButton& b, const juce::String& tip, std::function<void()> fn) { styled(b, tip); b.onClick = std::move(fn); addAndMakeVisible(b); };
    add(arrangeAllButton, "Arrange all (A): place every copy automatically on the plates. Each copy keeps its orientation and height.", [this] { arrangeAll(false); });
    add(arrangeFreeButton, "Arrange free parts: place only the copies that are outside a plate or overlapping; the rest stay where they are.", [this] { arrangeAll(true); });
    add(alignButton, "Align the selected parts on one plate.", [this] { alignMenu(); });
    add(distributeButton, "Give three or more selected parts equal gaps.", [this] { distributeMenu(); });
    add(gridButton, "Lay the selected parts (or the active plate) out in rows and columns.", [this] { if (const auto* p = printer()) edit([this, p](Layout& l, juce::String& e) { return mfg::gridArrange(l, geometry, selectionOrPlate(l), *p, e); }); });
    add(snapNowButton, "Snap the selected parts (or the active plate) to the snap grid.", [this] { edit([this](Layout& l, juce::String& e) { return mfg::snapItems(l, selectionOrPlate(l), e); }); });
    add(copyButton, "Duplicate (Ctrl+D): add a copy of each selected part with the same orientation and height.", [this] { duplicateSelected(); });
    add(deleteButton, "Delete (Del): remove the selected copies from the layout. The CAD model is untouched.", [this] { deleteSelected(); });
    add(rotateButton, "Rotate 90 degrees about Z (R; Shift+R turns the other way). Use the inspector or the rings for X and Y.", [this] { turnSelected(90.0); });
    add(allPlatesButton, "All plates: frame every plate in the view.", [this] { showAllPlates(); });
    add(focusButton, "Focus plate (F): frame the active plate.", [this] { focusPlate(current.plateIndex(activePlate)); });
    add(topButton, "Top view: look straight down on the plates.", [this] { view.setStandardView("top"); });
    add(isoButton, "Isometric view: look at the plates from an angle, from the front-left and above.", [this] { view.setStandardView("isometric"); });
    add(updateButton, "Update from Model: re-read the CAD bodies, follow a source that was edited into a new body, and bring in new finished bodies (unless you chose the sources yourself). Quantities, orientation and positions are kept; a missing source is reported, never dropped silently.", [this] { syncFromDocument(true); });
    add(sourcesButton, "Choose which CAD bodies are manufactured. Finished bodies are told apart from intermediate ones (inputs of other features) and hidden ones.", [this] { chooseSources(); });
    add(flipButton, "Turn the selected parts over (180 degrees about X), for example to print a hollow part open end down. Applies to every copy and never changes the CAD model.", [this] { flipSelectedParts(); });
    add(addPartsButton, "Put back one copy of every part that has none (after deleting copies), and bring in new CAD parts. Set the quantity afterwards.", [this] { restoreParts(); });
    add(undoButton, "Undo (Ctrl+Z): reverse the last layout change. Layout changes share the document history.", [this] { undoRedo(false); });
    add(redoButton, "Redo (Ctrl+Y or Ctrl+Shift+Z): reapply the change you undid.", [this] { undoRedo(true); });
    add(exportButton, "Write the layout as a Bambu Studio project (3MF).", [this] { chooseExport(); });
    add(profileButton, "Save a custom printer profile based on the selected printer.", [this] { editProfile(); });
    add(addPlateButton, "Add an empty plate.", [this] { edit([this](Layout& l, juce::String&) { activePlate = mfg::addPlate(l); return true; }); });
    add(duplicatePlateButton, "Copy the active plate with its parts.", [this] { edit([this](Layout& l, juce::String& e) { const auto id = mfg::duplicatePlate(l, activePlate, e); if (id.isEmpty()) return false; activePlate = id; return true; }); });
    add(removePlateButton, "Remove the active plate; its parts move to another plate.", [this]
    {
        juce::String to; for (const auto& p : current.plates) if (p.id != activePlate) { to = p.id; break; }
        edit([this, to](Layout& l, juce::String& e) { return mfg::removePlate(l, activePlate, to, e); });
    });
    add(qtyMinus, "One copy fewer.", [this] { applyQuantity(-1); }); add(qtyPlus, "One copy more.", [this] { applyQuantity(1); });
    add(applyPositionButton, "Apply the typed X, Y and Z position to the selected copy. Raising a part is not undone by turning it: nothing is pushed back onto the plate unless you use Place on plate.", [this] { applyPose(); });
    add(revertPoseButton, "Discard what you typed and show the copy's current position and rotation again.", [this] { updateControls(); });
    add(placePanelButton, "Place on plate (P): lower the selected copies until their lowest point touches the plate surface. Their orientation and X, Y position are kept.", [this] { placeSelectedOnPlate(); });
    add(applyRotationButton, "Apply the typed rotations (degrees) about X, Y and Z. Compound angles are allowed; the order is X, then Y, then Z, about fixed plate axes.", [this] { applyRotation(); });
    add(resetRotationButton, "Reset orientation: turn the selection back to 0, 0, 0 (the CAD model's own orientation).", [this] { resetRotation(); });
    add(flipPanelButton, "Flip over: turn the selection 180 degrees about X, for example to print a hollow part open end down. Applies to every copy of the part.", [this] { flipSelectedParts(); });
    for (auto* b : { &xMinus, &xPlus, &yMinus, &yPlus }) styled(*b, "");
    xMinus.onClick = [this] { turnAbout('x', -90.0); }; xPlus.onClick = [this] { turnAbout('x', 90.0); }; yMinus.onClick = [this] { turnAbout('y', -90.0); }; yPlus.onClick = [this] { turnAbout('y', 90.0); };
    xMinus.setTooltip("Turn 90 degrees the other way about X."); xPlus.setTooltip("Turn 90 degrees about X."); yMinus.setTooltip("Turn 90 degrees the other way about Y."); yPlus.setTooltip("Turn 90 degrees about Y.");
    for (auto* b : { &xMinus, &xPlus, &yMinus, &yPlus }) addAndMakeVisible(*b);
    allCopiesToggle.setToggleState(true, juce::dontSendNotification); allCopiesToggle.setColour(juce::ToggleButton::textColourId, kText); addAndMakeVisible(allCopiesToggle);
    allCopiesToggle.setTooltip("On: a turn or an angle applies to the part itself, so every copy and every future copy shares it. Off: only the selected copies turn.");
    add(placeButton, "Place on plate (P): lower the selected copies until their lowest point touches the plate surface, keeping their orientation and X, Y position.", [this] { placeSelectedOnPlate(); });
    add(resetOrientButton, "Reset orientation: turn the selected copies back to 0, 0, 0.", [this] { resetRotation(); });
    add(turnLeft, "Turn 90 degrees the other way about Z.", [this] { turnAbout('z', -90.0); }); add(turnRight, "Turn 90 degrees about Z.", [this] { turnAbout('z', 90.0); });
    add(pickColourButton, "Open the colour picker for the selected part's manufacturing colour.", [this] { chooseColour(); });
    add(cadColourButton, "Use the colour of the CAD part again.", [this] { setOverride(std::nullopt); });

    // The toolbar. The buttons that stand for its icons keep their behaviour and tooltips but are not shown themselves.
    for (auto* b : { &arrangeAllButton, &arrangeFreeButton, &alignButton, &distributeButton, &gridButton, &snapNowButton, &copyButton, &deleteButton, &rotateButton, &allPlatesButton, &focusButton, &topButton, &isoButton,
                     &updateButton, &sourcesButton, &flipButton, &placeButton, &resetOrientButton, &addPartsButton, &undoButton, &redoButton, &exportButton, &addPlateButton, &duplicatePlateButton, &removePlateButton })
        b->setVisible(false);
    // The property inspector: a scrolling column; every control is labelled, grouped in sections and aligned on one grid (see layoutInspector).
    inspector = std::make_unique<InspectorContent>(*this);
    const auto labelStyle = [](juce::Label& l, const juce::String& text, bool bold) { l.setText(text, juce::dontSendNotification); l.setColour(juce::Label::textColourId, bold ? kDim : kText); l.setFont(juce::Font(bold ? 12.5f : 13.0f, bold ? juce::Font::bold : juce::Font::plain)); l.setMinimumHorizontalScale(0.8f); };
    for (auto* l : { &secPart, &secPosition, &secOrientation, &colourTitle, &exportTitle }) { l->setColour(juce::Label::textColourId, kAccent); l->setFont(juce::Font(13.0f, juce::Font::bold)); }
    secPart.setText("PART", juce::dontSendNotification); secPosition.setText("POSITION", juce::dontSendNotification); secOrientation.setText("ORIENTATION", juce::dontSendNotification);
    colourTitle.setText("APPEARANCE", juce::dontSendNotification); exportTitle.setText("EXPORT PROPERTIES", juce::dontSendNotification);
    labelStyle(lblName, "Manufacturing name", false); labelStyle(lblSource, "CAD source", false); labelStyle(lblQty, "Quantity", false); labelStyle(qtyUnit, "copies", false);
    labelStyle(lblX, "X position", false); labelStyle(lblY, "Y position", false); labelStyle(lblZ, "Z (lowest point)", false); labelStyle(unitX, "mm", false); labelStyle(unitY, "mm", false); labelStyle(unitZ, "mm", false);
    labelStyle(lblRotX, "Rotation about X", false); labelStyle(lblRotY, "Rotation about Y", false); labelStyle(lblRotZ, "Rotation about Z", false); labelStyle(degX, "deg", false); labelStyle(degY, "deg", false); labelStyle(degZ, "deg", false);
    labelStyle(lblColour, "Display colour", false); labelStyle(lblNamed, "Named colour", false); labelStyle(lblFilaments, "Filament map", false);
    for (auto* l : { &unitX, &unitY, &unitZ, &degX, &degY, &degZ, &qtyUnit }) l->setColour(juce::Label::textColourId, kDim);
    for (auto* l : { &sourceNote, &coordNote, &rotationNote, &exportNote }) { l->setColour(juce::Label::textColourId, kDim); l->setFont(juce::Font(12.0f)); l->setJustificationType(juce::Justification::topLeft); l->setMinimumHorizontalScale(1.0f); }
    sourceNote.setColour(juce::Label::textColourId, kText);
    coordNote.setText("Plate coordinates: origin at the plate's front-left corner, X to the right, Y to the back, Z up. X and Y give the centre of the part's footprint; Z is its lowest point above the plate.", juce::dontSendNotification);
    rotationNote.setText("Order: about X, then Y, then Z, on fixed plate axes. With the box ticked, X and Y become the part's own orientation (every copy shares it); Z and position stay per copy.", juce::dontSendNotification);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &secPart, &itemTitle, &lblName, &partNameEdit, &lblSource, &sourceNote, &lblQty, &qtyMinus, &qtyValue, &qtyPlus, &qtyUnit,
            &secPosition, &coordNote, &lblX, &poseX, &unitX, &lblY, &poseY, &unitY, &lblZ, &poseZ, &unitZ, &applyPositionButton, &placePanelButton, &revertPoseButton,
            &secOrientation, &rotationNote, &lblRotX, &rotXField, &degX, &xMinus, &xPlus, &lblRotY, &rotYField, &degY, &yMinus, &yPlus, &lblRotZ, &poseRot, &degZ, &turnLeft, &turnRight, &allCopiesToggle,
            &applyRotationButton, &resetRotationButton, &flipPanelButton,
            &colourTitle, &lblColour, &colourHex, &pickColourButton, &lblNamed, &namedColours, &cadColourButton,
            &exportTitle, &bambuToggle, &lblFilaments, &filaments, &exportNote })
        inspector->addAndMakeVisible(*c);
    inspectorView.setViewedComponent(inspector.get(), false); inspectorView.setScrollBarsShown(true, false); inspectorView.setScrollBarThickness(10); addAndMakeVisible(inspectorView);
    toolbar = std::make_unique<Toolbar>(*this); addAndMakeVisible(*toolbar);
    toolbar->addGroup();   // plate controls
    toolbar->addCombo(printerBox, 170); toolbar->addCombo(surfaceBox, 160);
    toolbar->addCommand("mfgAddPlate", "Add plate", addPlateButton); toolbar->addCommand("mfgDuplicatePlate", "Duplicate plate", duplicatePlateButton); toolbar->addCommand("mfgRemovePlate", "Remove plate", removePlateButton);
    toolbar->addCommand("mfgFocusPlate", "Focus plate", focusButton); toolbar->addCommand("mfgAllPlates", "All plates", allPlatesButton);
    toolbar->addGroup();   // arrangement
    toolbar->addCommand("mfgArrangeAll", "Arrange all", arrangeAllButton); toolbar->addCommand("mfgArrangeFree", "Arrange free parts", arrangeFreeButton); toolbar->addCommand("mfgGridArrange", "Grid arrange", gridButton);
    toolbar->addCommand("mfgAlign", "Align", alignButton); toolbar->addCommand("mfgDistribute", "Distribute", distributeButton); toolbar->addCommand("mfgSnapNow", "Snap to grid", snapNowButton);
    toolbar->addToggle("mfgSnap", "Snap (on/off)", "when on, dropped and nudged parts snap to the snap grid (set the size in the left panel). Click to switch.", [this] { snapToggle.setToggleState(!snapToggle.getToggleState(), juce::dontSendNotification); toolbar->refresh(); }, [this] { return snapToggle.getToggleState(); });
    toolbar->addGroup();   // objects
    toolbar->addCommand("mfgRotate", "Rotate 90 about Z (R)", rotateButton); toolbar->addCommand("mfgPlace", "Place on plate (P)", placeButton); toolbar->addCommand("mfgResetOrient", "Reset orientation", resetOrientButton); toolbar->addCommand("mfgCopy", "Duplicate (Ctrl+D)", copyButton); toolbar->addCommand("mfgDelete", "Delete (Del)", deleteButton);
    toolbar->addCommand("mfgUndo", "Undo (Ctrl+Z)", undoButton); toolbar->addCommand("mfgRedo", "Redo (Ctrl+Y)", redoButton);
    toolbar->addGroup();   // view
    toolbar->addCommand("mfgTop", "Top view", topButton); toolbar->addCommand("mfgIso", "Isometric view", isoButton);
    toolbar->addToggle("mfgGrid", "Plate grid (show/hide)", gridToggle.getTooltip(), [this] { gridToggle.setToggleState(!gridToggle.getToggleState(), juce::dontSendNotification); gridToggle.onClick(); }, [this] { return current.showGrid; });
    toolbar->addToggle("mfgTab", "Plate tab (show/hide)", cardToggle.getTooltip(), [this] { cardToggle.setToggleState(!cardToggle.getToggleState(), juce::dontSendNotification); cardToggle.onClick(); }, [this] { return current.showCards; });
    toolbar->addGroup();   // manufacturing
    toolbar->addCommand("mfgSources", "Sources", sourcesButton); toolbar->addCommand("mfgUpdate", "Update from Model", updateButton); toolbar->addCommand("mfgFlip", "Flip over", flipButton); toolbar->addCommand("mfgAddParts", "Add parts", addPartsButton); toolbar->addCommand("mfgExport", "Export Bambu project", exportButton);
}

void CadLayoutWorkspace::resized()
{
    auto area = getLocalBounds();
    toolbar->setBounds(area.removeFromTop(toolbar->heightFor(area.getWidth())));
    status.setBounds(area.removeFromBottom(40).reduced(8, 2));
    auto left = area.removeFromLeft(262).reduced(6, 4), right = area.removeFromRight(336).reduced(4, 4);

    printerNote.setBounds(left.removeFromTop(70)); profileButton.setBounds(left.removeFromTop(24).removeFromLeft(110)); left.removeFromTop(6);
    auto settings = left.removeFromTop(24); spacingLabel.setBounds(settings.removeFromLeft(74)); spacing.setBounds(settings.removeFromLeft(44)); settings.removeFromLeft(8); snapLabel.setBounds(settings.removeFromLeft(54)); snap.setBounds(settings.removeFromLeft(44)); settings.removeFromLeft(6); snapToggle.setBounds(settings);
    left.removeFromTop(4);
    auto surfaceButtons = left.removeFromTop(24); surfaceLabel.setBounds(surfaceButtons.removeFromLeft(54)); customSurfaceButton.setBounds(surfaceButtons.removeFromLeft(80)); surfaceButtons.removeFromLeft(4); allSurfacesButton.setBounds(surfaceButtons.removeFromLeft(80)); left.removeFromTop(4);
    auto unitRow = left.removeFromTop(24); unitBox.setBounds(unitRow.removeFromLeft(110));
    left.removeFromTop(6);
    partTitle.setBounds(left.removeFromTop(20));
    auto bottomLeft = left.removeFromBottom(176);
    partsList.setBounds(left);
    plateTitle.setBounds(bottomLeft.removeFromTop(20)); platesList.setBounds(bottomLeft.removeFromTop(78)); bottomLeft.removeFromTop(4);
    plateName.setBounds(bottomLeft.removeFromTop(24)); bottomLeft.removeFromTop(4);

    inspectorView.setBounds(right);
    {
        const int width = juce::jmax(220, right.getWidth() - inspectorView.getScrollBarThickness());
        const int needed = layoutInspector(width);
        inspector->setSize(width, juce::jmax(needed, right.getHeight()));
    }

    strip->setBounds(area.removeFromBottom(32));
    view.setBounds(area);
    overlay->setBounds(area);
}

//==============================================================================
const mfg::PrinterProfile* CadLayoutWorkspace::printer() const { return catalog.find(current.printerId); }

std::pair<double, double> CadLayoutWorkspace::plateOrigin(int index) const
{
    const auto* p = printer();
    const int count = juce::jmax(1, (int) current.plates.size()), columns = juce::jmax(1, (int) std::ceil(std::sqrt((double) count))), k = juce::jmax(0, index);
    if (p == nullptr) return { 0.0, 0.0 };
    return { (k % columns) * 1.2 * p->bedWidthMm, -(k / columns) * 1.2 * p->bedDepthMm };   // the slicer's virtual plate grid, rows toward -Y
}

juce::Colour CadLayoutWorkspace::effectiveColour(const juce::String& partId) const
{
    if (const auto preview = colourPreview.find(partId); preview != colourPreview.end()) return juce::Colour(preview->second);
    if (const auto* p = current.findPart(partId); p != nullptr && p->colourOverride.has_value()) return juce::Colour(*p->colourOverride);
    const auto g = geometry.find(partId);
    if (g != geometry.end() && g->second.cadColour.has_value()) return juce::Colour(*g->second.cadColour);
    return juce::Colour(kDefaultPartColour);
}

juce::String CadLayoutWorkspace::partName(const juce::String& partId) const
{
    if (const auto* p = current.findPart(partId); p != nullptr && p->name.isNotEmpty()) return p->name;
    const auto g = geometry.find(partId); return g != geometry.end() ? g->second.name : partId + " (missing)";
}

const mfg::OrientedPart* CadLayoutWorkspace::orientedFor(const mfg::LayoutItem& item) const
{
    const auto g = geometry.find(item.partId); const auto* lp = current.findPart(item.partId);
    if (g == geometry.end() || lp == nullptr) return nullptr;
    const auto r = mfg::rotationOf(*lp, item);
    const auto key = item.partId + "|" + juce::String(r.x, 6) + "|" + juce::String(r.y, 6);
    auto found = orientCache.find(key);
    if (found == orientCache.end()) found = orientCache.emplace(key, mfg::orient(g->second, r.x, r.y)).first;
    return &found->second;
}

const mfg::OrientedPart* CadLayoutWorkspace::orientedFor(const juce::String& partId) const
{
    const auto g = geometry.find(partId); const auto* lp = current.findPart(partId);
    if (g == geometry.end() || lp == nullptr) return nullptr;
    const auto key = partId + "|" + juce::String(lp->orientX) + "|" + juce::String(lp->orientY);
    auto found = orientCache.find(key);
    if (found == orientCache.end()) found = orientCache.emplace(key, mfg::orient(g->second, lp->orientX, lp->orientY)).first;
    return &found->second;
}

juce::Colour CadLayoutWorkspace::displayedColour(const juce::String& drawId) const { return view.baseColourOf(drawId, juce::Colour(0x00000000)); }

juce::Component* CadLayoutWorkspace::overlayComponent() { return overlay.get(); }
juce::Component& CadLayoutWorkspace::inspectorComponent() { return *inspector; }
juce::Component& CadLayoutWorkspace::toolbarComponent() { return *toolbar; }
juce::Component* CadLayoutWorkspace::toolbarIcon(const juce::String& key) { return toolbar != nullptr ? toolbar->icon(key) : nullptr; }

std::array<float, 3> CadLayoutWorkspace::itemCentreWorld(const juce::String& itemId) const
{
    const auto* item = current.findItem(itemId);
    if (item == nullptr) return {};
    const auto origin = plateOrigin(current.plateIndex(item->plateId)); const auto* oriented = orientedFor(*item);
    return { (float) (origin.first + item->x), (float) (origin.second + item->y), oriented != nullptr ? (float) (item->z + 0.5 * (oriented->zMax - oriented->zMin)) : (float) item->z };
}

void CadLayoutWorkspace::showStatus(const juce::String& text, bool error) { status.setText(text, juce::dontSendNotification); status.setColour(juce::Label::textColourId, error ? kError : kText); }

juce::StringArray CadLayoutWorkspace::activeParts() const
{
    juce::StringArray parts;
    for (const auto& id : selected) if (const auto* item = current.findItem(id)) parts.addIfNotAlreadyThere(item->partId);
    if (parts.isEmpty()) for (const auto& id : pickedParts) if (current.findPart(id) != nullptr) parts.addIfNotAlreadyThere(id);
    return parts;
}

juce::String CadLayoutWorkspace::selectedPartId() const
{
    const auto parts = activeParts();
    return parts.isEmpty() ? juce::String() : parts[0];
}

// A choice in the parts list: it selects every copy of those components, and still works for a component that has no copies left.
void CadLayoutWorkspace::selectPartRows(const juce::SparseSet<int>& rows)
{
    juce::StringArray partIds, ids;
    for (int k = 0; k < rows.size(); ++k)
    {
        const int row = rows[k];
        if (row >= 0 && row < (int) current.parts.size()) partIds.add(current.parts[(size_t) row].partId);
    }
    for (const auto& i : current.items) if (partIds.contains(i.partId)) ids.add(i.id);
    selectItems(ids);
    pickedParts = partIds;
    updateControls();
}

//==============================================================================
// Document -> workspace. The document is authoritative; this re-reads it whenever the layout, the CAD model or the colours changed.
void CadLayoutWorkspace::syncFromDocument(bool force)
{
    auto& doc = document();
    const bool geometryChanged = force || doc.revision() != shownDocumentRevision || doc.documentInstance() != shownDocumentInstance;
    const bool layoutChanged = force || doc.manufacturingRevision() != shownLayoutRevision;
    if (!geometryChanged && !layoutChanged) return;
    shownDocumentRevision = doc.revision(); shownDocumentInstance = doc.documentInstance();
    shownLayoutRevision = doc.manufacturingRevision();
    current = doc.manufacturingData().layout;
    if (catalog.find(current.printerId) == nullptr) current.printerId = catalog.find("bambu-p2s") != nullptr ? "bambu-p2s" : catalog.all().front().id;

    // Which CAD bodies feed the layout. The layout stores their ids, never their names. A body that other features consumed (a cut that removed the
    // bottom, a Boolean, a fillet) is followed to what was made from it, in memory, so editing the model does not orphan its layout entries; the new
    // link is stored with the next edit or Update from Model. Nothing is ever dropped silently: what cannot be used is reported.
    juce::StringArray notes; bool relinked = false;
    sourceStatesCache.clear();
    std::vector<juce::String> wanted;
    if (!current.parts.empty())
    {
        std::vector<juce::String> ids; for (const auto& p : current.parts) ids.push_back(p.partId);
        sourceStatesCache = mfg::resolveSources(doc, ids);
        for (const auto& s : sourceStatesCache)
        {
            if (s.state == "replaced") { if (mfg::relinkSource(current, s.id, s.resolvedId)) relinked = true; }
            if (s.message.isNotEmpty()) notes.add(s.message);
        }
        for (const auto& p : current.parts)
        {
            bool usable = true; for (const auto& s : sourceStatesCache) if ((s.resolvedId == p.partId || s.id == p.partId) && (s.state == "missing" || s.state == "notSolid")) usable = false;
            if (usable) wanted.push_back(p.partId);
        }
    }
    else wanted = mfg::defaultSources(doc);

    juce::String key; for (const auto& id : wanted) key << id << ",";
    if (geometryChanged || key != extractedKey)
    {
        extractedKey = key;
        mfg::extractSources(doc, wanted, geometry, problemsCache);
        for (const auto& problem : problemsCache) notes.add(problem.message);
        orientCache.clear(); partMeshes.clear(); scenePartSignature.clear();
        if (geometry.empty() && current.parts.empty())
            showStatus(doc.features().empty() ? juce::String("No parts yet: model solid parts in the CAD workspace, then come back to lay them out.") : juce::String("No finished solid body in the model yet. Use Sources... to choose which bodies to manufacture."), !doc.features().empty());
    }

    bool changed = false;
    if (current.plates.empty() && !geometry.empty())
    {
        // First use: the finished bodies of the model become the layout; the CAD model is untouched.
        // The default is shown but not stored: storing it would be an undoable document command, run by a timer, and any new command ends
        // the Redo history, so every Undo of a CAD edit would lose its Redo. The first edit made here stores the layout.
        current = mfg::createFromParts(geometry, *printer());
    }
    else if (force && !current.plates.empty())
    {
        // Update from Model, asked for by the user, so it may be stored. New finished bodies join the first plate unless the user chose the sources.
        Layout next = current; int joined = 0;
        if (!next.sourcesChosen)
            for (const auto& id : mfg::defaultSources(doc))
                if (next.findPart(id) == nullptr && geometry.count(id) != 0)
                {
                    next.parts.push_back({ id, 0, 0, std::nullopt }); juce::String ignored; mfg::setQuantity(next, id, 1, next.plates.front().id, ignored); ++joined;
                }
        if (joined > 0) { mfg::arrange(next, geometry, *catalog.find(next.printerId), true); notes.add(juce::String(joined) + (joined == 1 ? " new finished body joined" : " new finished bodies joined") + " the layout."); }
        if (joined > 0 || relinked)
        {
            juce::String saveError;
            if (doc.setManufacturingLayout(next, saveError)) { current = next; shownLayoutRevision = doc.manufacturingRevision(); changed = true; }
        }
        else if (next.sourcesChosen)
            for (const auto& s : mfg::listSources(doc)) if (s.kind == "finished" && current.findPart(s.id) == nullptr) { notes.add(s.name + " is a finished body that is not a source part; use Sources... to add it."); }
    }
    if (current.findPlate(activePlate) == nullptr) activePlate = current.plates.empty() ? juce::String() : current.plates.front().id;
    juce::StringArray kept; for (const auto& id : selected) if (current.findItem(id) != nullptr) kept.add(id);
    selected = kept;
    refresh(geometryChanged);
    if (force)
    {
        const bool problem = !problemsCache.empty() || std::any_of(sourceStatesCache.begin(), sourceStatesCache.end(), [](const mfg::SourceState& s) { return s.state != "ok" && s.state != "replaced"; });
        juce::String summary = "Updated from the model: " + juce::String((int) geometry.size()) + (geometry.size() == 1 ? " source part" : " source parts") + ", " + juce::String((int) current.items.size()) + " copies; quantities, orientation and positions kept.";
        if (!notes.isEmpty()) summary += " " + notes.joinIntoString(" ");
        showStatus(summary, problem); (void) changed;
    }
    else if (!notes.isEmpty() && !current.parts.empty()) showStatus(notes.joinIntoString(" "), std::any_of(sourceStatesCache.begin(), sourceStatesCache.end(), [](const mfg::SourceState& s) { return s.state == "missing" || s.state == "notSolid"; }) || !problemsCache.empty());
}

void CadLayoutWorkspace::refresh(bool forceScene)
{
    if (const auto* p = printer()) issues = mfg::evaluate(current, geometry, *p); else issues.clear();
    juce::String plateSig = current.printerId; for (const auto& p : current.plates) plateSig += "|" + p.id;
    if (const auto* p = printer()) plateSig += (current.showCards ? "|tab|" : "|notab|") + juce::String(p->bedWidthMm) + "x" + juce::String(p->bedDepthMm) + "x" + juce::String(p->excluded.size());
    if (const auto* p = printer()) for (size_t k = 0; k < current.plates.size(); ++k) { std::vector<mfg::BuildSurface> storage; plateSig += "|" + plateDesignation(k, mfg::surfaceOf(current, current.plates[k].id, *p, storage)); }   // the tab lettering follows the surface
    juce::String partSig; for (const auto& p : current.parts) partSig += "|" + p.partId;
    const bool wasEmpty = scene == nullptr;
    if (forceScene || wasEmpty || plateSig != scenePlateSignature || partSig != scenePartSignature) { scenePlateSignature = plateSig; scenePartSignature = partSig; rebuildScene(); if (wasEmpty || forceScene) view.requestFit(0); }
    rebuildPose(); updateColours(); updateControls(); updateGizmo(); wake();
}

void CadLayoutWorkspace::rebuildScene()
{
    auto snapshot = std::make_shared<CadRenderSnapshot>();
    snapshot->revision = ++sceneRevision; snapshot->documentInstance = kLayoutDocumentInstance;
    for (const auto& part : current.parts)
    {
        const auto g = geometry.find(part.partId);
        if (g == geometry.end()) continue;
        auto cached = partMeshes.find(part.partId);
        if (cached == partMeshes.end())
        {
            BRepMesh_IncrementalMesh mesher(g->second.shape, 0.1, Standard_False, 0.35, Standard_False);
            exporting::ShadedMesh shaded; juce::String error; CadMesh mesh; mesh.featureId = kPartPrefix + part.partId;
            if (exporting::extractShadedMesh(g->second.shape, shaded, error))
            {
                for (size_t i = 0; i < shaded.points.size(); ++i)
                {
                    mesh.vertices.insert(mesh.vertices.end(), { (float) shaded.points[i].X(), (float) shaded.points[i].Y(), (float) shaded.points[i].Z(), (float) shaded.normals[i].X(), (float) shaded.normals[i].Y(), (float) shaded.normals[i].Z() });
                }
                for (const auto& t : shaded.triangles) mesh.indices.insert(mesh.indices.end(), { t[0], t[1], t[2] });
            }
            cached = partMeshes.emplace(part.partId, std::move(mesh)).first;
        }
        snapshot->meshes.push_back(cached->second);
    }
    strips.clear(); numbers.clear(); tabLabels.clear();
    const auto plan = gridPlan(); lastGridKey = gridKey();
    if (const auto* p = printer())
    {
        const auto steps = mfg::gridSteps(current);
        const int minorPerMajor = (int) std::lround(steps.majorMm / steps.minorMm), minorPerReference = (int) std::lround(steps.referenceMm / steps.minorMm);
        for (size_t k = 0; k < current.plates.size(); ++k)
        {
            const auto o = plateOrigin((int) k); const float W = (float) p->bedWidthMm, D = (float) p->bedDepthMm, x0 = (float) o.first, y0 = (float) o.second, x1 = x0 + W, y1 = y0 + D;
            const auto& id = current.plates[k].id;
            // The plate as an object: a stepped steel body with a rim, the printing surface set 0.4 mm proud of it, and the identification tab at the side.
            CadMesh body; body.featureId = kFramePrefix + id;
            addBox(body, x0 - kRim - 1.0f, y0 - kRim - 1.0f, kBodyBottom, x1 + kRim + 1.0f, y1 + kRim + 1.0f, kBodyBottom + 0.8f);
            addBox(body, x0 - kRim, y0 - kRim, kBodyBottom + 0.8f, x1 + kRim, y1 + kRim, kRimTop);
            snapshot->meshes.push_back(std::move(body));
            snapshot->meshes.push_back(boxMesh(kPlatePrefix + id, x0, y0, kRimTop, x1, y1, 0.0f));
            if (current.showCards)
            {
                const auto t = tabGeometry(x0, y0, W, D);
                snapshot->meshes.push_back(boxMesh(kTabPrefix + id, t.bodyX0, t.bodyY0, kBodyBottom, t.bodyX1, t.bodyY1, t.bodyTop));
                snapshot->meshes.push_back(boxMesh(kLabelPrefix + id, t.labelX0, t.labelY0, t.bodyTop, t.labelX1, t.labelY1, t.labelTop));
                // The lettering is engraved on the label face: it reads along +Y with the tops of the letters toward the plate.
                std::vector<mfg::BuildSurface> storage; const auto text = plateDesignation(k, mfg::surfaceOf(current, id, *p, storage));
                const float length = t.labelY1 - t.labelY0; float unit = 1.0f;
                if (textWidth(text, unit) > length * 0.94f) unit *= length * 0.94f / textWidth(text, unit);
                const float baseX = (t.labelX0 + t.labelX1) * 0.5f + 3.0f * unit, startY = t.labelY0 + (length - textWidth(text, unit)) * 0.5f;
                CadMesh lettering; lettering.featureId = kTabTextPrefix + id;
                addText(lettering, text, unit, juce::jmax(0.6f, 1.0f * unit), t.labelTop + 0.05f, 0.0f, 0.0f, [&](float u, float v) { return std::array<float, 2> { baseX - v, startY + u }; });
                snapshot->meshes.push_back(std::move(lettering)); tabLabels.push_back(text);
            }
            // The graph paper: thin flat strips lying on the surface, in four tiers at slightly different heights so crossings never fight. They are part
            // of the scene, so parts occlude them, and they are clipped to the printable surface. Their width is about the same number of pixels at any zoom.
            const int level = plan[k].first;
            if (level >= 1 && level <= 3)
            {
                const double pxScale = std::pow(2.0, plan[k].second / 2.0), base = level == 3 ? steps.minorMm : level == 2 ? steps.majorMm : steps.referenceMm;
                const double widths[6] { 0.0, 0.8 / pxScale, 1.2 / pxScale, 1.6 / pxScale, 2.4 / pxScale, 2.4 / pxScale };
                const float heights[6] { 0.0f, 0.06f, 0.10f, 0.14f, 0.18f, 0.18f };   // tier 4 is the X axis, tier 5 the Y axis
                CadMesh tiers[6];
                for (int t = 1; t <= 5; ++t) tiers[t].featureId = kGridPrefix + juce::String(t) + ":" + id;
                const auto tierOf = [&](double v)
                {
                    const long n = std::lround(v / steps.minorMm);   // v is always a whole number of minor steps
                    if (n == 0) return 4;
                    if (n % minorPerReference == 0) return 3;
                    if (n % minorPerMajor == 0) return 2;
                    return 1;
                };
                const auto lines = [&](bool vertical, double extent)
                {
                    for (long i = 0; i * base <= extent + 1e-6; ++i)
                    {
                        const double v = (double) i * base; int t = tierOf(v); if (t == 4 && vertical) t = 5;   // the line x = 0 runs along Y
                        const double w = widths[t];
                        const double lo = t >= 4 ? 0.0 : juce::jmax(0.0, v - w * 0.5), hi = t >= 4 ? w : juce::jmin(extent, v + w * 0.5);   // the axes lie inside the plate edge, the rest are clipped to it
                        if (hi <= lo) continue;
                        if (vertical) addQuad(tiers[t], x0 + (float) lo, y0, x0 + (float) hi, y1, heights[t]); else addQuad(tiers[t], x0, y0 + (float) lo, x1, y0 + (float) hi, heights[t]);
                        strips.push_back({ k, vertical, v, t, heights[t] });
                    }
                };
                lines(true, p->bedWidthMm); lines(false, p->bedDepthMm);
                // Ticks and numbers on the bottom and left rims: one per centimetre (per inch in inches) when the grid shows its major lines, per 5 cm when only the reference lines show.
                // The bottom edge counts from the origin to the right, the left edge from the origin upward, and the origin is numbered once (bottom edge).
                CadMesh marks; marks.featureId = kRimPrefix + id;
                const double labelStep = level >= 2 ? steps.majorMm : steps.referenceMm; const float zm = kRimTop + 0.08f, digit = 0.55f, stroke = 0.55f;
                const auto identity = [](float u, float v) { return std::array<float, 2> { u, v }; };
                for (int axis = 0; axis < 2; ++axis)
                    for (long i = 0; i * labelStep <= (axis == 0 ? p->bedWidthMm : p->bedDepthMm) + 1e-6; ++i)
                    {
                        const double v = (double) i * labelStep; const long number = std::lround(v / steps.majorMm); const auto text = juce::String(number);
                        if (axis == 0) { addQuad(marks, x0 + (float) v - 0.2f, y0 - 1.2f, x0 + (float) v + 0.2f, y0, zm); addText(marks, text, digit, stroke, zm, x0 + (float) v - textWidth(text, digit) * 0.5f, y0 - 5.2f, identity); numbers.push_back({ k, true, v, text }); }
                        else if (i > 0) { addQuad(marks, x0 - 1.2f, y0 + (float) v - 0.2f, x0, y0 + (float) v + 0.2f, zm); addText(marks, text, digit, stroke, zm, x0 - 1.5f - textWidth(text, digit), y0 + (float) v - 1.65f, identity); numbers.push_back({ k, false, v, text }); }
                    }
                snapshot->meshes.push_back(std::move(marks));
                for (int t = 1; t <= 5; ++t) if (!tiers[t].indices.empty()) snapshot->meshes.push_back(std::move(tiers[t]));
            }
            for (size_t z = 0; z < p->excluded.size(); ++z)
            {
                const auto& r = p->excluded[z];
                snapshot->meshes.push_back(boxMesh(kZonePrefix + id + ":" + juce::String((int) z), x0 + (float) r.x0, y0 + (float) r.y0, 0.0f, x0 + (float) r.x1, y0 + (float) r.y1, 0.3f));
            }
        }
    }
    scene = snapshot;
    view.setSnapshot(scene);
}

void CadLayoutWorkspace::rebuildPose()
{
    if (scene == nullptr) return;
    auto next = std::make_shared<CadPoseSnapshot>();
    next->serial = ++poseSerial; next->documentInstance = kLayoutDocumentInstance; next->documentRevision = scene->revision;
    for (const auto& part : current.parts) next->instancedFeatures.insert(kPartPrefix + part.partId);
    for (const auto& item : current.items)
    {
        const auto g = geometry.find(item.partId); const auto* lp = current.findPart(item.partId); const int plate = current.plateIndex(item.plateId);
        const auto* oriented = orientedFor(item);
        if (g == geometry.end() || lp == nullptr || plate < 0 || oriented == nullptr) continue;
        const auto origin = plateOrigin(plate);
        double dx = origin.first, dy = origin.second;
        if (dragDelta.has_value() && selected.contains(item.id)) { dx += (*dragDelta)[0]; dy += (*dragDelta)[1]; }
        CadPoseInstance instance; instance.instanceId = item.id; instance.featureId = kPartPrefix + item.partId; instance.matrix = columnMajor(mfg::itemTransform(*oriented, *lp, item), dx, dy);
        next->instances.push_back(std::move(instance));
    }
    pose = next;
    wake();
}

void CadLayoutWorkspace::updateColours()
{
    std::vector<std::pair<juce::String, juce::Colour>> bases, highlights;
    for (const auto& item : current.items) bases.push_back({ item.id, effectiveColour(item.partId) });
    for (const auto& plate : current.plates)
    {
        const bool active = plate.id == activePlate;
        std::vector<mfg::BuildSurface> storage; const auto* p = printer();
        const auto tint = surfaceTint(p != nullptr ? mfg::surfaceOf(current, plate.id, *p, storage) : nullptr);
        bases.push_back({ kPlatePrefix + plate.id, active ? tint.brighter(0.1f) : tint });
        bases.push_back({ kFramePrefix + plate.id, juce::Colour(active ? 0xff5b6872 : 0xff3a434b) });
        bases.push_back({ kTabPrefix + plate.id, juce::Colour(active ? 0xff5b6872 : 0xff3a434b) });
        bases.push_back({ kLabelPrefix + plate.id, juce::Colour(0xffe9e4d2) });
        bases.push_back({ kTabTextPrefix + plate.id, juce::Colour(0xff2b3036) });
        bases.push_back({ kRimPrefix + plate.id, juce::Colour(0xffe6ecd0) });
        // The printed lines are the surface colour, lightened more for the stronger tiers; the X axis is red and the Y axis green.
        const juce::Colour lines[6] { tint, tint.interpolatedWith(juce::Colours::white, 0.30f), tint.interpolatedWith(juce::Colours::white, 0.50f), tint.interpolatedWith(juce::Colour(0xfff2d77a), 0.78f), juce::Colour(0xffe5483f), juce::Colour(0xff4cc058) };
        for (int t = 1; t <= 5; ++t) bases.push_back({ kGridPrefix + juce::String(t) + ":" + plate.id, lines[t] });
        if (p != nullptr) for (size_t z = 0; z < p->excluded.size(); ++z) bases.push_back({ kZonePrefix + plate.id + ":" + juce::String((int) z), juce::Colour(0xff8a3a34) });
    }
    for (const auto& item : current.items)
    {
        const bool isSelected = selected.contains(item.id); const auto f = issues.find(item.id); const bool bad = f != issues.end() && f->second != 0;
        if (!isSelected && !bad) continue;
        auto colour = effectiveColour(item.partId);
        if (bad) colour = colour.interpolatedWith(juce::Colour(0xffe53935), 0.55f);
        if (isSelected) colour = colour.interpolatedWith(juce::Colour(0xffffe27a), bad ? 0.25f : 0.5f).brighter(0.15f);
        highlights.push_back({ item.id, colour });
    }
    view.setBaseColours(std::move(bases)); view.setHighlights(std::move(highlights));
    // The wire box of the active plate's build volume.
    std::vector<CadOverlayLine> lines;
    if (const auto* p = printer(); p != nullptr && current.plateIndex(activePlate) >= 0)
    {
        const auto o = plateOrigin(current.plateIndex(activePlate)); const float x0 = (float) o.first, y0 = (float) o.second, x1 = x0 + (float) p->bedWidthMm, y1 = y0 + (float) p->bedDepthMm, z = (float) p->maxHeightMm;
        const std::array<std::array<float, 3>, 8> c { { { x0, y0, 0 }, { x1, y0, 0 }, { x1, y1, 0 }, { x0, y1, 0 }, { x0, y0, z }, { x1, y0, z }, { x1, y1, z }, { x0, y1, z } } };
        const int e[12][2] { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
        for (const auto& edge : e) lines.push_back({ c[(size_t) edge[0]], c[(size_t) edge[1]], 0x90c9d3dc });
    }
    volumeLines = std::move(lines);
    view.setInspectionLines(volumeLines);
    overlay->repaint(); strip->repaint();
}

//==============================================================================
// The coordinate grid: minor, major and reference lines on every plate that is on screen, at the level of detail the zoom allows.
// The plate's origin is its front-left corner, which is also where item positions are measured from. The lines are inspection lines
// of the viewport (world coordinates, so they stay on the plate when the camera moves) and are not scene geometry or export data.
namespace
{
constexpr double kMinPixelsBetweenLines = 10.0;

// 0 = plate not shown, 1 = reference lines only, 2 = + major, 3 = + minor.
int gridLevel(double pxPerMm, const mfg::GridSteps& steps)
{
    if (steps.minorMm * pxPerMm >= kMinPixelsBetweenLines) return 3;
    if (steps.majorMm * pxPerMm >= kMinPixelsBetweenLines) return 2;
    if (steps.referenceMm * pxPerMm >= kMinPixelsBetweenLines * 0.7) return 1;
    return 0;
}
}

// Scale is measured where the plate is actually on screen: rays from a 9 x 9 sample of the view are intersected with the plate plane,
// and the plate's corners and centre count too when they are inside the view. Perspective makes the scale differ across a plate; the
// largest value (the nearest part) decides how much detail to draw.
std::vector<double> CadLayoutWorkspace::plateScales() const
{
    std::vector<double> scales(current.plates.size(), 0.0);
    const auto* p = printer();
    if (p == nullptr || view.getWidth() <= 0 || view.getHeight() <= 0) return scales;
    const juce::Rectangle<float> area(0.0f, 0.0f, (float) view.getWidth(), (float) view.getHeight());
    const auto scaleAt = [&](double x, double y) -> double
    {
        juce::Point<float> a, b;
        if (!view.worldToScreen({ (float) x, (float) y, 0.0f }, a) || !view.worldToScreen({ (float) x + 10.0f, (float) y, 0.0f }, b) || !area.expanded(20.0f).contains(a)) return 0.0;
        return a.getDistanceFrom(b) / 10.0;
    };
    std::vector<std::pair<double, double>> hits;
    for (int iy = 0; iy < 9; ++iy) for (int ix = 0; ix < 9; ++ix)
    {
        std::array<float, 3> eye {}, dir {};
        if (!view.screenRay({ area.getWidth() * ((float) ix + 0.5f) / 9.0f, area.getHeight() * ((float) iy + 0.5f) / 9.0f }, eye, dir) || std::abs(dir[2]) < 1e-6f) continue;
        const float t = -eye[2] / dir[2];
        if (t > 0.0f) hits.push_back({ eye[0] + t * dir[0], eye[1] + t * dir[1] });
    }
    for (size_t k = 0; k < current.plates.size(); ++k)
    {
        const auto o = plateOrigin((int) k); const double W = p->bedWidthMm, D = p->bedDepthMm;
        double sum = 0.0; int count = 0;
        const auto add = [&](double x, double y) { if (const double s = scaleAt(x, y); s > 0.0) { sum += s; ++count; } };
        for (const auto& h : hits) if (h.first >= o.first - 4.0 && h.first <= o.first + W + 4.0 && h.second >= o.second - 4.0 && h.second <= o.second + D + 4.0) add(h.first, h.second);
        for (const auto& c : { std::pair<double, double> { 0.0, 0.0 }, { 1.0, 0.0 }, { 1.0, 1.0 }, { 0.0, 1.0 }, { 0.5, 0.5 } }) add(o.first + c.first * W, o.second + c.second * D);
        scales[k] = count > 0 ? sum / count : 0.0;   // the mean over the plate's visible part: a plate seen at an angle gets one steady level of detail
    }
    return scales;
}

// The level of detail and line width bucket of every plate; a plate that is off screen gets (0, 0) and no grid.
std::vector<std::pair<int, int>> CadLayoutWorkspace::gridPlan() const
{
    std::vector<std::pair<int, int>> plan(current.plates.size(), { 0, 0 });
    if (printer() == nullptr || !current.showGrid || view.getWidth() <= 0) return plan;
    const auto steps = mfg::gridSteps(current); const auto scales = plateScales();
    for (size_t k = 0; k < plan.size() && k < scales.size(); ++k)
        if (scales[k] > 0.0) plan[k] = { gridLevel(scales[k], steps), (int) std::lround(2.0 * std::log2(scales[k])) };   // half-octave buckets keep the rebuilds rare while zooming
    return plan;
}

juce::String CadLayoutWorkspace::gridKey() const
{
    if (printer() == nullptr || !current.showGrid || view.getWidth() <= 0) return "off";
    juce::String key = current.displayUnit + ";";
    for (const auto& entry : gridPlan()) key += entry.first == 0 ? juce::String("x;") : juce::String(entry.first) + ":" + juce::String(entry.second) + ";";
    return key;
}

void CadLayoutWorkspace::regenerateScene()
{
    rebuildScene(); rebuildPose(); updateColours(); wake();
}

void CadLayoutWorkspace::updateGizmo()
{
    Viewport3D::Manipulator m;
    if (!selected.isEmpty())
        if (const auto* item = current.findItem(selected[0]))
        {
            const int plate = current.plateIndex(item->plateId); const auto* oriented = orientedFor(*item);
            if (plate >= 0 && oriented != nullptr)
            {
                const auto origin = plateOrigin(plate);
                m.active = true; m.planar = false; m.drawId = item->id; m.label = partName(item->partId);   // arrows move along X, Y, Z; rings turn about X, Y, Z
                m.pivot = { (float) (origin.first + item->x), (float) (origin.second + item->y), (float) (item->z + 0.5 * (oriented->zMax - oriented->zMin)) };
            }
        }
    view.setManipulator(m);
}

//==============================================================================
// Property inspector layout: one grid (6 px margins, a 126 px label column, 26 px rows, 6 px gaps), sections separated by a title and a thin rule.
int CadLayoutWorkspace::layoutInspector(int width)
{
    auto& page = *inspector; page.rules.clear(); page.swatch = {};
    constexpr int margin = 6, labelWidth = 126, rowHeight = 26, gap = 6;
    const int fieldX = margin + labelWidth + gap, fieldRight = width - margin, contentWidth = width - 2 * margin;
    int y = 4;
    const auto section = [&](juce::Label& title) { y += 8; title.setBounds(margin, y, contentWidth, 18); y += 20; page.rules.push_back({ margin, y, contentWidth, 1 }); y += 7; };
    const auto labelled = [&](juce::Label& label, juce::Component& field, int fieldWidth) { label.setBounds(margin, y, labelWidth, rowHeight); field.setBounds(fieldX, y, fieldWidth, rowHeight); };
    const auto note = [&](juce::Label& label, int lines) { label.setBounds(margin, y, contentWidth, 15 * lines + 2); y += 15 * lines + 8; };
    // --- PART
    y = 0; section(secPart);
    itemTitle.setBounds(margin, y, contentWidth, 34); y += 40;
    labelled(lblName, partNameEdit, fieldRight - fieldX); y += rowHeight + gap;
    lblSource.setBounds(margin, y, labelWidth, rowHeight); sourceNote.setBounds(fieldX, y, fieldRight - fieldX, 32); y += 38;
    lblQty.setBounds(margin, y, labelWidth, rowHeight); qtyMinus.setBounds(fieldX, y, 28, rowHeight); qtyValue.setBounds(fieldX + 30, y, 54, rowHeight); qtyPlus.setBounds(fieldX + 86, y, 28, rowHeight); qtyUnit.setBounds(fieldX + 120, y, 60, rowHeight); y += rowHeight + gap;
    // --- POSITION
    section(secPosition);
    note(coordNote, 4);
    for (auto row : { std::make_tuple(&lblX, &poseX, &unitX), std::make_tuple(&lblY, &poseY, &unitY), std::make_tuple(&lblZ, &poseZ, &unitZ) })
    { labelled(*std::get<0>(row), *std::get<1>(row), 96); std::get<2>(row)->setBounds(fieldX + 100, y, 36, rowHeight); y += rowHeight + gap; }
    {
        const int w = (contentWidth - 2 * gap) / 3;
        applyPositionButton.setBounds(margin, y, w + 12, 28); placePanelButton.setBounds(margin + w + 12 + gap, y, w + 12, 28); revertPoseButton.setBounds(margin + 2 * (w + 12 + gap), y, contentWidth - 2 * (w + 12 + gap), 28); y += 34;
    }
    // --- ORIENTATION
    section(secOrientation);
    note(rotationNote, 4);
    {
        const auto axisRow = [&](juce::Label& label, juce::TextEditor& field, juce::Label& unit, juce::TextButton* minus, juce::TextButton* plus)
        {
            labelled(label, field, 56); unit.setBounds(fieldX + 60, y, 28, rowHeight);
            if (minus != nullptr) { minus->setBounds(fieldX + 90, y, 40, rowHeight); plus->setBounds(fieldX + 134, y, 40, rowHeight); }
            y += rowHeight + gap;
        };
        axisRow(lblRotX, rotXField, degX, &xMinus, &xPlus); axisRow(lblRotY, rotYField, degY, &yMinus, &yPlus); axisRow(lblRotZ, poseRot, degZ, &turnLeft, &turnRight);
    }
    allCopiesToggle.setBounds(margin, y, contentWidth, 24); y += 30;
    {
        const int w = (contentWidth - 2 * gap) / 3;
        applyRotationButton.setBounds(margin, y, w, 28); resetRotationButton.setBounds(margin + w + gap, y, w + 14, 28); flipPanelButton.setBounds(margin + 2 * w + 14 + 2 * gap, y, contentWidth - 2 * w - 14 - 2 * gap, 28); y += 34;
    }
    // --- APPEARANCE
    section(colourTitle);
    lblColour.setBounds(margin, y, labelWidth, rowHeight); page.swatch = { fieldX, y, 28, rowHeight }; colourHex.setBounds(fieldX + 34, y, 84, rowHeight); pickColourButton.setBounds(fieldX + 124, y, fieldRight - fieldX - 124, rowHeight); y += rowHeight + gap;
    lblNamed.setBounds(margin, y, labelWidth, rowHeight); namedColours.setBounds(fieldX, y, fieldRight - fieldX - 90, rowHeight); cadColourButton.setBounds(fieldRight - 84, y, 84, rowHeight); y += rowHeight + gap;
    // --- EXPORT PROPERTIES
    section(exportTitle);
    bambuToggle.setBounds(margin, y, contentWidth, 24); y += 30;
    labelled(lblFilaments, filaments, fieldRight - fieldX); y += rowHeight + gap;
    note(exportNote, 10);
    return y + 6;
}

juce::String CadLayoutWorkspace::sourceDescription(const juce::String& partId) const
{
    const auto g = geometry.find(partId);
    juce::String text = g != geometry.end() ? g->second.name : juce::String("(missing)");
    text += "  [" + partId + "]";
    for (const auto& s : sourceStatesCache) if ((s.resolvedId == partId || s.id == partId) && s.state != "ok") text += "\n" + s.message;
    return text;
}

juce::StringArray CadLayoutWorkspace::rotationTargets() const
{
    if (!selected.isEmpty()) return selected;
    juce::StringArray ids; const auto parts = activeParts();
    for (const auto& i : current.items) if (parts.contains(i.partId)) ids.add(i.id);
    return ids;
}

void CadLayoutWorkspace::commitFilamentMap()
{
    const auto text = filaments.getText().trim();
    if (text == current.filamentMap) return;
    juce::String error; std::map<juce::String, CadFilamentSlot> map;
    if (!exporting::parseFilamentMap(text, map, error)) { showStatus(error, true); return; }
    edit([&](Layout& l, juce::String&) { l.filamentMap = text; return true; });
}

void CadLayoutWorkspace::applyRotation()
{
    const auto ids = rotationTargets(); if (ids.isEmpty()) return;
    const bool hasX = rotXField.getText().trim().isNotEmpty(), hasY = rotYField.getText().trim().isNotEmpty(), hasZ = poseRot.getText().trim().isNotEmpty();
    const double x = rotXField.getText().getDoubleValue(), y = rotYField.getText().getDoubleValue(), z = poseRot.getText().getDoubleValue();
    const bool all = allCopiesToggle.getToggleState();
    orientCache.clear();
    if (edit([&](Layout& l, juce::String& e)
    {
        for (const auto& id : ids)
        {
            const auto* item = l.findItem(id); if (item == nullptr) continue;
            auto r = mfg::rotationOf(*l.findPart(item->partId), *item);
            if (hasX) r.x = x;
            if (hasY) r.y = y;
            if (hasZ) r.z = z;
            if (!mfg::setItemRotation(l, juce::StringArray(id), r, all, e)) return false;
        }
        return true;
    })) showStatus("Orientation set (about X, then Y, then Z). The CAD model is unchanged; a raised part stays where it is - use Place on plate to lower it.");
}

void CadLayoutWorkspace::turnAbout(char axis, double degrees)
{
    const auto ids = rotationTargets(); if (ids.isEmpty()) { showStatus("Select a part in the list or the scene to turn it.", true); return; }
    orientCache.clear();
    edit([&](Layout& l, juce::String& e) { return mfg::turnItems(l, ids, axis, degrees, allCopiesToggle.getToggleState() && axis != 'z', e); });
}

void CadLayoutWorkspace::resetRotation()
{
    const auto ids = rotationTargets(); if (ids.isEmpty()) { showStatus("Select a part in the list or the scene to reset its orientation.", true); return; }
    orientCache.clear();
    if (edit([&](Layout& l, juce::String& e) { return mfg::resetOrientation(l, ids, allCopiesToggle.getToggleState(), e); })) showStatus("Orientation reset to 0, 0, 0.");
}

void CadLayoutWorkspace::placeSelectedOnPlate()
{
    const auto ids = rotationTargets(); if (ids.isEmpty()) { showStatus("Select a part in the list or the scene to place it on the plate.", true); return; }
    int moved = 0;
    if (edit([&](Layout& l, juce::String&) { moved = mfg::placeOnPlate(l, ids); return true; }))
        showStatus(moved > 0 ? juce::String(moved) + (moved == 1 ? " copy" : " copies") + " placed on the plate: the lowest point now touches the surface. Orientation and X, Y position are kept." : "Already resting on the plate.");
}

void CadLayoutWorkspace::liftSelected(double deltaMm)
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) i->z += deltaMm; return true; });
}

void CadLayoutWorkspace::updateControls()
{
    updating = true;
    int index = 0; for (const auto& p : catalog.all()) { if (p.id == current.printerId) printerBox.setSelectedId(index + 1, juce::dontSendNotification); ++index; }
    if (const auto* p = printer())
    {
        const auto times = juce::String::charToString((juce::juce_wchar) 0x00d7);
        juce::String zones; for (const auto& r : p->excluded) zones += (zones.isEmpty() ? "" : ", ") + mfg::formatNumber(r.x1 - r.x0, current) + " " + times + " " + mfg::formatLength(r.y1 - r.y0, current);
        printerNote.setText(mfg::formatNumber(p->bedWidthMm, current) + " " + times + " " + mfg::formatLength(p->bedDepthMm, current) + " plate, " + mfg::formatLength(p->maxHeightMm, current) + " tall, " + juce::String(p->extruders) + (p->extruders == 1 ? " nozzle" : " nozzles")
                            + (zones.isEmpty() ? "" : "; restricted: " + zones) + ". " + p->sourceName, juce::dontSendNotification);
        // Surface choices for this printer, with the active plate's choice selected.
        surfaceBox.clear(juce::dontSendNotification); surfaceBox.addItem("Not specified", 1);
        const auto choices = surfaceChoices(current, *p); int selectedId = 1;
        for (size_t i = 0; i < choices.size(); ++i) { surfaceBox.addItem(choices[i].name + (choices[i].builtIn ? "" : " (custom)"), (int) i + 2); if (const auto* plate = current.findPlate(activePlate); plate != nullptr && plate->surfaceId == choices[i].id) selectedId = (int) i + 2; }
        surfaceBox.setSelectedId(selectedId, juce::dontSendNotification);
    }
    unitBox.setSelectedId(mfg::isInches(current) ? 2 : 1, juce::dontSendNotification);
    gridToggle.setToggleState(current.showGrid, juce::dontSendNotification); cardToggle.setToggleState(current.showCards, juce::dontSendNotification);
    spacingLabel.setText("Spacing " + mfg::unitSuffix(current), juce::dontSendNotification); snapLabel.setText("Snap " + mfg::unitSuffix(current), juce::dontSendNotification);
    spacing.setText(mfg::formatNumber(current.spacingMm, current), juce::dontSendNotification); snap.setText(mfg::formatNumber(current.snapMm, current), juce::dontSendNotification);
    const auto* plate = current.findPlate(activePlate);
    plateName.setText(plate != nullptr ? plate->name : juce::String(), juce::dontSendNotification);
    const auto active = activeParts();
    const auto partId = selectedPartId(); const auto* lp = current.findPart(partId);
    if (active.size() > 1)
    {
        juce::StringArray names; for (const auto& id : active) names.add(partName(id));
        itemTitle.setText(juce::String(active.size()) + " components selected: " + names.joinIntoString(", ") + ". Quantity, colour and orientation apply to all of them.", juce::dontSendNotification);
    }
    else itemTitle.setText(lp != nullptr ? "Selected: " + partName(partId) + (selected.size() > 1 ? "  (" + juce::String(selected.size()) + " copies)" : juce::String()) : "Selected part (click a part in the scene or the list)", juce::dontSendNotification);
    bool sameQuantity = true; for (const auto& id : active) if (current.quantity(id) != current.quantity(active[0])) sameQuantity = false;
    qtyValue.setText(lp != nullptr && sameQuantity ? juce::String(current.quantity(partId)) : juce::String(), juce::dontSendNotification);
    partNameEdit.setText(lp != nullptr && active.size() == 1 ? lp->name : juce::String(), juce::dontSendNotification);
    partNameEdit.setTextToShowWhenEmpty(lp != nullptr && active.size() == 1 ? "CAD name: " + partName(partId) : juce::String("Manufacturing name"), kDim);
    const auto* item = selected.size() == 1 ? current.findItem(selected[0]) : nullptr;
    const auto degrees = [](double v) { auto s = juce::String(v, 3).trimCharactersAtEnd("0").trimCharactersAtEnd("."); return s == "-0" || s.isEmpty() ? juce::String("0") : s; };
    const auto lengthText = [&](double mm) { return mfg::formatNumber(mm, current); };
    poseX.setText(item != nullptr ? lengthText(item->x) : juce::String(), juce::dontSendNotification); poseY.setText(item != nullptr ? lengthText(item->y) : juce::String(), juce::dontSendNotification); poseZ.setText(item != nullptr ? lengthText(item->z) : juce::String(), juce::dontSendNotification);
    {
        const auto unit = mfg::unitSuffix(current); unitX.setText(unit, juce::dontSendNotification); unitY.setText(unit, juce::dontSendNotification); unitZ.setText(unit, juce::dontSendNotification);
        secPosition.setText("POSITION  (" + juce::String(mfg::isInches(current) ? "inches" : "millimetres") + ")", juce::dontSendNotification);
        if (item != nullptr && lp != nullptr)
        {
            const auto r = mfg::rotationOf(*lp, *item);
            rotXField.setText(degrees(r.x), juce::dontSendNotification); rotYField.setText(degrees(r.y), juce::dontSendNotification); poseRot.setText(degrees(r.z), juce::dontSendNotification);
        }
        else if (lp != nullptr && active.size() == 1 && selected.isEmpty()) { rotXField.setText(degrees(lp->orientX), juce::dontSendNotification); rotYField.setText(degrees(lp->orientY), juce::dontSendNotification); poseRot.setText(juce::String(), juce::dontSendNotification); }
        else { rotXField.setText(juce::String(), juce::dontSendNotification); rotYField.setText(juce::String(), juce::dontSendNotification); poseRot.setText(juce::String(), juce::dontSendNotification); }
        sourceNote.setText(lp != nullptr && active.size() == 1 ? sourceDescription(partId) : (active.size() > 1 ? juce::String(active.size()) + " parts selected" : juce::String("Nothing selected")), juce::dontSendNotification);
        juce::String material = "not set"; if (const auto g = geometry.find(partId); g != geometry.end() && g->second.materialName.isNotEmpty()) material = g->second.materialName;
        juce::String printerText = "none"; if (const auto* pr = printer()) printerText = pr->manufacturer + " " + pr->model + ", " + mfg::formatNumber(pr->bedWidthMm, current) + " x " + mfg::formatNumber(pr->bedDepthMm, current) + " x " + mfg::formatNumber(pr->maxHeightMm, current) + " " + mfg::unitSuffix(current) + (pr->exportAdapter.isNotEmpty() ? ", Bambu Studio project export" : ", standard 3MF export");
        juce::String numbering; juce::StringArray without; std::map<juce::String, CadFilamentSlot> typed; juce::String typedError; exporting::parseFilamentMap(current.filamentMap, typed, typedError);
        const auto effective = effectiveFilamentMap(typed); const auto uses = mfg::layoutMaterials(current, geometry, &without); juce::StringArray known;
        for (const auto& use : uses)
        {
            known.add(use.name); const auto slot = effective.find(use.name);
            numbering += "Filament " + (slot != effective.end() ? juce::String(slot->second.slot) : juce::String("?")) + " = " + use.name + " (" + use.partNames.joinIntoString(", ") + ", " + juce::String(use.copies) + (use.copies == 1 ? " copy" : " copies") + (typed.count(use.name) != 0 ? "" : ", numbered for you") + ")\n";
        }
        for (const auto& [name, slot] : typed) if (!known.contains(name)) numbering += "'" + name + "' matches no material in this layout.\n";
        if (!without.isEmpty()) numbering += "No material: " + without.joinIntoString(", ") + " (assign one in the CAD model; no filament number is written).\n";
        filaments.setTextToShowWhenEmpty(uses.empty() ? juce::String("No part has a material yet") : [&] { juce::StringArray example; int n = 1; for (const auto& use : uses) example.add(use.name + " = " + juce::String(n++)); return example.joinIntoString("; "); }(), kDim);
        if (!filaments.hasKeyboardFocus(true) && filaments.getText() != current.filamentMap) filaments.setText(current.filamentMap, juce::dontSendNotification);
        const auto from = geometry.find(partId) != geometry.end() ? geometry.at(partId).materialFrom : juce::String();
        exportNote.setText(numbering + "Material of the selected part: " + (lp != nullptr ? material : juce::String("-")) + (from.isNotEmpty() ? " (from " + from + ", the body it was made from)" : juce::String()) + "\nPrinter profile: " + printerText + "\nPlacement and orientation are exported as each part's build transform.", juce::dontSendNotification);
        inspector->repaint();
    }
    colourHex.setText(lp != nullptr ? mfg::colourToHex(effectiveColour(partId).getARGB()) : juce::String(), juce::dontSendNotification);
    namedColours.setSelectedId(1000, juce::dontSendNotification);
    const bool has = lp != nullptr;
    partNameEdit.setEnabled(has && active.size() == 1);
    qtyValue.setEnabled(has);
    addPartsButton.setEnabled(true);
    undoButton.setEnabled(true); redoButton.setEnabled(true);
    for (juce::Component* c : { (juce::Component*) &flipButton, (juce::Component*) &flipPanelButton, (juce::Component*) &applyRotationButton, (juce::Component*) &resetRotationButton, (juce::Component*) &rotXField, (juce::Component*) &rotYField, (juce::Component*) &poseRot, (juce::Component*) &xMinus, (juce::Component*) &xPlus, (juce::Component*) &yMinus, (juce::Component*) &yPlus, (juce::Component*) &allCopiesToggle, (juce::Component*) &placePanelButton, (juce::Component*) &placeButton, (juce::Component*) &resetOrientButton, (juce::Component*) &qtyMinus, (juce::Component*) &qtyPlus, (juce::Component*) &colourHex, (juce::Component*) &namedColours, (juce::Component*) &pickColourButton, (juce::Component*) &cadColourButton })
        c->setEnabled(has);
    for (juce::Component* c : { (juce::Component*) &copyButton, (juce::Component*) &deleteButton, (juce::Component*) &rotateButton, (juce::Component*) &turnLeft, (juce::Component*) &turnRight })
        c->setEnabled(!selected.isEmpty());
    for (juce::Component* c : { (juce::Component*) &poseX, (juce::Component*) &poseY, (juce::Component*) &poseZ, (juce::Component*) &applyPositionButton, (juce::Component*) &revertPoseButton }) c->setEnabled(item != nullptr);
    partsList.updateContent(); platesList.updateContent(); partsList.repaint(); platesList.repaint();
    juce::SparseSet<int> rows; for (size_t i = 0; i < current.parts.size(); ++i) if (active.contains(current.parts[i].partId)) rows.addRange({ (int) i, (int) i + 1 });
    partsList.setSelectedRows(rows, juce::dontSendNotification);
    platesList.selectRow(current.plateIndex(activePlate), true, false);
    int bad = 0; juce::StringArray lines;
    for (const auto& [id, flags] : issues) if (flags != 0) { ++bad; if (lines.size() < 2) { const auto* it = current.findItem(id); lines.add((it != nullptr ? partName(it->partId) : id) + ": " + mfg::describeIssues(flags)); } }
    const auto summary = juce::String((int) current.items.size()) + " parts on " + juce::String((int) current.plates.size()) + (current.plates.size() == 1 ? " plate. " : " plates. ");
    if (current.parts.empty()) showStatus("No parts to lay out yet. Model solid parts in the CAD workspace, then press Update from CAD.");
    else if (current.items.empty()) showStatus("The layout is empty. Press Add parts to put the CAD parts back (Ctrl+Z also undoes a deletion), or pick a part in the list and type its quantity.");
    else if (bad == 0) showStatus(summary + "Every part is inside its plate, within the height limit and clear of the others.");
    else showStatus(summary + juce::String(bad) + " need attention (red): " + lines.joinIntoString("; ") + (bad > lines.size() ? "; ..." : ""), true);
    updating = false;
    if (toolbar != nullptr) toolbar->refresh();
    repaint();
}

//==============================================================================
// Every change is one undoable layout command; the workspace then follows the document.
bool CadLayoutWorkspace::edit(const std::function<bool(Layout&, juce::String&)>& action)
{
    auto copy = current; juce::String error;
    if (!action(copy, error)) { showStatus(error, true); return false; }
    if (!document().setManufacturingLayout(copy, error)) { showStatus(error, true); return false; }
    current = std::move(copy); shownLayoutRevision = document().manufacturingRevision();
    if (current.findPlate(activePlate) == nullptr && !current.plates.empty()) activePlate = current.plates.front().id;
    juce::StringArray kept; for (const auto& id : selected) if (current.findItem(id) != nullptr) kept.add(id);
    selected = kept;
    refresh(false);
    return true;
}

void CadLayoutWorkspace::selectItems(const juce::StringArray& ids)
{
    selected.clear(); pickedParts.clear(); for (const auto& id : ids) if (current.findItem(id) != nullptr) selected.add(id);
    if (!selected.isEmpty()) if (const auto* item = current.findItem(selected[0])) activePlate = item->plateId;
    updateColours(); updateControls(); updateGizmo();
}

bool CadLayoutWorkspace::pressed(const juce::String& drawId, const juce::ModifierKeys& mods)
{
    dragDelta.reset(); pickedParts.clear();
    if (drawId.isEmpty()) { if (!mods.isCtrlDown()) { selected.clear(); updateColours(); updateControls(); updateGizmo(); } return false; }
    for (const auto& prefix : { kPlatePrefix, kFramePrefix, kZonePrefix, kTabPrefix, kLabelPrefix, kTabTextPrefix, kRimPrefix, kGridPrefix })
        if (drawId.startsWith(prefix))
        {
            auto id = drawId.substring(prefix.length()); if (prefix == kZonePrefix) id = id.upToLastOccurrenceOf(":", false, false); else if (prefix == kGridPrefix) id = id.fromFirstOccurrenceOf(":", false, false);
            if (current.findPlate(id) != nullptr) activePlate = id;
            if (!mods.isCtrlDown()) selected.clear();
            updateColours(); updateControls(); updateGizmo();
            return false;
        }
    const auto* item = current.findItem(drawId);
    if (item == nullptr) return false;
    if (mods.isCtrlDown()) { if (selected.contains(drawId)) selected.removeString(drawId); else selected.add(drawId); }
    else if (!selected.contains(drawId)) selected = juce::StringArray(drawId);
    activePlate = item->plateId;
    updateColours(); updateControls(); updateGizmo();
    return selected.contains(drawId);
}

void CadLayoutWorkspace::dragged(const std::array<float, 3>& delta, bool finished)
{
    if (!finished)
    {
        dragDelta = std::array<double, 2> { delta[0], delta[1] };
        view.setManipulator({});   // no gizmo while a part is being dragged
        rebuildPose();
        return;
    }
    const auto moved = dragDelta.value_or(std::array<double, 2> { delta[0], delta[1] });
    dragDelta.reset();
    const auto total = std::array<double, 2> { delta[0], delta[1] };
    juce::ignoreUnused(moved);
    if (std::hypot(total[0], total[1]) < 1.0) { rebuildPose(); updateGizmo(); return; }
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected; const double dx = total[0], dy = total[1];
    edit([&](Layout& l, juce::String&)
    {
        for (const auto& id : ids)
        {
            auto* item = l.findItem(id); if (item == nullptr) continue;
            const auto from = plateOrigin(l.plateIndex(item->plateId));
            const double wx = from.first + item->x + dx, wy = from.second + item->y + dy;
            // The plate under the dropped centre; off every plate, the nearest one (the part is then flagged as outside).
            int best = 0; double bestDistance = 1e300;
            for (size_t k = 0; k < l.plates.size(); ++k)
            {
                const auto o = plateOrigin((int) k);
                const double cx = juce::jlimit(o.first, o.first + p->bedWidthMm, wx), cy = juce::jlimit(o.second, o.second + p->bedDepthMm, wy);
                const double d = std::hypot(wx - cx, wy - cy);
                if (d < bestDistance) { bestDistance = d; best = (int) k; }
            }
            const auto to = plateOrigin(best);
            item->plateId = l.plates[(size_t) best].id; item->x = wx - to.first; item->y = wy - to.second;
            if (snapToggle.getToggleState() && l.snapMm > 0.0) { item->x = std::round(item->x / l.snapMm) * l.snapMm; item->y = std::round(item->y / l.snapMm) * l.snapMm; }
        }
        return true;
    });
    if (!selected.isEmpty()) if (const auto* first = current.findItem(selected[0])) { activePlate = first->plateId; updateColours(); updateControls(); }
}

bool CadLayoutWorkspace::manipulated(const Viewport3D::Manipulation& m)
{
    if (selected.isEmpty()) return false;
    const auto ids = selected;
    if (m.rotate)
    {
        const double degrees = juce::radiansToDegrees(m.amount);
        orientCache.clear();
        if (m.axis == 2) { edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) i->rotZ = std::fmod(i->rotZ + degrees + 360.0, 360.0); return true; }); return true; }
        // About X or Y: composed with the copy's whole current orientation, so the gizmo and the numbers are the same transformation.
        edit([&](Layout& l, juce::String& e) { return mfg::turnItems(l, ids, m.axis == 0 ? 'x' : 'y', degrees, false, e); });
        return true;
    }
    if (m.axis >= 0 && m.axis <= 2)
    {
        const double amount = m.amount;
        edit([&](Layout& l, juce::String&)
        {
            for (const auto& id : ids)
                if (auto* i = l.findItem(id))
                {
                    double& value = m.axis == 0 ? i->x : m.axis == 1 ? i->y : i->z; value += amount;
                    if (snapToggle.getToggleState() && l.snapMm > 0.0) value = std::round(value / l.snapMm) * l.snapMm;
                }
            return true;
        });
        return true;
    }
    return false;
}

void CadLayoutWorkspace::contextMenu(const juce::String& drawId, juce::Point<int> screen)
{
    juce::PopupMenu menu;
    const bool isItem = current.findItem(drawId) != nullptr;
    if (isItem && !selected.contains(drawId)) { selected = juce::StringArray(drawId); updateColours(); updateControls(); updateGizmo(); }
    juce::PopupMenu moveMenu;
    for (size_t k = 0; k < current.plates.size(); ++k) moveMenu.addItem(100 + (int) k, current.plates[k].name, current.plates[k].id != activePlate || !isItem);
    if (isItem)
    {
        menu.addItem(1, "Duplicate\tCtrl+D"); menu.addItem(2, "Delete\tDel"); menu.addItem(3, "Rotate 90 degrees\tR"); menu.addSubMenu("Move to plate", moveMenu);
        menu.addSeparator(); menu.addItem(4, "Colour..."); menu.addItem(5, "Use the CAD colour"); menu.addItem(6, "Select all copies of this part");
        menu.addSeparator();
    }
    menu.addItem(10, "Add plate"); menu.addItem(11, "Focus this plate"); menu.addItem(12, "Duplicate plate"); menu.addItem(13, "Rename plate"); menu.addItem(14, "Remove plate", current.plates.size() > 1);
    menu.addSeparator(); menu.addItem(20, "Arrange all\tA"); menu.addItem(21, "Arrange free parts"); menu.addItem(22, "Show all plates");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(juce::Rectangle<int>(screen.x, screen.y, 1, 1)), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result == 0) return;
        auto& w = *safe;
        if (result >= 100) { w.moveSelectedTo(w.current.plates[(size_t) (result - 100)].id); return; }
        switch (result)
        {
            case 1: w.duplicateSelected(); break;
            case 2: w.deleteSelected(); break;
            case 3: w.turnSelected(90.0); break;
            case 4: w.chooseColour(); break;
            case 5: w.setOverride(std::nullopt); break;
            case 6: { juce::StringArray ids; const auto part = w.selectedPartId(); for (const auto& i : w.current.items) if (i.partId == part) ids.add(i.id); w.selectItems(ids); break; }
            case 10: w.edit([&w](Layout& l, juce::String&) { w.activePlate = mfg::addPlate(l); return true; }); break;
            case 11: w.focusPlate(w.current.plateIndex(w.activePlate)); break;
            case 12: w.duplicatePlateButton.onClick(); break;
            case 13: w.plateName.grabKeyboardFocus(); w.plateName.selectAll(); break;
            case 14: w.removePlateButton.onClick(); break;
            case 20: w.arrangeAll(false); break;
            case 21: w.arrangeAll(true); break;
            case 22: w.showAllPlates(); break;
            default: break;
        }
    });
}

bool CadLayoutWorkspace::handleKey(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers(); auto code = key.getKeyCode();
    if (mods.isCtrlDown() && code >= 1 && code <= 26) code += 'A' - 1;   // Windows can report Ctrl+letter as the control character
    if (mods.isCommandDown() && !mods.isAltDown() && (code == 'Z' || code == 'z' || code == 'Y' || code == 'y'))
    {
        undoRedo(code == 'Y' || code == 'y' || mods.isShiftDown());
        return true;
    }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
    if (mods.isCtrlDown() && (code == 'D' || code == 'd')) { duplicateSelected(); return true; }
    if (mods.isCtrlDown() && (code == 'A' || code == 'a')) { juce::StringArray ids; for (const auto& i : current.items) if (i.plateId == activePlate) ids.add(i.id); selectItems(ids); return true; }
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) return false;
    if (code == 'R' || code == 'r') { turnSelected(mods.isShiftDown() ? -90.0 : 90.0); return true; }
    if (code == 'A' || code == 'a') { arrangeAll(false); return true; }
    if (code == 'P' || code == 'p') { placeSelectedOnPlate(); return true; }
    if (code == juce::KeyPress::pageUpKey) { liftSelected(juce::jmax(0.5, current.snapMm) * (mods.isShiftDown() ? 10.0 : 1.0)); return true; }
    if (code == juce::KeyPress::pageDownKey) { liftSelected(-juce::jmax(0.5, current.snapMm) * (mods.isShiftDown() ? 10.0 : 1.0)); return true; }
    if (code == 'F' || code == 'f') { focusPlate(current.plateIndex(activePlate)); return true; }
    if (code == juce::KeyPress::escapeKey) { selected.clear(); pickedParts.clear(); updateColours(); updateControls(); updateGizmo(); return true; }
    const double step = (mods.isShiftDown() ? 10.0 : 1.0) * juce::jmax(0.5, current.snapMm);
    if (code == juce::KeyPress::leftKey) { nudgeSelected(-step, 0); return true; }
    if (code == juce::KeyPress::rightKey) { nudgeSelected(step, 0); return true; }
    if (code == juce::KeyPress::upKey) { nudgeSelected(0, step); return true; }
    if (code == juce::KeyPress::downKey) { nudgeSelected(0, -step); return true; }
    return false;
}

//==============================================================================
void CadLayoutWorkspace::focusPlate(int index)
{
    const auto* p = printer(); if (p == nullptr || index < 0 || index >= (int) current.plates.size()) return;
    activePlate = current.plates[(size_t) index].id;
    const auto o = plateOrigin(index);
    view.frameBox({ (float) o.first, (float) o.second, 0.0f }, { (float) (o.first + p->bedWidthMm), (float) (o.second + p->bedDepthMm), (float) (0.3 * juce::jmax(p->bedWidthMm, p->bedDepthMm)) });
    updateColours(); updateControls(); strip->reveal(index);
}

void CadLayoutWorkspace::showAllPlates() { view.fitAll(); }

void CadLayoutWorkspace::arrangeAll(bool onlyFree)
{
    const auto* p = printer(); if (p == nullptr) return;
    mfg::ArrangeResult result;
    edit([&](Layout& l, juce::String&) { result = mfg::arrange(l, geometry, *p, onlyFree); return true; });
    if (!result.notes.isEmpty()) showStatus(result.notes.joinIntoString("  "), true);
}

void CadLayoutWorkspace::duplicateSelected()
{
    if (selected.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&)
    {
        juce::StringArray created;
        for (const auto& id : ids)
            if (const auto* item = l.findItem(id))
            {
                auto copy = *item; copy.id = "copy-" + juce::String(l.nextNumber++); copy.x += 12.0; copy.y += 12.0; l.items.push_back(copy); created.add(copy.id);
            }
        mfg::arrange(l, geometry, *p, true);   // copies that landed on something find free room
        selected = created;
        return true;
    });
}

void CadLayoutWorkspace::deleteSelected()
{
    if (selected.isEmpty()) return;
    const auto ids = selected; const auto types = activeParts();
    edit([&](Layout& l, juce::String&)
    {
        l.items.erase(std::remove_if(l.items.begin(), l.items.end(), [&](const mfg::LayoutItem& i) { return ids.contains(i.id); }), l.items.end());
        return true;
    });
    selected.clear(); pickedParts = types;   // the components stay active, so a quantity can be typed straight away
    updateColours(); updateControls(); updateGizmo();
}

void CadLayoutWorkspace::moveSelectedTo(const juce::String& plateId)
{
    if (selected.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String& e)
    {
        if (!mfg::moveItems(l, ids, plateId, e)) return false;
        mfg::arrange(l, geometry, *p, true);   // keep what fits; the moved copies find room on the new plate
        return true;
    });
    activePlate = plateId; updateColours(); updateControls();
}

void CadLayoutWorkspace::turnSelected(double degrees)
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) i->rotZ = std::fmod(i->rotZ + degrees + 360.0, 360.0); return true; });
}

void CadLayoutWorkspace::nudgeSelected(double dx, double dy)
{
    if (selected.isEmpty()) return;
    const auto ids = selected;
    edit([&](Layout& l, juce::String&) { for (const auto& id : ids) if (auto* i = l.findItem(id)) { i->x += dx; i->y += dy; } return true; });
}

juce::StringArray CadLayoutWorkspace::selectionOrPlate(const Layout& l) const
{
    if (!selected.isEmpty()) return selected;
    juce::StringArray ids; for (const auto& i : l.items) if (i.plateId == activePlate) ids.add(i.id);
    return ids;
}

void CadLayoutWorkspace::applyPose()
{
    if (selected.size() != 1) { showStatus("Select one copy to type its position.", true); return; }
    const auto id = selected[0]; const auto* now = current.findItem(id); if (now == nullptr) return;
    // Typed in the display unit and stored in millimetres; a field still showing the rounded stored value keeps the exact value.
    const auto value = [&](const juce::TextEditor& field, double stored) { return field.getText().trim() == mfg::formatNumber(stored, current) ? stored : mfg::fromDisplay(field.getText().getDoubleValue(), current); };
    const double x = value(poseX, now->x), y = value(poseY, now->y), z = value(poseZ, now->z), r = now->rotZ;
    if (edit([&](Layout& l, juce::String& e) { return mfg::setPose(l, id, x, y, z, r, e); }))
        if (z < -1e-6) showStatus("The lowest point is below the plate surface: the copy is flagged. Use Place on plate to bring it up.", true);
}

// The +/- buttons step every selected component type by one; each keeps its own count.
void CadLayoutWorkspace::applyQuantity(int delta)
{
    const auto types = activeParts(); if (types.isEmpty()) return;
    const auto* p = printer(); if (p == nullptr) return;
    const auto plate = activePlate;
    edit([&](Layout& l, juce::String& e)
    {
        for (const auto& id : types) if (!mfg::setQuantity(l, id, juce::jlimit(0, 999, l.quantity(id) + delta), plate, e)) return false;
        mfg::arrange(l, geometry, *p, true);
        return true;
    });
}

// A typed quantity sets every selected component type to that number. Anything that is not a whole number from 0 to 999 is refused.
void CadLayoutWorkspace::applyQuantityText()
{
    const auto types = activeParts(); if (types.isEmpty()) return;
    const auto text = qtyValue.getText().trim();
    if (text.isEmpty()) { updateControls(); return; }   // untouched "mixed" field
    if (!text.containsOnly("0123456789") || text.getIntValue() > 999) { updateControls(); showStatus("Quantity must be a whole number from 0 to 999.", true); return; }
    const int n = text.getIntValue();
    bool changed = false; for (const auto& id : types) if (current.quantity(id) != n) changed = true;
    if (!changed) { updateControls(); return; }
    const auto* p = printer(); if (p == nullptr) return;
    const auto plate = activePlate;
    edit([&](Layout& l, juce::String& e)
    {
        for (const auto& id : types) if (!mfg::setQuantity(l, id, n, plate, e)) return false;
        mfg::arrange(l, geometry, *p, true);
        return true;
    });
}

void CadLayoutWorkspace::applyPartName()
{
    const auto types = activeParts(); if (types.size() != 1) return;
    const auto id = types[0]; const auto* lp = current.findPart(id); if (lp == nullptr) return;
    const auto name = partNameEdit.getText().trim();
    if (name == lp->name) return;
    edit([&](Layout& l, juce::String& e) { return mfg::setPartName(l, id, name, e); });
}

// Puts one copy of every part without copies back on the active plate and brings in parts the CAD model gained, without
// touching the CAD model. Copies and placements that exist are left alone.
void CadLayoutWorkspace::restoreParts()
{
    const auto* p = printer(); if (p == nullptr) return;
    if (geometry.empty()) { syncFromDocument(true); if (geometry.empty()) { showStatus("The CAD model has no solid parts to add.", true); return; } }
    const auto plate = activePlate; int restored = 0;
    auto probe = current;
    for (const auto& [id, g] : geometry) if (probe.findPart(id) == nullptr) probe.parts.push_back({ id, 0, 0, std::nullopt });
    restored = mfg::restoreParts(probe, plate);
    if (restored > 0)
        edit([&](Layout& l, juce::String&)
        {
            for (const auto& [id, g] : geometry) if (l.findPart(id) == nullptr) l.parts.push_back({ id, 0, 0, std::nullopt });
            mfg::restoreParts(l, plate);
            mfg::arrange(l, geometry, *p, true);
            return true;
        });
    pickedParts.clear();
    showStatus(restored > 0 ? juce::String(restored) + (restored == 1 ? " part" : " parts") + " added back to the layout. Type a quantity to make more copies." : "Every CAD part already has copies in the layout.");
}

//==============================================================================
// The Sources dialog: every solid body of the model, told apart as finished, intermediate or hidden, with a tick for the ones that are manufactured.
class CadLayoutWorkspace::SourcesDialog final : public juce::Component
{
public:
    SourcesDialog(CadLayoutWorkspace& o) : owner(o)
    {
        infos = mfg::listSources(owner.document());
        // Layout parts whose body is gone are listed too, ticked, so they can be removed on purpose.
        for (const auto& s : owner.sourceStatesCache)
            if (s.state == "missing" || s.state == "notSolid")
            {
                bool listed = false; for (const auto& i : infos) if (i.id == s.id) listed = true;
                if (!listed) infos.insert(infos.begin(), { s.id, s.name, "missing", s.message, false });
            }
        std::set<juce::String> chosen; for (const auto& p : owner.current.parts) chosen.insert(p.partId);
        const bool first = chosen.empty();
        title.setText("Source parts: the CAD bodies that are manufactured", juce::dontSendNotification); title.setFont(juce::Font(15.0f, juce::Font::bold)); title.setColour(juce::Label::textColourId, kText); addAndMakeVisible(title);
        help.setText("Finished bodies are complete parts. Intermediate bodies are inputs of other features (a Boolean operand, the target of a cut, hole or fillet) and are normally not manufactured. "
                     "Identity is the model's own id, so renaming a body does not break the layout.", juce::dontSendNotification);
        help.setColour(juce::Label::textColourId, kDim); help.setFont(12.5f); help.setJustificationType(juce::Justification::topLeft); addAndMakeVisible(help);
        list.setViewedComponent(&content, false); list.setScrollBarsShown(true, false); addAndMakeVisible(list);
        for (const auto& info : infos)
        {
            auto* toggle = toggles.add(new juce::ToggleButton());
            const auto kindText = info.kind == "finished" ? "Finished body" : info.kind == "intermediate" ? "Intermediate" : info.kind == "hidden" ? "Hidden body" : "Missing";
            toggle->setButtonText(info.name + "    [" + kindText + "]" + (info.note.isNotEmpty() ? "  " + info.note : juce::String()));
            toggle->setTooltip("Model id: " + info.id);
            toggle->setColour(juce::ToggleButton::textColourId, info.kind == "finished" ? kText : info.kind == "missing" ? kError : kDim);
            toggle->setToggleState(first ? info.kind == "finished" : chosen.count(info.id) != 0, juce::dontSendNotification);
            toggle->setComponentID(info.id); content.addAndMakeVisible(toggle);
        }
        for (auto* b : { &finishedButton, &allButton, &noneButton, &okButton, &cancelButton }) addAndMakeVisible(*b);
        finishedButton.onClick = [this] { for (int i = 0; i < toggles.size(); ++i) toggles[i]->setToggleState(infos[(size_t) i].kind == "finished", juce::dontSendNotification); };
        allButton.onClick = [this] { for (auto* t : toggles) t->setToggleState(true, juce::dontSendNotification); };
        noneButton.onClick = [this] { for (auto* t : toggles) t->setToggleState(false, juce::dontSendNotification); };
        okButton.onClick = [this] { apply(); }; cancelButton.onClick = [this] { close(); };
        setSize(640, juce::jlimit(320, 620, 190 + (int) infos.size() * 26));
    }
    std::vector<juce::String> chosenIds() const { std::vector<juce::String> ids; for (auto* t : toggles) if (t->getToggleState()) ids.push_back(t->getComponentID()); return ids; }
    void paint(juce::Graphics& g) override { g.fillAll(kBack); }
    void resized() override
    {
        auto area = getLocalBounds().reduced(14);
        title.setBounds(area.removeFromTop(24)); help.setBounds(area.removeFromTop(48)); area.removeFromTop(6);
        auto buttons = area.removeFromBottom(30); area.removeFromBottom(8);
        okButton.setBounds(buttons.removeFromRight(90)); buttons.removeFromRight(8); cancelButton.setBounds(buttons.removeFromRight(90));
        finishedButton.setBounds(buttons.removeFromLeft(130)); buttons.removeFromLeft(6); allButton.setBounds(buttons.removeFromLeft(60)); buttons.removeFromLeft(6); noneButton.setBounds(buttons.removeFromLeft(60));
        list.setBounds(area);
        int y = 0; for (auto* t : toggles) { t->setBounds(0, y, area.getWidth() - 16, 26); y += 26; }
        content.setSize(area.getWidth() - 16, juce::jmax(1, y));
    }
    juce::Image render()
    {
        resized(); juce::Image image(juce::Image::RGB, getWidth(), getHeight(), true); juce::Graphics g(image); g.fillAll(kBack); paintEntireComponent(g, false); return image;
    }
private:
    void apply()
    {
        juce::String error;
        if (!owner.applySourceSelection(chosenIds(), error)) { help.setText(error, juce::dontSendNotification); help.setColour(juce::Label::textColourId, kError); return; }
        close();
    }
    void close() { if (auto* window = findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState(0); }
    CadLayoutWorkspace& owner;
    std::vector<mfg::SourceInfo> infos;
    juce::Label title, help;
    juce::Viewport list; juce::Component content;
    juce::OwnedArray<juce::ToggleButton> toggles;
    juce::TextButton finishedButton { "Finished bodies only" }, allButton { "All" }, noneButton { "None" }, okButton { "Use these" }, cancelButton { "Cancel" };
};

void CadLayoutWorkspace::chooseSources()
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new SourcesDialog(*this));
    options.dialogTitle = "Manufacturing sources"; options.dialogBackgroundColour = kBack; options.escapeKeyTriggersCloseButton = true; options.useNativeTitleBar = true; options.resizable = false;
    options.launchAsync();
}

juce::Image CadLayoutWorkspace::sourcesDialogImage() { SourcesDialog dialog(*this); return dialog.render(); }

bool CadLayoutWorkspace::applySourceSelection(const std::vector<juce::String>& ids, juce::String& error)
{
    const auto* p = printer(); if (p == nullptr) { error = "No printer is chosen."; return false; }
    mfg::Geometry loaded; std::vector<mfg::SourceProblem> problems;
    mfg::extractSources(document(), ids, loaded, problems);
    mfg::SourceChange change;
    const bool ok = edit([&](Layout& l, juce::String&) { change = mfg::applySources(l, ids, loaded, *p); return true; });
    if (!ok) { error = statusText(); return false; }
    pickedParts.clear();
    juce::String message = juce::String((int) ids.size()) + (ids.size() == 1 ? " source part" : " source parts") + " chosen: " + juce::String(change.added) + " added, " + juce::String(change.removed) + " removed.";
    for (const auto& problem : problems) message += " " + problem.message;
    showStatus(message, !problems.empty());
    return true;
}

void CadLayoutWorkspace::flipSelectedParts()
{
    const auto ids = rotationTargets();
    if (ids.isEmpty()) { showStatus("Select a part in the list or the scene to flip it.", true); return; }
    orientCache.clear();
    if (edit([&](Layout& l, juce::String& e) { return mfg::turnItems(l, ids, 'x', 180.0, true, e); }))
    {
        std::set<juce::String> parts; int copies = 0; for (const auto& id : ids) if (const auto* i = current.findItem(id)) parts.insert(i->partId);
        for (const auto& id : parts) copies += current.quantity(id);
        showStatus("Turned over: " + juce::String((int) parts.size()) + (parts.size() == 1 ? " part" : " parts") + ", " + juce::String(copies) + (copies == 1 ? " copy" : " copies") + ". Quantity changes keep this orientation; the CAD model is unchanged.");
    }
}

// The tooltip of toolbar controls, asked the way the hover timer asks (through this workspace's tip window, which only answers for what it covers).
// With a key, the tip is also put on screen next to the control and, given a path, saved as an image of the tip window.
juce::var CadLayoutWorkspace::tooltipReport(const juce::String& key, const juce::String& imagePath)
{
    auto* list = new juce::DynamicObject(); juce::var result(list);
    if (toolbar == nullptr) return result;
    if (key.isEmpty())
    {
        for (const auto& k : toolbar->keys()) if (auto* icon = toolbar->icon(k)) list->setProperty(juce::Identifier(k), tooltipWindow.tipForAutomation(*icon));
        return result;
    }
    auto* icon = toolbar->icon(key); const auto tip = icon != nullptr ? tooltipWindow.tipForAutomation(*icon) : juce::String();
    list->setProperty("key", key); list->setProperty("tip", tip); list->setProperty("shown", tip.isNotEmpty());
    if (icon != nullptr && tip.isNotEmpty())
    {
        tooltipWindow.displayTip(icon->getScreenBounds().getBottomLeft() + juce::Point<int>(0, 6), tip);
        if (imagePath.isNotEmpty() && tooltipWindow.getWidth() > 0)
        {
            const auto image = tooltipWindow.createComponentSnapshot(tooltipWindow.getLocalBounds()); const auto out = juce::File(imagePath);
            out.deleteFile(); if (auto stream = out.createOutputStream()) juce::PNGImageFormat().writeImageToStream(image, *stream);
            list->setProperty("onScreen", tooltipWindow.isVisible());
        }
        if (imagePath.isNotEmpty()) tooltipWindow.hideTip();
    }
    return result;
}

juce::var CadLayoutWorkspace::command(const juce::var& args)
{
    auto reply = new juce::DynamicObject(); juce::var result(reply); juce::String error;
    const auto action = args.getProperty("action", "state").toString();
    const auto fail = [&](const juce::String& e) { reply->setProperty("ok", false); reply->setProperty("error", e); };
    const auto partOf = [&](const char* key) { return args.getProperty(key, juce::var()).toString(); };
    if (action == "update") syncFromDocument(true);
    else if (action == "set_sources" || action == "add_source" || action == "remove_source")
    {
        std::vector<juce::String> ids;
        if (action == "set_sources") { if (const auto* list = args["ids"].getArray()) for (const auto& v : *list) ids.push_back(v.toString()); }
        else
        {
            for (const auto& p : current.parts) ids.push_back(p.partId);
            const auto id = partOf("id");
            if (action == "add_source") { if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id); }
            else ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
        }
        if (!applySourceSelection(ids, error)) fail(error);
    }
    else if (action == "set_printer")
    {
        const auto id = partOf("printer");
        if (catalog.find(id) == nullptr) { juce::StringArray ids; for (const auto& p : catalog.all()) ids.add(p.id); fail("There is no printer " + id + ". Printers: " + ids.joinIntoString(", ")); }
        else if (!edit([id](Layout& l, juce::String&) { l.printerId = id; return true; })) fail(statusText());
    }
    else if (action == "set_quantity")
    {
        const auto part = partOf("part"); const int quantity = (int) args.getProperty("quantity", 1);
        if (current.findPart(part) == nullptr) fail("There is no part " + part + " in the layout.");
        else if (!edit([&](Layout& l, juce::String& e) { return mfg::setQuantity(l, part, quantity, activePlate.isNotEmpty() ? activePlate : l.plates.front().id, e); })) fail(statusText());
    }
    else if (action == "set_orientation" || action == "flip")
    {
        const auto part = partOf("part");
        if (current.findPart(part) == nullptr) fail("There is no part " + part + " in the layout.");
        else
        {
            orientCache.clear();
            const bool ok = action == "flip" ? edit([&](Layout& l, juce::String& e) { const auto* lp = l.findPart(part); return mfg::setOrientation(l, part, lp->orientX + 180.0, lp->orientY, e); })
                                             : edit([&](Layout& l, juce::String& e) { return mfg::setOrientation(l, part, (double) args.getProperty("orientX", 0), (double) args.getProperty("orientY", 0), e); });
            if (!ok) fail(statusText());
        }
    }
    else if (action == "set_pose" || action == "set_rotation" || action == "turn" || action == "place_on_plate" || action == "reset_orientation")
    {
        juce::StringArray ids;
        if (const auto* list = args["items"].getArray()) for (const auto& v : *list) ids.add(v.toString());
        else if (args.hasProperty("item")) ids.add(partOf("item"));
        for (const auto& id : ids) if (current.findItem(id) == nullptr) { fail("There is no item " + id + "."); return result; }
        if (ids.isEmpty()) { fail("item or items is required."); return result; }
        orientCache.clear();
        const bool allCopies = (bool) args.getProperty("allCopies", false);
        bool ok = true;
        if (action == "set_pose")
            ok = edit([&](Layout& l, juce::String& e)
            {
                const auto* i = l.findItem(ids[0]);
                return mfg::setPose(l, ids[0], args.hasProperty("x") ? (double) args["x"] : i->x, args.hasProperty("y") ? (double) args["y"] : i->y, args.hasProperty("z") ? (double) args["z"] : i->z, args.hasProperty("rotZ") ? (double) args["rotZ"] : i->rotZ, e);
            });
        else if (action == "set_rotation")
            ok = edit([&](Layout& l, juce::String& e)
            {
                const auto* i = l.findItem(ids[0]); auto r = mfg::rotationOf(*l.findPart(i->partId), *i);
                if (args.hasProperty("x")) r.x = (double) args["x"];
                if (args.hasProperty("y")) r.y = (double) args["y"];
                if (args.hasProperty("z")) r.z = (double) args["z"];
                return mfg::setItemRotation(l, ids, r, allCopies, e);
            });
        else if (action == "turn")
        {
            const auto axis = partOf("axis").toLowerCase();
            if (axis.length() != 1 || !juce::String("xyz").containsChar(axis[0])) fail("axis must be x, y or z.");
            else ok = edit([&](Layout& l, juce::String& e) { return mfg::turnItems(l, ids, (char) axis[0], (double) args.getProperty("degrees", 90), allCopies, e); });
        }
        else if (action == "place_on_plate") ok = edit([&](Layout& l, juce::String&) { mfg::placeOnPlate(l, ids); return true; });
        else ok = edit([&](Layout& l, juce::String& e) { return mfg::resetOrientation(l, ids, allCopies, e); });
        if (!ok) fail(statusText());
    }
    else if (action == "arrange") arrangeAll(false);
    else if (action == "tooltip")
    {
        const auto key = partOf("key"); const auto path = partOf("path");
        reply->setProperty("tooltips", tooltipReport(key, path));
        if (key.isNotEmpty() && reply->getProperty("tooltips")["shown"] == juce::var(false)) fail("No toolbar control called " + key + " shows a tooltip.");
    }
    else if (action == "export")
    {
        // The same export as the toolbar's, run synchronously (for automation and checks): path, bambu (default true), filament_map (text as in the panel).
        const auto* p = printer(); const auto path = partOf("path");
        std::map<juce::String, CadFilamentSlot> map;
        const auto mapText = args.hasProperty("filament_map") ? partOf("filament_map") : filaments.getText();
        if (p == nullptr || path.isEmpty()) { fail(p == nullptr ? "Choose a printer first." : "path is required."); return result; }
        if (!exporting::parseFilamentMap(mapText, map, error)) { fail(error); return result; }
        mfg::ExportOptions options; options.output = juce::File(path); options.overwrite = true; options.bambuCompatibility = args.hasProperty("bambu") ? (bool) args["bambu"] : bambuToggle.getToggleState();
        for (const auto& [name, slot] : effectiveFilamentMap(map)) { options.filamentSlotByMaterial[name] = slot.slot; options.externalByMaterial[name] = slot.external; }
        CadExportPlan plan;
        if (!mfg::planLayoutExport(document(), current, geometry, *p, options, plan, error)) { fail(error); return result; }
        const auto exported = exporting::run(plan);
        if (!exported.ok) fail(exported.error);
        else
        {
            juce::Array<juce::var> files, warnings; for (const auto& f : exported.files) files.add(f); for (const auto& w : exported.warnings) warnings.add(w);
            reply->setProperty("files", files); reply->setProperty("warnings", warnings);
            auto* slots = new juce::DynamicObject(); for (const auto& [name, slot] : options.filamentSlotByMaterial) slots->setProperty(juce::Identifier(name), slot);
            reply->setProperty("filamentSlots", juce::var(slots));
            juce::Array<juce::var> objects;   // every build item with the material and the filament number written for it
            for (const auto& part : plan.parts)
            {
                auto* o = new juce::DynamicObject(); const auto slot = options.filamentSlotByMaterial.find(part.materialName);
                o->setProperty("name", part.name); o->setProperty("material", part.materialName); o->setProperty("filament", slot != options.filamentSlotByMaterial.end() ? slot->second : 0);
                objects.add(juce::var(o));
            }
            reply->setProperty("objects", objects);
        }
    }
    else if (action == "set_filament_map")
    {
        filaments.setText(partOf("text"), juce::dontSendNotification); commitFilamentMap();
        std::map<juce::String, CadFilamentSlot> typed; if (!exporting::parseFilamentMap(partOf("text"), typed, error)) fail(error);
    }
    else if (action == "inspector_scroll") { const int y = partOf("position") == "end" ? inspector->getHeight() : (int) args.getProperty("y", 0); inspectorView.setViewPosition(0, y); }
    else if (action == "select_item") { juce::StringArray ids; if (const auto* list = args["items"].getArray()) for (const auto& v : *list) ids.add(v.toString()); else ids.add(partOf("item")); selectItems(ids); }
    else if (action == "select_part") { const auto part = partOf("part"); for (size_t i = 0; i < current.parts.size(); ++i) if (current.parts[i].partId == part) { partsList.selectRow((int) i); } }
    else if (action == "capture")
    {
        const auto path = partOf("path"); if (path.isEmpty()) { fail("path is required."); return result; }
        auto request = juce::JSON::parse(R"({"operation":"capture"})"); request.getDynamicObject()->setProperty("path", path);
        if (!view.controlCamera(request, error)) fail(error); else reply->setProperty("pending", true);
    }
    else if (action == "compose")
    {
        // Paints the workspace panels and overlay around a GPU capture of the scene (the capture must have finished).
        const auto gpuFile = juce::File(partOf("gpu")); const auto out = juce::File(partOf("path"));
        const auto image = juce::ImageFileFormat::loadFrom(gpuFile);
        if (!image.isValid() || out == juce::File()) { fail("The GPU capture is not available yet."); return result; }
        auto combined = createComponentSnapshot(getLocalBounds()); juce::Graphics g(combined);
        const auto area = getLocalArea(&view, view.getLocalBounds());
        g.drawImage(image, area.toFloat()); g.drawImageAt(view.createComponentSnapshot(view.getLocalBounds()), area.getX(), area.getY());
        if (auto* o = overlayComponent()) g.drawImageAt(o->createComponentSnapshot(o->getLocalBounds()), o->getX(), o->getY());
        out.deleteFile(); if (auto stream = out.createOutputStream()) juce::PNGImageFormat().writeImageToStream(combined, *stream);
    }
    else if (action == "sources_image")
    {
        const auto out = juce::File(partOf("path")); const auto image = sourcesDialogImage();
        out.deleteFile(); if (auto stream = out.createOutputStream()) juce::PNGImageFormat().writeImageToStream(image, *stream);
    }
    else if (action != "state") fail("Unknown layout action: " + action);

    // State.
    if (!reply->hasProperty("ok")) reply->setProperty("ok", true);
    reply->setProperty("status", statusText()); reply->setProperty("sourcesChosen", current.sourcesChosen); reply->setProperty("filamentMap", current.filamentMap);
    reply->setProperty("printer", current.printerId);
    { juce::Array<juce::var> printerList; for (const auto& p : catalog.all()) { auto* po = new juce::DynamicObject(); po->setProperty("id", p.id); po->setProperty("name", p.manufacturer + " " + p.model); po->setProperty("bedWidthMm", p.bedWidthMm); po->setProperty("bedDepthMm", p.bedDepthMm); po->setProperty("maxHeightMm", p.maxHeightMm); printerList.add(juce::var(po)); } reply->setProperty("printers", printerList); }
    juce::Array<juce::var> sources;
    std::set<juce::String> inLayout; for (const auto& p : current.parts) inLayout.insert(p.partId);
    for (const auto& info : mfg::listSources(document()))
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", info.id); o->setProperty("name", info.name); o->setProperty("kind", info.kind); o->setProperty("note", info.note); o->setProperty("selected", inLayout.count(info.id) != 0);
        sources.add(juce::var(o));
    }
    reply->setProperty("sources", sources);
    juce::Array<juce::var> parts;
    for (const auto& lp : current.parts)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", lp.partId); o->setProperty("name", partName(lp.partId)); o->setProperty("quantity", current.quantity(lp.partId));
        o->setProperty("orientX", lp.orientX); o->setProperty("orientY", lp.orientY); o->setProperty("inGeometry", geometry.count(lp.partId) != 0);
        juce::String state = "ok", message; for (const auto& s : sourceStatesCache) if (s.resolvedId == lp.partId || s.id == lp.partId) { state = s.state; message = s.message; }
        o->setProperty("sourceState", state); if (message.isNotEmpty()) o->setProperty("message", message);
        if (const auto found = geometry.find(lp.partId); found != geometry.end()) { o->setProperty("material", found->second.materialName); if (found->second.materialFrom.isNotEmpty()) o->setProperty("materialFrom", found->second.materialFrom); }
        if (const auto found = geometry.find(lp.partId); found != geometry.end()) { Bnd_Box box; BRepBndLib::AddOptimal(found->second.shape, box, false, false); double x0, y0, z0, x1, y1, z1; box.Get(x0, y0, z0, x1, y1, z1); juce::Array<juce::var> size { x1 - x0, y1 - y0, z1 - z0 }; o->setProperty("cadSizeMm", size); }
        parts.add(juce::var(o));
    }
    reply->setProperty("parts", parts);
    juce::Array<juce::var> items; const auto issues = (printer() != nullptr) ? mfg::evaluate(current, geometry, *printer()) : std::map<juce::String, int>();
    for (const auto& item : current.items)
    {
        auto* o = new juce::DynamicObject(); o->setProperty("id", item.id); o->setProperty("part", item.partId); o->setProperty("plate", item.plateId);
        o->setProperty("x", item.x); o->setProperty("y", item.y); o->setProperty("z", item.z); o->setProperty("rotZ", item.rotZ);
        if (const auto* lpr = current.findPart(item.partId)) { const auto r = mfg::rotationOf(*lpr, item); o->setProperty("rotX", r.x); o->setProperty("rotY", r.y); o->setProperty("rotation", r.z); }
        if (const auto found = issues.find(item.id); found != issues.end() && found->second != 0) o->setProperty("issues", mfg::describeIssues(found->second));
        if (const auto* lp = current.findPart(item.partId); lp != nullptr && geometry.count(item.partId) != 0)
        {
            const auto oriented = mfg::orientItem(geometry.at(item.partId), *lp, item);
            o->setProperty("printHeightMm", oriented.zMax - oriented.zMin);
        }
        items.add(juce::var(o));
    }
    reply->setProperty("items", items);
    juce::Array<juce::var> problems; for (const auto& p : problemsCache) { auto* o = new juce::DynamicObject(); o->setProperty("id", p.id); o->setProperty("message", p.message); problems.add(juce::var(o)); }
    reply->setProperty("problems", problems);
    return result;
}

// Layout changes are steps of the one document history, so undo and redo here are the document's undo and redo.
void CadLayoutWorkspace::undoRedo(bool redo)
{
    juce::String error;
    if (!(redo ? service->redo(error) : service->undo(error))) { showStatus(error, true); return; }
    syncFromDocument(false);
    showStatus(redo ? "Redone." : "Undone.");
}

void CadLayoutWorkspace::applyOrientation() { applyRotation(); }

void CadLayoutWorkspace::applyColourText()
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const auto text = colourHex.getText().trim();
    if (text.isEmpty()) { setOverride(std::nullopt); return; }
    juce::uint32 argb = 0;
    if (!mfg::colourFromText(text, argb)) { showStatus("Not a colour: use #RRGGBB, #RGB or a colour name.", true); return; }
    if (juce::Colour(argb) == effectiveColour(partId)) return;
    setOverride(argb);
}

void CadLayoutWorkspace::setOverride(std::optional<juce::uint32> colour)
{
    const auto types = activeParts(); if (types.isEmpty()) return;
    for (const auto& id : types) colourPreview.erase(id);
    edit([&](Layout& l, juce::String&) { for (const auto& id : types) if (auto* p = l.findPart(id)) p->colourOverride = colour; return true; });
}

namespace
{
// A live colour picker in a call-out: the scene follows while the colour is dragged and one command is stored when the call-out closes.
class ColourPopup final : public juce::ColourSelector, private juce::ChangeListener
{
public:
    ColourPopup(juce::Colour start, std::function<void(juce::Colour)> live, std::function<void(juce::Colour)> done)
        : juce::ColourSelector(juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace | juce::ColourSelector::editableColour, 4, 4), onLive(std::move(live)), onDone(std::move(done)), last(start)
    {
        setCurrentColour(start, juce::dontSendNotification); addChangeListener(this); setSize(300, 330);
    }
    ~ColourPopup() override { removeChangeListener(this); if (onDone) onDone(last); }
private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { last = getCurrentColour(); if (onLive) onLive(last); }
    std::function<void(juce::Colour)> onLive, onDone;
    juce::Colour last;
};
}

void CadLayoutWorkspace::chooseColour()
{
    const auto partId = selectedPartId(); if (partId.isEmpty()) return;
    const auto start = effectiveColour(partId);
    auto popup = std::make_unique<ColourPopup>(start,
        [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), partId](juce::Colour c) { if (safe == nullptr) return; safe->colourPreview[partId] = c.getARGB() | 0xff000000u; safe->updateColours(); safe->updateControls(); },
        [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), partId, start](juce::Colour c)
        {
            if (safe == nullptr) return;
            safe->colourPreview.erase(partId);
            if (c != start) safe->setOverride(c.getARGB() | 0xff000000u); else { safe->updateColours(); safe->updateControls(); }
        });
    juce::CallOutBox::launchAsynchronously(std::move(popup), pickColourButton.getScreenBounds(), nullptr);
}

void CadLayoutWorkspace::alignMenu()
{
    juce::PopupMenu menu;
    const char* names[] = { "Left edges", "Right edges", "Front edges", "Back edges", "Centre horizontally", "Centre vertically" };
    for (int i = 0; i < 6; ++i) menu.addItem(i + 1, names[i]);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&alignButton), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result <= 0) return;
        const mfg::Align modes[] = { mfg::Align::left, mfg::Align::right, mfg::Align::front, mfg::Align::back, mfg::Align::centreX, mfg::Align::centreY };
        safe->edit([safe, mode = modes[result - 1]](Layout& l, juce::String& e) { return mfg::alignItems(l, safe->geometry, safe->selected, mode, e); });
    });
}

void CadLayoutWorkspace::distributeMenu()
{
    juce::PopupMenu menu; menu.addItem(1, "Equal gaps left to right"); menu.addItem(2, "Equal gaps front to back");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&distributeButton), [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this)](int result)
    {
        if (safe == nullptr || result <= 0) return;
        safe->edit([safe, alongX = result == 1](Layout& l, juce::String& e) { return mfg::distributeItems(l, safe->geometry, safe->selected, alongX, e); });
    });
}

void CadLayoutWorkspace::editProfile()
{
    const auto* currentPrinter = printer(); if (currentPrinter == nullptr) return;
    auto* window = new juce::AlertWindow("Printer profile", "Save a custom profile (a built-in profile is saved as a copy under a new id).", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("id", currentPrinter->builtIn ? currentPrinter->id + "-custom" : currentPrinter->id, "Id");
    window->addTextEditor("manufacturer", currentPrinter->manufacturer, "Manufacturer"); window->addTextEditor("model", currentPrinter->model + (currentPrinter->builtIn ? " (custom)" : ""), "Model");
    window->addTextEditor("w", juce::String(currentPrinter->bedWidthMm), "Bed width mm"); window->addTextEditor("d", juce::String(currentPrinter->bedDepthMm), "Bed depth mm"); window->addTextEditor("h", juce::String(currentPrinter->maxHeightMm), "Max height mm");
    window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey)); window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const auto base = *currentPrinter;
    window->enterModalState(true, juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), window, base](int result)
    {
        if (safe == nullptr || result != 1) return;
        auto profile = base; profile.builtIn = false;
        profile.id = window->getTextEditorContents("id").trim(); profile.manufacturer = window->getTextEditorContents("manufacturer").trim(); profile.model = window->getTextEditorContents("model").trim();
        profile.bedWidthMm = window->getTextEditorContents("w").getDoubleValue(); profile.bedDepthMm = window->getTextEditorContents("d").getDoubleValue(); profile.maxHeightMm = window->getTextEditorContents("h").getDoubleValue();
        if (base.builtIn) { profile.sourceName = "User-defined (based on " + base.manufacturer + " " + base.model + ")"; }
        juce::String error;
        if (!safe->catalog.save(profile, error)) { safe->showStatus(error, true); return; }
        safe->printerBox.clear(juce::dontSendNotification);
        for (const auto& p : safe->catalog.all()) safe->printerBox.addItem(p.manufacturer + " " + p.model + (p.builtIn ? "" : " (custom)"), (int) (&p - safe->catalog.all().data()) + 1);
        safe->edit([id = profile.id](Layout& l, juce::String&) { l.printerId = id; return true; });
    }), true);
}

// A custom build surface is saved in the project (with the layout) and put on the active plate. Every field but the name is optional.
void CadLayoutWorkspace::editSurfaceDialog()
{
    const auto* p = printer(); if (p == nullptr) return;
    auto* window = new juce::AlertWindow("Custom build surface", "Describe the surface printed on. Leave a field empty when it is unknown; nothing is assumed. Sizes and temperatures are in mm and degrees C.", juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", {}, "Name"); window->addTextEditor("maker", {}, "Maker and model (optional)"); window->addTextEditor("coating", {}, "Surface material or coating (optional)");
    window->addTextEditor("compatible", {}, "Compatible materials (optional)"); window->addTextEditor("tmin", {}, "Bed temperature minimum (optional)"); window->addTextEditor("tmax", {}, "Bed temperature maximum (optional)");
    window->addTextEditor("w", {}, "Usable width mm (optional, default: the printer's bed)"); window->addTextEditor("d", {}, "Usable depth mm (optional)");
    window->addButton("Save and use", 1, juce::KeyPress(juce::KeyPress::returnKey)); window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    window->enterModalState(true, juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), window](int result)
    {
        if (safe == nullptr || result != 1) return;
        const auto* printer = safe->printer(); if (printer == nullptr) return;
        mfg::BuildSurface s; s.name = window->getTextEditorContents("name").trim();
        s.id = "custom-" + juce::String(s.name.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789").isEmpty() ? juce::String(juce::Time::currentTimeMillis()) : s.name.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789"));
        s.manufacturer = window->getTextEditorContents("maker").trim(); s.material = window->getTextEditorContents("coating").trim(); s.compatibleMaterials = window->getTextEditorContents("compatible").trim();
        s.tempMinC = window->getTextEditorContents("tmin").getDoubleValue(); s.tempMaxC = window->getTextEditorContents("tmax").getDoubleValue();
        s.usableWidthMm = window->getTextEditorContents("w").getDoubleValue(); s.usableDepthMm = window->getTextEditorContents("d").getDoubleValue();
        const auto plate = safe->activePlate; const auto& pr = *printer;
        safe->edit([&](Layout& l, juce::String& e) { return mfg::saveCustomSurface(l, s, e) && mfg::setPlateSurface(l, plate, s.id, pr, e); });
    }), true);
}

void CadLayoutWorkspace::chooseExport()
{
    const auto* p = printer(); if (p == nullptr) return;
    std::map<juce::String, CadFilamentSlot> map; juce::String error;
    if (!exporting::parseFilamentMap(filaments.getText(), map, error)) { showStatus(error, true); return; }
    const auto folder = document().file().existsAsFile() ? document().file().getParentDirectory() : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser>("Export manufacturing project", folder.getChildFile(document().file().existsAsFile() ? document().file().getFileNameWithoutExtension() + "-layout.3mf" : juce::String("layout.3mf")), "*.3mf");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting, [safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), map](const juce::FileChooser& c)
    {
        if (safe != nullptr && c.getResult() != juce::File()) safe->runExport(c.getResult(), map);
    });
}

std::map<juce::String, CadFilamentSlot> CadLayoutWorkspace::effectiveFilamentMap(const std::map<juce::String, CadFilamentSlot>& typed) const
{
    auto map = typed; std::map<juce::String, int> numbers; for (const auto& [name, slot] : typed) numbers[name] = slot.slot;
    for (const auto& [name, number] : mfg::defaultFilamentNumbers(current, geometry, numbers)) { CadFilamentSlot slot; slot.slot = number; map[name] = slot; }
    return map;
}

void CadLayoutWorkspace::runExport(const juce::File& file, const std::map<juce::String, CadFilamentSlot>& map)
{
    const auto* p = printer(); if (p == nullptr) return;
    mfg::ExportOptions options; options.output = file; options.overwrite = true; options.bambuCompatibility = bambuToggle.getToggleState();
    for (const auto& [name, slot] : effectiveFilamentMap(map)) { options.filamentSlotByMaterial[name] = slot.slot; options.externalByMaterial[name] = slot.external; }
    auto plan = std::make_shared<CadExportPlan>(); juce::String error;
    if (!mfg::planLayoutExport(document(), current, geometry, *p, options, *plan, error)) { showStatus(error, true); return; }
    showStatus("Exporting...", false); exportButton.setEnabled(false);
    std::thread([safe = juce::Component::SafePointer<CadLayoutWorkspace>(this), plan]
    {
        const auto result = exporting::run(*plan);
        juce::MessageManager::callAsync([safe, result]
        {
            if (safe == nullptr) return;
            safe->exportButton.setEnabled(true);
            if (!result.ok) { safe->showStatus(result.error, true); return; }
            safe->showStatus("Saved " + result.files.joinIntoString(", ") + (result.warnings.isEmpty() ? juce::String() : "\n" + result.warnings.joinIntoString("  ")), false);
        });
    }).detach();
}

//==============================================================================
// Real-window acceptance check: the towel-holder layout in the 3-D workspace, GPU captures, and the interaction paths
// (synthetic pointer events to the viewport; native pointer input is not claimed).
namespace
{
class LayoutWorkspaceCheck final : private juce::Timer
{
public:
    explicit LayoutWorkspaceCheck(std::function<void(bool, juce::var)> done) : completion(std::move(done))
    {
        folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/layout-workspace-check"); folder.createDirectory();
        service = std::make_shared<CadCommandService>();
        juce::String e, a, b;
        const bool built = service->createBox(80, 30, 25, a, e) && service->createBox(30, 60, 25, b, e) && service->booleanOp("union", a, b, housingId, e) && service->rename(housingId, "Towel holder housing", e)
                           && service->createBox(50, 30, 12, insertId, e) && service->setPlacement(insertId, 120, 0, 0, 0, 0, 0, e) && service->rename(insertId, "Flexible insert", e);
        check(built, "towel-holder assembly built: " + e);
        const auto catalogFile = folder.getChildFile("catalog.json"); catalogFile.deleteFile(); service->setCatalogFile(catalogFile);
        const auto args = [](std::initializer_list<std::pair<const char*, juce::var>> items) { auto* o = new juce::DynamicObject(); for (const auto& i : items) o->setProperty(i.first, i.second); return juce::var(o); };
        const auto listing = service->catalogCommand(args({ { "action", "list" } }));
        juce::var petg, tpu;
        if (const auto* list = listing["catalog"]["materials"].getArray()) for (const auto& m : *list) { if (m["name"].toString() == "PETG - Standard") petg = m; if (m["name"].toString() == "TPU 95A") tpu = m; }
        check((bool) service->catalogCommand(args({ { "action", "useMaterial" }, { "material", petg["id"] }, { "feature", housingId } }))["ok"] && (bool) service->catalogCommand(args({ { "action", "useMaterial" }, { "material", tpu["id"] }, { "feature", insertId } }))["ok"], "PETG on the housing and TPU 95A on the insert");
        check(service->document().setAppearanceColour(housingId, metallicBlue, e) && service->document().setAppearanceColour(insertId, black, e), "metallic blue and black appearance colours");
        // 14 housings and 8 inserts, arranged, saved in the document before the workspace opens.
        mfg::Geometry geometry; check(mfg::extractParts(service->document(), geometry, e), "parts extracted: " + e);
        const auto printer = *mfg::PrinterCatalog().find("bambu-p2s");
        auto layout = mfg::createFromParts(geometry, printer); juce::String le;
        mfg::setQuantity(layout, housingId, 14, layout.plates.front().id, le); mfg::setQuantity(layout, insertId, 8, layout.plates.front().id, le); mfg::arrange(layout, geometry, printer, false);
        check(service->document().setManufacturingLayout(layout, e), "layout with several plates stored");
        workspace = std::make_unique<CadLayoutWorkspace>(service);
        window = std::make_unique<juce::DocumentWindow>("Manufacturing Layout check", juce::Colours::darkgrey, 0);
        window->setUsingNativeTitleBar(true); window->setContentNonOwned(workspace.get(), false); window->setBounds(40, 40, 1480, 920); window->setVisible(true);
        steps = {
            [this] { return waitForGl(); },
            [this] { return dataChecks(); },
            [this] { return capture("all-plates"); },
            [this] { return analyseAll(); },
            [this] { workspace->focusPlate(1); return true; },
            [this] { return capture("plate-2"); },
            [this] { return analyseFocus(); },
            [this] { workspace->showAllPlates(); return true; },
            [this] { return interactionTwo(); },
            [this] { return interactionThree(); },
            [this] { return capture("after-edits"); },
            [this] { return keysAndHistory(); },
            [this] { return restoreAndQuantities(); },
            [this] { return namesAndExport(); },
            [this] { return gridFrame(); },
            [this] { return gridZoomedIn(); },
            [this] { return capture("grid-zoomed-in"); },
            [this] { workspace->showAllPlates(); stillTicks = 0; lastCamera = {}; return true; },
            [this] { return gridZoomedOut(); },
            [this] { return capture("plates-all"); },
            [this] { return toolbarChecks(); },
            [this] { return shotSurfaces(true); },
            [this] { return tabTexts(); },
            [this] { return viewTop(); },
            [this] { return settled(); },
            [this] { return topOrientation(); },
            [this] { return capture("plate-top"); },
            [this] { return viewIso(); },
            [this] { return settled(); },
            [this] { return capture("plate-iso"); },
            [this] { workspace->viewport().frameBox({ 312.0f, 4.0f, 0.0f }, { 342.0f, 34.0f, 4.0f }); stillTicks = 0; lastCamera = {}; return true; },
            [this] { return settled(); },
            [this] { return capture("grid-closeup"); },
            [this] { workspace->showAllPlates(); stillTicks = 0; lastCamera = {}; return true; },
            [this] { return settled(); },
            [this] { return capture("plates-multi"); },
            [this] { return shotSurfaces(false); },
            [this] { return unitsStart(); },
            [this] { return unitsAndSurfaces(); },
            [this] { finish(); return true; },
        };
        startTimerHz(20);
    }

private:
    static juce::MouseEvent event(juce::Component& c, juce::Point<float> p, int mods, juce::Point<float> down) { return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(mods), 1, 0, 0, 0, 0, &c, &c, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, true); }
    void check(bool ok, const juce::String& name) { auto* v = new juce::DynamicObject(); v->setProperty("name", name); v->setProperty("ok", ok); checks.add(v); if (!ok) ++failures; }
    juce::Image load(const juce::String& name) { return juce::ImageFileFormat::loadFrom(folder.getChildFile(name + ".gpu.png")); }
    bool capture(const juce::String& name)
    {
        if (!capturing)
        {
            folder.getChildFile(name + ".gpu.png").deleteFile();
            auto args = juce::JSON::parse(R"({"operation":"capture"})"); args.getDynamicObject()->setProperty("path", folder.getChildFile(name + ".gpu.png").getFullPathName());
            juce::String e; if (!workspace->viewport().controlCamera(args, e)) { error = e; return false; }
            capturing = true; return false;
        }
        const auto image = load(name);
        if (!image.isValid()) return false;
        capturing = false;
        // The scene as the GPU drew it, with the workspace panels and overlay painted around and over it.
        auto combined = workspace->createComponentSnapshot(workspace->getLocalBounds()); juce::Graphics g(combined);
        const auto view = workspace->getLocalArea(&workspace->viewport(), workspace->viewport().getLocalBounds());
        g.drawImage(image, view.toFloat()); g.drawImageAt(workspace->viewport().createComponentSnapshot(workspace->viewport().getLocalBounds()), view.getX(), view.getY());
        if (auto* overlay = workspace->overlayComponent()) g.drawImageAt(overlay->createComponentSnapshot(overlay->getLocalBounds()), overlay->getX(), overlay->getY());
        if (auto out = folder.getChildFile(name + ".png").createOutputStream()) { out->setPosition(0); out->truncate(); juce::PNGImageFormat().writeImageToStream(combined, *out); }
        lastImage = image;
        return true;
    }
    bool waitForGl() { return workspace->viewport().diagnostics().contains("OpenGL ") && workspace->poseSnapshot() != nullptr; }
    bool dataChecks()
    {
        const auto scene = workspace->sceneSnapshot(); const auto pose = workspace->poseSnapshot(); const auto& layout = workspace->layout();
        int plateMeshes = 0, frames = 0, parts = 0;
        if (scene != nullptr) for (const auto& m : scene->meshes) { if (m.featureId.startsWith("plate:")) ++plateMeshes; if (m.featureId.startsWith("frame:")) ++frames; if (m.featureId.startsWith("part:")) ++parts; }
        check(scene != nullptr && layout.plates.size() >= 2 && plateMeshes == (int) layout.plates.size() && frames == plateMeshes && parts == 2, "the 3-D scene has a build plate surface and frame for every plate and the two part meshes (" + juce::String(plateMeshes) + " plates, " + juce::String((int) layout.plates.size()) + " in the layout)");
        check(pose != nullptr && pose->instances.size() == layout.items.size() && layout.items.size() == 22 && pose->instancedFeatures.size() == 2, "every one of the 22 copies is placed in the scene as an instance of its part");
        bool colours = true; for (const auto& item : layout.items) colours = colours && workspace->displayedColour(item.id) == juce::Colour(item.partId == housingId ? metallicBlue : black);
        check(colours, "the housing copies are metallic blue and the insert copies black in the scene");
        // Every copy rests on its plate: transform the part's own points by the instance matrix and compare with the plate's rectangle.
        mfg::Geometry geometry; juce::String ge; mfg::extractParts(service->document(), geometry, ge);
        bool onPlates = pose != nullptr && !geometry.empty(); int checked = 0; double worstOut = 0.0; const auto printer = *mfg::PrinterCatalog().find(layout.printerId);   // a copy: the catalog is a temporary
        if (pose != nullptr) for (const auto& i : pose->instances)
        {
            const auto* item = layout.findItem(i.instanceId); const auto g = geometry.find(item != nullptr ? item->partId : juce::String());
            if (item == nullptr || g == geometry.end()) { onPlates = false; continue; }
            const auto origin = workspace->plateWorldOrigin(layout.plateIndex(item->plateId));
            double lo[3] { 1e9, 1e9, 1e9 }, hi[3] { -1e9, -1e9, -1e9 };
            for (const auto& p : g->second.points)
            {
                const double v[3] { i.matrix[0] * p.X() + i.matrix[4] * p.Y() + i.matrix[8] * p.Z() + i.matrix[12], i.matrix[1] * p.X() + i.matrix[5] * p.Y() + i.matrix[9] * p.Z() + i.matrix[13], i.matrix[2] * p.X() + i.matrix[6] * p.Y() + i.matrix[10] * p.Z() + i.matrix[14] };
                for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], v[k]); hi[k] = std::max(hi[k], v[k]); }
            }
            const double out = std::max({ origin.first - lo[0], hi[0] - (origin.first + printer.bedWidthMm), origin.second - lo[1], hi[1] - (origin.second + printer.bedDepthMm), std::abs(lo[2]), 0.0 });
            worstOut = std::max(worstOut, out); onPlates = onPlates && out < 0.01 && hi[2] <= printer.maxHeightMm; ++checked;
        }
        check(onPlates && checked == 22, "all 22 copies rest on their plates (lowest point at 0, footprint inside the plate); worst deviation " + juce::String(worstOut, 4) + " mm");
        check(!workspace->viewport().guideEnabled("floor"), "the plates replace the default floor grid");
        return true;
    }
    bool analyseAll()
    {
        int blue = 0, nearBlack = 0, plate = 0; const auto image = lastImage;
        for (int y = 0; y < image.getHeight(); y += 2) for (int x = 0; x < image.getWidth(); x += 2)
        {
            const auto c = image.getPixelAt(x, y);
            if (c.getBlue() > 90 && c.getBlue() > 1.35f * c.getRed() && c.getBlue() > 1.15f * c.getGreen()) ++blue;
            else if (c.getRed() < 14 && c.getGreen() < 14 && c.getBlue() < 14) ++nearBlack;
            else if (std::abs(c.getRed() - c.getGreen()) < 14 && std::abs(c.getGreen() - c.getBlue()) < 18 && c.getRed() > 36 && c.getRed() < 120) ++plate;
        }
        check(blue > 400, "the GPU image shows metallic blue housings (" + juce::String(blue) + " sampled pixels)");
        check(nearBlack > 100, "the GPU image shows black inserts (" + juce::String(nearBlack) + " sampled pixels)");
        check(plate > 4000, "the GPU image shows grey build plate surfaces (" + juce::String(plate) + " sampled pixels)");
        return true;
    }
    bool analyseFocus()
    {
        const auto camera = workspace->viewport().cameraState(); const auto origin = workspace->plateWorldOrigin(1); const auto p = *mfg::PrinterCatalog().find(workspace->layout().printerId);
        const double tx = camera["targetX"], ty = camera["targetY"];
        check(tx >= origin.first && tx <= origin.first + p.bedWidthMm && ty >= origin.second && ty <= origin.second + p.bedDepthMm && workspace->activePlateId() == workspace->layout().plates[1].id,
              "focusing plate 2 centres the camera on that plate (target " + juce::String(tx, 1) + ", " + juce::String(ty, 1) + "; plate x " + juce::String(origin.first, 1) + ".." + juce::String(origin.first + p.bedWidthMm, 1) + "; active " + workspace->activePlateId() + ")");
        return true;
    }
    // Pointer events to the real viewport: pick, select and drag a housing, then check the committed layout.
    bool interactionTwo()
    {
        auto& view = workspace->viewport(); const auto& layout = workspace->layout();
        juce::String target; for (const auto& i : layout.items) if (i.partId == housingId) { target = i.id; break; }
        const auto world = workspace->itemCentreWorld(target); juce::Point<float> screen;
        const bool visible = view.worldToScreen(world, screen);
        const auto picked = visible ? view.pickBody(screen) : juce::String();
        check(visible && picked == target, "a click on a part in the 3-D view picks that exact copy (picked '" + picked + "', expected '" + target + "')");
        const auto before = *layout.findItem(target);
        const auto serialBefore = service->document().manufacturingRevision();
        view.mouseDown(event(view, screen, juce::ModifierKeys::leftButtonModifier, screen));
        check(workspace->selectedItems().contains(target) && workspace->selectedItems().size() == 1, "pressing on the part selects it");
        view.mouseDrag(event(view, screen + juce::Point<float>(30.0f, 0.0f), juce::ModifierKeys::leftButtonModifier, screen));
        view.mouseUp(event(view, screen + juce::Point<float>(30.0f, 0.0f), 0, screen));
        const auto after = workspace->layout().findItem(target);
        check(after != nullptr && service->document().manufacturingRevision() > serialBefore && (std::abs(after->x - before.x) > 1.0 || std::abs(after->y - before.y) > 1.0) && after->plateId == before.plateId, "dragging the part moves it on its plate as one document command");
        moved = target;
        return true;
    }
    bool interactionThree()
    {
        auto& view = workspace->viewport(); const auto layout = workspace->layout();
        const auto* item = layout.findItem(moved);
        if (item == nullptr) { check(false, "the dragged part still exists"); return true; }
        const auto targetPlateId = item->plateId == layout.plates.front().id ? layout.plates.back().id : layout.plates.front().id;
        const auto a = workspace->plateWorldOrigin(layout.plateIndex(item->plateId)), b = workspace->plateWorldOrigin(layout.plateIndex(targetPlateId));
        const std::array<float, 3> delta { (float) (b.first - a.first), (float) (b.second - a.second), 0.0f };   // the same spot, one plate over
        view.onObjectPressed(moved, juce::ModifierKeys());
        view.onObjectDragged(moved, delta, true);
        const auto* dropped = workspace->layout().findItem(moved);
        check(dropped != nullptr && dropped->plateId == targetPlateId, "dropping a part over another plate moves it to that plate");
        const auto rotBefore = workspace->layout().findItem(moved)->rotZ;
        Viewport3D::Manipulation turn; turn.rotate = true; turn.axis = 2; turn.amount = juce::MathConstants<double>::halfPi;
        check(view.onManipulated(turn) && std::abs(std::fmod(workspace->layout().findItem(moved)->rotZ - rotBefore + 360.0, 360.0) - 90.0) < 1e-6, "the rotate gizmo turns the part 90 degrees about Z");
        const int count = (int) workspace->layout().items.size();
        workspace->duplicateSelected(); check((int) workspace->layout().items.size() == count + 1, "duplicating adds one instance");
        workspace->deleteSelected(); check((int) workspace->layout().items.size() == count, "deleting removes the instance");
        juce::String e; const bool undone = service->undo(e) && service->undo(e);
        check(undone, "layout edits undo through the document: " + e);
        workspace->refresh(true);
        workspace->selectItems(juce::StringArray(moved)); view.onObjectPressed(moved, juce::ModifierKeys()); view.onObjectDragged(moved, { 5000.0f, 0.0f, 0.0f }, true);
        check(workspace->statusText().contains("need attention"), "a part dropped outside a plate is flagged: " + workspace->statusText());
        service->undo(e); workspace->refresh(true);
        return true;
    }
    // Keys go through the window's own key dispatch (focused component, its parents, then the top-level key listeners),
    // the same path a physical key press takes after the window has decoded it.
    bool press(const juce::KeyPress& key) { auto* peer = workspace->getPeer(); return peer != nullptr && peer->handleKeyPress(key); }
    static juce::KeyPress ctrl(int code, bool shift = false) { return juce::KeyPress(code, juce::ModifierKeys::ctrlModifier | (shift ? juce::ModifierKeys::shiftModifier : 0), (juce::juce_wchar) code); }
    int quantityOf(const juce::String& id) const { return workspace->layout().quantity(id); }
    void typeQuantity(const juce::String& text)
    {
        auto& field = workspace->quantityField();
        field.setText(text, juce::dontSendNotification);
        lastReturnConsumed = submit(field);   // the editor's own Return handling (the test window cannot hold OS keyboard focus)
    }
    // Return in a text editor: the editor consumes the key and posts its "return pressed" message, which only arrives on a later message-loop
    // turn; the handler is called here as well (it is idempotent) so the result can be checked in the same step.
    static bool submit(juce::TextEditor& editor)
    {
        const bool consumed = editor.keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
        if (editor.onReturnKey) editor.onReturnKey();
        return consumed;
    }
    bool lastReturnConsumed = false;

    // Issue 3: Delete and Ctrl+Z / Ctrl+Y by key, with focus in the viewport and with focus nowhere.
    bool keysAndHistory()
    {
        auto& view = workspace->viewport(); const auto& layout = workspace->layout();
        juce::String target; for (const auto& i : layout.items) if (i.partId == housingId) { target = i.id; break; }
        const auto before = *layout.findItem(target); const int count = (int) layout.items.size(), housings = quantityOf(housingId);
        workspace->selectItems(juce::StringArray(target)); view.grabKeyboardFocus();
        check(press(juce::KeyPress(juce::KeyPress::deleteKey)) && (int) workspace->layout().items.size() == count - 1 && workspace->layout().findItem(target) == nullptr, "the Delete key removes the selected copy");
        check(press(ctrl('Z')) && (int) workspace->layout().items.size() == count && quantityOf(housingId) == housings, "Ctrl+Z restores the deleted copy and the quantity");
        const auto* back = workspace->layout().findItem(target);
        check(back != nullptr && back->plateId == before.plateId && std::abs(back->x - before.x) < 1e-6 && std::abs(back->y - before.y) < 1e-6 && std::abs(back->rotZ - before.rotZ) < 1e-6, "the restored copy has its old plate, position and rotation");
        check(press(ctrl('Y')) && (int) workspace->layout().items.size() == count - 1, "Ctrl+Y redoes the deletion");
        check(press(ctrl('Z')) && (int) workspace->layout().items.size() == count, "Ctrl+Z restores it again");
        // Focus on nothing at all (e.g. after a dialog or a button click): the history keys still reach the workspace.
        workspace->selectItems(juce::StringArray(target)); view.grabKeyboardFocus(); press(juce::KeyPress(juce::KeyPress::deleteKey));
        juce::Component::unfocusAllComponents();
        check(press(ctrl('Z')) && (int) workspace->layout().items.size() == count, "Ctrl+Z works when no component has keyboard focus");
        // Focus in the parts list: the list passes the keys on.
        workspace->selectItems(juce::StringArray(target)); view.grabKeyboardFocus(); press(juce::KeyPress(juce::KeyPress::deleteKey));
        workspace->partsListBox().grabKeyboardFocus();
        check(press(ctrl('Z')) && (int) workspace->layout().items.size() == count, "Ctrl+Z works with keyboard focus in the parts list");
        // Delete everything, then undo the whole deletion in one step.
        juce::StringArray all; for (const auto& i : workspace->layout().items) all.add(i.id);
        workspace->selectItems(all); view.grabKeyboardFocus();
        check(press(juce::KeyPress(juce::KeyPress::deleteKey)) && workspace->layout().items.empty(), "deleting every copy empties the layout");
        check(press(ctrl('Z')) && (int) workspace->layout().items.size() == count, "one Ctrl+Z restores every deleted copy with its placement");
        const auto buttonState = workspace->statusText();
        return true;
    }

    // Issues 1, 2, 4: restoring from an empty layout, typed quantities, and quantity steps on several component types.
    bool restoreAndQuantities()
    {
        auto& view = workspace->viewport();
        juce::StringArray all; for (const auto& i : workspace->layout().items) all.add(i.id);
        workspace->selectItems(all); view.grabKeyboardFocus(); press(juce::KeyPress(juce::KeyPress::deleteKey));
        check(workspace->layout().items.empty() && workspace->statusText().contains("Add parts"), "an empty layout tells the user how to get the parts back: " + workspace->statusText());
        workspace->addPartsToolbarButton().onClick();
        check(quantityOf(housingId) == 1 && quantityOf(insertId) == 1 && workspace->layout().items.size() == 2, "Add parts puts one copy of every CAD part back from an empty layout");
        // Select the housing in the parts list and type 50.
        const auto rowOf = [&](const juce::String& id) { for (size_t i = 0; i < workspace->layout().parts.size(); ++i) if (workspace->layout().parts[i].partId == id) return (int) i; return -1; };
        workspace->partsListBox().selectRow(rowOf(housingId), false, true);
        typeQuantity("50");
        check(quantityOf(housingId) == 50 && quantityOf(insertId) == 1 && (int) workspace->layout().items.size() == 51, "typing 50 and pressing Return makes 50 copies at once (housings " + juce::String(quantityOf(housingId)) + ", inserts " + juce::String(quantityOf(insertId)) + "; Return consumed " + juce::String((int) lastReturnConsumed) + "; active types " + juce::String(workspace->activeParts().size()) + "; field enabled " + juce::String((int) workspace->quantityField().isEnabled()) + "; status: " + workspace->statusText() + ")");
        check(workspace->quantityField().getText() == "50", "the quantity field shows 50");
        typeQuantity("1000");
        check(quantityOf(housingId) == 50 && workspace->statusText().contains("0 to 999"), "an out-of-range quantity is refused with a message");
        typeQuantity("0");
        check(quantityOf(housingId) == 0 && quantityOf(insertId) == 1, "typing 0 removes every copy of that component only");
        check(press(ctrl('Z')) && quantityOf(housingId) == 50, "Ctrl+Z undoes a typed quantity");
        // Two component types, each 7 copies, then + once.
        juce::SparseSet<int> both; both.addRange({ 0, (int) workspace->layout().parts.size() });
        workspace->partsListBox().setSelectedRows(both, juce::sendNotification);
        check(workspace->quantityField().getText().isEmpty() && workspace->quantityField().isEnabled(), "mixed quantities leave the field empty ('mixed')");
        typeQuantity("7");
        check(quantityOf(housingId) == 7 && quantityOf(insertId) == 7, "a typed quantity applies to every selected component type");
        workspace->quantityPlusButton().onClick();
        check(quantityOf(housingId) == 8 && quantityOf(insertId) == 8, "+ with two component types selected raises both from 7 to 8");
        workspace->quantityPlusButton().onClick();
        // Selecting one copy of each in the scene (as Ctrl-click does) behaves the same way.
        juce::StringArray one; for (const auto& id : { housingId, insertId }) for (const auto& i : workspace->layout().items) if (i.partId == id) { one.add(i.id); break; }
        workspace->selectItems(one);
        check(workspace->activeParts().size() == 2 && workspace->statusText().isNotEmpty(), "selecting a copy of each type in the scene makes both active");
        workspace->quantityPlusButton().onClick();
        check(quantityOf(housingId) == 10 && quantityOf(insertId) == 10, "+ works the same for a selection made in the scene");
        // Different counts keep their difference when stepped.
        workspace->selectItems(juce::StringArray(one[0])); typeQuantity("3"); workspace->selectItems(one); workspace->quantityPlusButton().onClick();
        check(quantityOf(housingId) == 4 && quantityOf(insertId) == 11, "mixed counts each step by one (3 -> 4 and 10 -> 11)");
        return true;
    }

    // Issue 5: manufacturing names; the CAD features keep their own names and the names survive an update from CAD and the export.
    bool namesAndExport()
    {
        auto& field = workspace->nameField();
        workspace->partsListBox().selectRow(0, false, true);
        const auto partId = workspace->layout().parts[0].partId;
        const auto cadName = service->document().find(partId)->name;
        field.setText("Towel bar housing", juce::dontSendNotification); submit(field);
        const auto* part = workspace->layout().findPart(partId);
        check(part != nullptr && part->name == "Towel bar housing", "the manufacturing name is stored in the layout");
        check(service->document().find(partId)->name == cadName, "the CAD feature keeps its own name ('" + cadName + "')");
        workspace->updateFromCad();
        const auto* kept = workspace->layout().findPart(partId);
        check(kept != nullptr && kept->name == "Towel bar housing", "the name stays with its source part after Update from CAD");
        mfg::Geometry geometry; juce::String ge; mfg::extractParts(service->document(), geometry, ge);
        const auto printer = *mfg::PrinterCatalog().find(workspace->layout().printerId);
        mfg::ExportOptions options; options.output = folder.getChildFile("named.3mf"); CadExportPlan plan; juce::String pe;
        check(mfg::planLayoutExport(service->document(), workspace->layout(), geometry, printer, options, plan, pe) && !plan.sources.empty() && [&] { for (const auto& s : plan.sources) if (s.id == partId) return s.name == "Towel bar housing"; return false; }(), "the export object carries the manufacturing name: " + pe);
        field.setText({}, juce::dontSendNotification); submit(field);
        check(workspace->layout().findPart(partId)->name.isEmpty(), "clearing the field shows the CAD name again");
        return true;
    }

    //---- Addendum: coordinate grid, units, build surfaces, information cards, persistence ----
    bool poll(const std::function<bool()>& condition, const juce::String& what)
    {
        if (condition()) { attempts = 0; return true; }
        if (++attempts > 80) { attempts = 0; check(false, "timed out waiting for " + what); return true; }
        return false;
    }
    // Printed grid strips of plate 0 (its origin is the world origin; plate 1 starts beyond x = 300).
    using Strip = CadLayoutWorkspace::GridStrip;
    std::vector<Strip> plateStrips(bool vertical) const
    {
        std::vector<Strip> out;
        for (const auto& l : workspace->gridStrips()) if (l.plate == 0 && l.vertical == vertical) out.push_back(l);
        return out;
    }
    static int countTier(const std::vector<Strip>& strips, int tier) { int n = 0; for (const auto& l : strips) if (l.tier == tier) ++n; return n; }
    static const Strip* stripAt(const std::vector<Strip>& strips, double mm) { for (const auto& l : strips) if (std::abs(l.position - mm) < 1e-3) return &l; return nullptr; }
    // The scene meshes whose id starts with a prefix, for the plate whose id is given.
    std::vector<const CadMesh*> meshesOf(const juce::String& prefix, const juce::String& plateId) const
    {
        std::vector<const CadMesh*> out; const auto scene = workspace->sceneSnapshot();
        if (scene != nullptr) for (const auto& m : scene->meshes) if (m.featureId.startsWith(prefix) && m.featureId.endsWith(plateId)) out.push_back(&m);
        return out;
    }
    void frameCorner() { workspace->viewport().frameBox({ 0.0f, 0.0f, 0.0f }, { 20.0f, 20.0f, 5.0f }); }

    bool gridFrame() { frameCorner(); return true; }
    bool gridZoomedIn()
    {
        if (!poll([&] { return plateStrips(true).size() == 257; }, "1 mm grid lines when zoomed in (have " + juce::String((int) plateStrips(true).size()) + ")")) return false;
        const auto vertical = plateStrips(true), horizontal = plateStrips(false);
        check(vertical.size() == 257 && horizontal.size() == 257, "zoomed in, plate 0 has a printed line every 1 mm in both directions (257 + 257)");
        const auto* axisY = stripAt(vertical, 0.0); const auto* major = stripAt(vertical, 10.0); const auto* reference = stripAt(vertical, 50.0); const auto* minor = stripAt(vertical, 1.0); const auto* major2 = stripAt(vertical, 120.0);
        check(minor != nullptr && minor->tier == 1 && major != nullptr && major->tier == 2 && major2 != nullptr && major2->tier == 2 && reference != nullptr && reference->tier == 3, "1 mm lines are minor, 10 mm lines major and 50 mm lines stronger reference lines");
        const auto* axisX = stripAt(horizontal, 0.0);
        check(axisX != nullptr && axisY != nullptr && axisX->tier == 4 && axisY->tier == 5, "the X axis (y = 0) and the Y axis (x = 0) are their own tiers through the (0, 0) origin");
        const auto plateId = workspace->layout().plates.front().id;
        const auto colourOf = [&](int tier) { return workspace->displayedColour("grid" + juce::String(tier) + ":" + plateId); };
        check(colourOf(4) != colourOf(5) && colourOf(4).getRed() > 200 && colourOf(5).getGreen() > 150 && colourOf(1) != colourOf(2) && colourOf(2) != colourOf(3), "the X axis is red, the Y axis green and the three line tiers differ in strength");
        // The grid is surface geometry: flat strips just above the plate top, within the printable area, and parts' own meshes are separate.
        bool onSurface = true, clipped = true; int gridMeshes = 0;
        for (int t = 1; t <= 5; ++t) for (const auto* m : meshesOf("grid" + juce::String(t) + ":", plateId)) { ++gridMeshes; for (size_t i = 0; i + 5 < m->vertices.size(); i += 6) { const float x = m->vertices[i], y = m->vertices[i + 1], z = m->vertices[i + 2]; onSurface = onSurface && z > 0.0f && z < 0.25f; clipped = clipped && x >= -1e-4f && x <= 256.0001f && y >= -1e-4f && y <= 256.0001f; } }
        check(gridMeshes >= 5 && onSurface, "the grid is geometry lying on the plate surface (" + juce::String(gridMeshes) + " strip meshes, all within 0.25 mm of the top)");
        check(clipped, "every grid strip is clipped to the printable surface");
        // The plate is an object: a body with a rim around the surface and an identification tab outside the printable area.
        const auto bodies = meshesOf("frame:", plateId), labels = meshesOf("label:", plateId), tabs = meshesOf("tab:", plateId);
        float minX = 1e9f, maxX = -1e9f, labelMin = 1e9f; bool bodyOk = bodies.size() == 1;
        if (bodyOk) for (size_t i = 0; i + 5 < bodies[0]->vertices.size(); i += 6) { minX = juce::jmin(minX, bodies[0]->vertices[i]); maxX = juce::jmax(maxX, bodies[0]->vertices[i]); }
        for (const auto* m : labels) for (size_t i = 0; i + 5 < m->vertices.size(); i += 6) labelMin = juce::jmin(labelMin, m->vertices[i]);
        check(bodyOk && minX < -5.0f && maxX > 261.0f && tabs.size() == 1 && labels.size() == 1 && labelMin > 256.0f, "each plate has a body larger than its printable surface and an identification tab outside it");
        // Numbers and ticks are engraved on the rim: 0..25 along the bottom edge, 1..25 up the left edge (the origin is numbered once), each at 10 mm times its value.
        int bottom = 0, left = 0, zeroes = 0; bool aligned = true;
        for (const auto& r : workspace->rimNumbers()) if (r.plate == 0) { (r.bottom ? bottom : left) += 1; if (r.text == "0") ++zeroes; aligned = aligned && std::abs(r.text.getDoubleValue() * 10.0 - r.position) < 1e-6; }
        check(bottom == 26 && left == 25 && zeroes == 1 && aligned, "rim numbering: " + juce::String(bottom) + " numbers on the bottom edge, " + juce::String(left) + " on the left edge, one zero at the origin, each at 10 mm x its value");
        bool onRim = true; int marks = 0;
        for (const auto* m : meshesOf("rim:", plateId)) { ++marks; for (size_t i = 0; i + 5 < m->vertices.size(); i += 6) { const float x = m->vertices[i], y = m->vertices[i + 1], z = m->vertices[i + 2]; onRim = onRim && (x <= 1e-3f || y <= 1e-3f) && x >= -7.5f && y >= -7.5f && z > -0.4f && z < -0.2f; } }
        check(marks == 1 && onRim, "the ticks and numbers are geometry on the bottom and left rim, outside the printable surface");
        savedVertical = (int) vertical.size();
        return true;
    }
    bool settled()
    {
        // The camera glides to a new view; it has arrived when the same camera state shows on 6 consecutive ticks.
        const auto camera = juce::JSON::toString(workspace->viewport().cameraState(), true);
        stillTicks = camera == lastCamera ? stillTicks + 1 : 0; lastCamera = camera;
        return stillTicks >= 6;
    }
    bool gridZoomedOut()
    {
        if (!settled()) return false;
        if (!poll([&] { return countTier(plateStrips(true), 1) == 0 && !plateStrips(true).empty(); }, "the grid to thin out when zoomed out")) return false;
        const auto vertical = plateStrips(true);
        check(countTier(vertical, 1) == 0 && (int) vertical.size() < savedVertical && !vertical.empty(), "zoomed out, the 1 mm lines drop away (" + juce::String((int) vertical.size()) + " vertical lines instead of " + juce::String(savedVertical) + ")");
        check(countTier(vertical, 3) >= 5, "zoomed out, the 50 mm reference lines remain");
        // Identification tabs: every plate has one in the scene, its text is drawn on the tab, outside the plate, and the toggle removes both.
        const auto& layout = workspace->layout();
        int tabMeshes = 0; for (const auto& p : layout.plates) tabMeshes += (int) meshesOf("tab:", p.id).size();
        check(tabMeshes == (int) layout.plates.size(), "every plate has its own identification tab in the scene (" + juce::String(tabMeshes) + " tabs, " + juce::String((int) layout.plates.size()) + " plates)");
        int texts = 0; for (const auto& p : layout.plates) texts += (int) meshesOf("tabtext:", p.id).size();
        workspace->cardToggleButton().setToggleState(false, juce::dontSendNotification); workspace->cardToggleButton().onClick();
        int tabsAfter = 0; for (const auto& p : workspace->layout().plates) tabsAfter += (int) (meshesOf("tab:", p.id).size() + meshesOf("tabtext:", p.id).size() + meshesOf("label:", p.id).size());
        workspace->cardToggleButton().setToggleState(true, juce::dontSendNotification); workspace->cardToggleButton().onClick();
        check(texts == (int) layout.plates.size() && tabsAfter == 0, "every tab carries its engraved lettering as geometry, and the toggle removes tab, label face and lettering (" + juce::String(texts) + " lettering meshes, " + juce::String(tabsAfter) + " left after hiding)");
        check(workspace->layout().showCards, "the tab toggle restored");
        return true;
    }
    // The toolbar: grouped icon buttons for the layout commands, with enabled and active states.
    bool toolbarChecks()
    {
        int found = 0; juce::StringArray missing;
        for (const auto* key : { "mfgAddPlate", "mfgDuplicatePlate", "mfgRemovePlate", "mfgFocusPlate", "mfgAllPlates", "mfgArrangeAll", "mfgArrangeFree", "mfgGridArrange", "mfgAlign", "mfgDistribute", "mfgSnapNow", "mfgSnap", "mfgRotate", "mfgCopy", "mfgDelete", "mfgUndo", "mfgRedo", "mfgTop", "mfgIso", "mfgGrid", "mfgTab", "mfgUpdate", "mfgAddParts", "mfgExport" })
            { if (workspace->toolbarIcon(key) != nullptr) ++found; else missing.add(key); }
        check(missing.isEmpty(), "the toolbar has all " + juce::String(found) + " layout commands as icons" + (missing.isEmpty() ? juce::String() : "; missing " + missing.joinIntoString(", ")));
        workspace->selectItems({});
        const auto deleteIcon = dynamic_cast<juce::Button*>(workspace->toolbarIcon("mfgDelete")), gridIcon = dynamic_cast<juce::Button*>(workspace->toolbarIcon("mfgGrid")), tabIcon = dynamic_cast<juce::Button*>(workspace->toolbarIcon("mfgTab"));
        const bool disabledWithoutSelection = deleteIcon != nullptr && !deleteIcon->isEnabled();
        workspace->selectItems(juce::StringArray(workspace->layout().items.front().id));
        check(disabledWithoutSelection && deleteIcon != nullptr && deleteIcon->isEnabled(), "Delete is disabled with nothing selected and enabled with a selection");
        check(gridIcon != nullptr && tabIcon != nullptr && gridIcon->getToggleState() == workspace->layout().showGrid && tabIcon->getToggleState() == workspace->layout().showCards && gridIcon->getToggleState() && tabIcon->getToggleState(), "the grid and tab icons show as active while those aids are visible");
        if (gridIcon != nullptr) gridIcon->onClick();
        const bool gridOff = !workspace->layout().showGrid && !gridIcon->getToggleState();
        if (gridIcon != nullptr) gridIcon->onClick();
        check(gridOff && workspace->layout().showGrid && gridIcon->getToggleState(), "clicking the grid icon hides and shows the grid and its active state follows");
        const auto before = workspace->layout().items.size();
        if (auto* copy = dynamic_cast<juce::Button*>(workspace->toolbarIcon("mfgCopy"))) copy->onClick();
        const bool copied = workspace->layout().items.size() == before + 1;
        if (auto* undo = dynamic_cast<juce::Button*>(workspace->toolbarIcon("mfgUndo"))) undo->onClick();
        check(copied && workspace->layout().items.size() == before, "the Duplicate and Undo icons run the layout commands (items " + juce::String((int) before) + " -> copy " + juce::String(copied ? 1 : 0) + " -> after undo " + juce::String((int) workspace->layout().items.size()) + ")");
        auto& bar = workspace->toolbarComponent(); const auto bounds = bar.getBounds();
        bool inside = bar.getHeight() > 20; for (auto* c : bar.getChildren()) inside = inside && bar.getLocalBounds().contains(c->getBounds());
        check(inside && bounds.getWidth() == workspace->getWidth(), "the toolbar fits its icons inside its own area (" + juce::String(bar.getHeight()) + " px tall)");
        return true;
    }
    // Gives the first plates different surfaces for the screenshots (textured PEI, a custom smooth PEI), then puts the layout back.
    bool shotSurfaces(bool apply)
    {
        const auto printer = *mfg::PrinterCatalog().find(workspace->layout().printerId); juce::String e;
        if (apply)
        {
            shotLayout = workspace->layout(); auto l = shotLayout; mfg::BuildSurface smooth; smooth.id = "custom-shot-smooth"; smooth.name = "Smooth PEI"; smooth.manufacturer = "Test"; smooth.material = "PEI";
            const bool ok = mfg::saveCustomSurface(l, smooth, e) && mfg::setPlateSurface(l, l.plates[0].id, "bambu-textured-pei-plate", printer, e) && mfg::setPlateSurface(l, l.plates[1].id, smooth.id, printer, e) && mfg::setPlateSurface(l, l.plates[2].id, "bambu-engineering-plate", printer, e) && service->document().setManufacturingLayout(l, e);
            check(ok, "plates given textured PEI, smooth PEI and engineering surfaces for the screenshots: " + e);
            return true;
        }
        check(service->document().setManufacturingLayout(shotLayout, e), "the layout is restored after the screenshots: " + e);
        return true;
    }
    // The tab text follows the plate's actual surface, and changes when the surface changes.
    juce::String dash() const { return juce::String::charToString((juce::juce_wchar) 0x2014); }
    bool tabTexts()
    {
        const auto expected = juce::StringArray { "PLATE 01 " + dash() + " TEXTURED PEI", "PLATE 02 " + dash() + " SMOOTH PEI", "PLATE 03 " + dash() + " ENGINEERING PLATE" };
        const auto& t = workspace->tabTexts();
        if (!poll([&] { return t.size() >= 3 && t[0] == expected[0] && t[1] == expected[1] && t[2] == expected[2]; }, "the tab lettering to follow the plate surfaces")) return false;
        check(true, "tab lettering follows the selected surfaces: " + t[0] + " | " + t[1] + " | " + t[2]);
        // Change plate 1's surface through the selector: the lettering updates; then put it back.
        auto& box = workspace->surfaceSelector(); int engineering = 0, textured = 0;
        for (int i = 0; i < box.getNumItems(); ++i) { if (box.getItemText(i) == "Engineering Plate") engineering = box.getItemId(i); if (box.getItemText(i) == "Textured PEI Plate") textured = box.getItemId(i); }
        workspace->focusPlate(0); box.setSelectedId(engineering, juce::sendNotificationSync);
        const bool changed = workspace->tabTexts().size() >= 1 && workspace->tabTexts()[0] == "PLATE 01 " + dash() + " ENGINEERING PLATE";
        box.setSelectedId(textured, juce::sendNotificationSync);
        check(changed && workspace->tabTexts()[0] == expected[0], "changing the plate type updates the tab lettering at once (and back)");
        return true;
    }
    bool topOrientation()
    {
        // Verified against the real layout coordinates: in top view the origin is the bottom-left printable corner, X grows to the right and Y upward.
        juce::Point<float> o, x, y; auto& v = workspace->viewport();
        const bool ok = v.worldToScreen({ 0, 0, 0 }, o) && v.worldToScreen({ 100, 0, 0 }, x) && v.worldToScreen({ 0, 100, 0 }, y);
        check(ok && x.x > o.x + 10.0f && std::abs(x.y - o.y) < 3.0f && y.y < o.y - 10.0f && std::abs(y.x - o.x) < 3.0f, "top view: (0, 0) is the bottom-left corner, X increases to the right and Y upward");
        return true;
    }
    bool viewTop() { workspace->focusPlate(0); workspace->viewport().setStandardView("top"); stillTicks = 0; lastCamera = {}; return true; }
    bool viewIso() { workspace->focusPlate(0); workspace->viewport().setStandardView("isometric"); stillTicks = 0; lastCamera = {}; return true; }
    bool unitsStart()
    {
        const auto& layout = workspace->layout();
        unitItemBefore = layout.items.front();
        workspace->unitSelector().setSelectedId(2, juce::sendNotificationSync);
        check(workspace->layout().displayUnit == "in", "choosing Inches changes the display unit of the layout");
        check(std::abs(workspace->layout().items.front().x - unitItemBefore.x) < 1e-12 && std::abs(workspace->layout().items.front().y - unitItemBefore.y) < 1e-12, "stored positions stay in millimetres when the unit changes");
        frameCorner();
        return true;
    }
    bool unitsAndSurfaces()
    {
        if (!poll([&] { return plateStrips(true).size() == 101; }, "the imperial grid (have " + juce::String((int) plateStrips(true).size()) + " vertical lines)")) return false;
        auto vertical = plateStrips(true);
        check(vertical.size() == 101 && plateStrips(false).size() == 101, "in inches the grid has a line every 0.1 in (101 + 101 on a 256 mm plate), not relabelled millimetres");
        const auto* oneInch = stripAt(vertical, 25.4); const auto* fiveInch = stripAt(vertical, 127.0); const auto* tenth = stripAt(vertical, 2.54);
        check(oneInch != nullptr && oneInch->tier == 2 && fiveInch != nullptr && fiveInch->tier == 3 && tenth != nullptr && tenth->tier == 1, "1 in lines are major, 5 in lines are reference lines, 0.1 in lines minor");
        const auto layout = workspace->layout();
        check(mfg::formatLength(256.0, layout) == "10.079 in" && std::abs(mfg::fromDisplay(1.0, layout) - 25.4) < 1e-12 && std::abs(mfg::toDisplay(25.4, layout) - 1.0) < 1e-12, "256 mm reads 10.079 in and 1 in is 25.4 mm");
        auto mm = layout; mm.displayUnit = "mm";
        check(mfg::formatLength(256.0, mm) == "256 mm" && mfg::formatNumber(100.0, mm) == "100" && mfg::formatNumber(12.5, mm) == "12.5", "millimetres format without stray zeros");
        // Typed values: the spacing field takes inches and stores millimetres.
        workspace->spacingField().setText("0.2", juce::dontSendNotification); submit(workspace->spacingField());
        check(std::abs(workspace->layout().spacingMm - 5.08) < 1e-9, "typing 0.2 in the spacing field stores 5.08 mm");
        workspace->selectItems(juce::StringArray(workspace->layout().items.front().id));
        check(workspace->poseXField().getText() == mfg::formatNumber(workspace->layout().items.front().x, workspace->layout()), "the position field shows inches");
        // Export keeps millimetre coordinates whatever the display unit.
        mfg::Geometry geometry; juce::String ge; mfg::extractParts(service->document(), geometry, ge);
        const auto printer = *mfg::PrinterCatalog().find(layout.printerId);
        mfg::ExportOptions options; options.output = folder.getChildFile("units.3mf"); CadExportPlan inchPlan, mmPlan; juce::String pe;
        auto mmLayout = layout; mmLayout.displayUnit = "mm";
        const bool planned = mfg::planLayoutExport(service->document(), layout, geometry, printer, options, inchPlan, pe) && mfg::planLayoutExport(service->document(), mmLayout, geometry, printer, options, mmPlan, pe);
        bool same = planned && inchPlan.parts.size() == mmPlan.parts.size() && !mmPlan.parts.empty();
        if (same) for (size_t i = 0; i < mmPlan.parts.size(); ++i) for (int r = 1; r <= 3; ++r) for (int c = 1; c <= 4; ++c) same = same && std::abs(inchPlan.parts[i].placement.Value(r, c) - mmPlan.parts[i].placement.Value(r, c)) < 1e-12;
        check(same, "the export plan is identical (millimetre placements) with inches or millimetres selected: " + pe);
        // Build surfaces: the selector offers the printer's surfaces, the choice belongs to the plate, and a custom one is saved in the project.
        auto& box = workspace->surfaceSelector(); int texturedId = 0; juce::StringArray names;
        for (int i = 0; i < box.getNumItems(); ++i) { names.add(box.getItemText(i)); if (box.getItemText(i) == "Textured PEI Plate") texturedId = box.getItemId(i); }
        check(texturedId != 0 && names.contains("Not specified") && names.contains("Engineering Plate"), "the surface list for the P2S offers the Bambu Studio bed types: " + names.joinIntoString(", "));
        const auto activeId = workspace->activePlateId(); box.setSelectedId(texturedId, juce::sendNotificationSync);
        const auto* active = workspace->layout().findPlate(activeId);
        int others = 0; for (const auto& p : workspace->layout().plates) if (p.id != activeId && p.surfaceId.isNotEmpty()) ++others;
        check(active != nullptr && active->surfaceId == "bambu-textured-pei-plate" && others == 0, "choosing Textured PEI Plate sets the surface of the active plate only");
        auto l = workspace->layout(); mfg::BuildSurface custom; custom.id = "custom-smoothpeisheet"; custom.name = "Smooth PEI sheet"; custom.manufacturer = "Test maker"; custom.material = "PEI"; custom.compatibleMaterials = "PLA, PETG"; custom.tempMinC = 50; custom.tempMaxC = 70; custom.usableWidthMm = 250; custom.usableDepthMm = 250;
        juce::String se; std::vector<mfg::BuildSurface> storage;
        const auto otherPlate = l.plates.back().id;
        check(mfg::saveCustomSurface(l, custom, se) && mfg::setPlateSurface(l, otherPlate, custom.id, printer, se), "a custom surface can be defined and given to a plate: " + se);
        check(!mfg::setPlateSurface(l, otherPlate, "no-such-surface", printer, se), "an unknown surface is refused");
        const auto* resolved = mfg::surfaceOf(l, otherPlate, printer, storage); const auto usable = mfg::usableArea(resolved, printer);
        check(resolved != nullptr && usable.first == 250.0 && usable.second == 250.0, "the usable area follows the surface (250 x 250 mm on a 256 x 256 mm bed)");
        l.showGrid = false; l.showCards = false;
        check(service->document().setManufacturingLayout(l, se), "layout with surfaces and view preferences stored: " + se);
        // Save and reopen the project.
        const auto file = folder.getChildFile("surfaces.djo"); file.deleteFile();
        juce::String saveError, loadError;
        const bool saved = service->save(file, saveError); CadCommandService reopened; const bool loaded = reopened.load(file, loadError);
        se = "save: " + saveError + " load: " + loadError;
        const auto& back = reopened.document().manufacturingData().layout;
        const auto* backOther = back.findPlate(otherPlate); const auto* backActive = back.findPlate(activeId);
        check(saved && loaded && backActive != nullptr && backActive->surfaceId == "bambu-textured-pei-plate" && backOther != nullptr && backOther->surfaceId == custom.id, "each plate's build surface survives save and reopen: " + se);
        const auto* backCustom = back.findCustomSurface(custom.id);
        check(backCustom != nullptr && backCustom->name == custom.name && backCustom->tempMaxC == 70 && backCustom->usableWidthMm == 250 && backCustom->compatibleMaterials == "PLA, PETG", "the custom surface definition survives save and reopen");
        check(back.displayUnit == "in" && !back.showGrid && !back.showCards, "display unit, grid and card visibility survive save and reopen");
        // A project saved before these settings existed loads with sensible defaults.
        auto oldJson = mfg::toJson(service->document().manufacturingData());
        if (auto* root = oldJson.getDynamicObject()) if (auto* lay = root->getProperty("layout").getDynamicObject()) { for (const char* key : { "units", "grid", "cards", "surfaces" }) lay->removeProperty(key); if (auto* plates = lay->getProperty("plates").getArray()) for (auto& p : *plates) if (auto* o = p.getDynamicObject()) o->removeProperty("surface"); }
        mfg::ManufacturingData old; juce::String oe; const bool oldOk = mfg::fromJson(oldJson, old, oe);
        bool noSurfaces = true; for (const auto& p : old.layout.plates) noSurfaces = noSurfaces && p.surfaceId.isEmpty();
        check(oldOk && old.layout.displayUnit == "mm" && old.layout.showGrid && old.layout.showCards && old.layout.customSurfaces.empty() && noSurfaces && !old.layout.plates.empty(), "an older layout loads with millimetres, grid and cards on, and no surfaces: " + oe);
        return true;
    }

    void timerCallback() override
    {
        if (++ticks > 1200) { check(false, "workspace check finished within its time limit (step " + juce::String(step) + ", " + error + ")"); finish(); return; }
        workspace->viewport().prepareFrame(0.0f, (std::uint64_t) ticks + 1000000);
        if (step < (int) steps.size() && steps[(size_t) step]()) ++step;
    }
    void finish()
    {
        stopTimer(); window->clearContentComponent(); window->setVisible(false);
        auto* result = new juce::DynamicObject(); result->setProperty("ok", failures == 0); result->setProperty("passed", checks.size() - failures); result->setProperty("failed", failures); result->setProperty("checks", checks); result->setProperty("nativePointer", false); result->setProperty("renderFolder", folder.getFullPathName());
        juce::var report(result); auto done = std::move(completion); const bool ok = failures == 0;
        juce::MessageManager::callAsync([this, done = std::move(done), report, ok] { workspace.reset(); window.reset(); delete this; done(ok, report); });
    }

    static constexpr juce::uint32 metallicBlue = 0xff2d5aa6u, black = 0xff000000u;
    std::function<void(bool, juce::var)> completion;
    juce::File folder;
    std::shared_ptr<CadCommandService> service;
    std::unique_ptr<CadLayoutWorkspace> workspace;
    std::unique_ptr<juce::DocumentWindow> window;
    juce::String housingId, insertId, moved, error;
    juce::Array<juce::var> checks; int failures = 0, ticks = 0, step = 0, attempts = 0, savedVertical = 0; bool capturing = false;
    mfg::LayoutItem unitItemBefore; mfg::Layout shotLayout; juce::String lastCamera; int stillTicks = 0;
    juce::Image lastImage;
    std::vector<std::function<bool()>> steps;
};
}

void startLayoutWorkspaceCheck(std::function<void(bool, juce::var)> done) { new LayoutWorkspaceCheck(std::move(done)); }
