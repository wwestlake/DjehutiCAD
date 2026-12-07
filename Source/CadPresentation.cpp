#include "CadPresentation.h"

#include <cmath>
#include <set>

namespace djehuti::cad::pres
{
const ExplodedView* PresentationData::find(const juce::String& id) const
{
    for (const auto& v : views) if (v.id == id) return &v;
    return nullptr;
}

static juce::var vec(const std::array<double, 3>& v) { juce::Array<juce::var> a; for (double d : v) a.add(d); return a; }
static juce::var strings(const juce::StringArray& s) { juce::Array<juce::var> a; for (const auto& x : s) a.add(x); return a; }

juce::var toJson(const PresentationData& data)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("schema", PresentationData::kSchemaVersion);
    root->setProperty("nextViewNumber", data.nextViewNumber);
    juce::Array<juce::var> views;
    for (const auto& v : data.views)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("id", v.id); o->setProperty("name", v.name); o->setProperty("distance", v.distance);
        o->setProperty("axes", vec(v.axes));
        o->setProperty("instances", strings(v.instances)); o->setProperty("assemblies", strings(v.assemblies)); o->setProperty("together", strings(v.together));
        auto* ov = new juce::DynamicObject();
        for (const auto& [id, d] : v.overrides) ov->setProperty(id, vec(d));
        o->setProperty("overrides", juce::var(ov));
        views.add(juce::var(o));
    }
    root->setProperty("views", views);
    return juce::var(root);
}

static bool readVec(const juce::var& v, std::array<double, 3>& out)
{
    const auto* a = v.getArray();
    if (a == nullptr || a->size() != 3) return false;
    for (int i = 0; i < 3; ++i) { if (!((*a)[i].isDouble() || (*a)[i].isInt() || (*a)[i].isInt64())) return false; out[(size_t) i] = (double) (*a)[i]; }
    return true;
}
static juce::StringArray readStrings(const juce::var& v)
{
    juce::StringArray out;
    if (const auto* a = v.getArray()) for (const auto& x : *a) out.add(x.toString());
    return out;
}

bool fromJson(const juce::var& json, PresentationData& data, juce::String& error)
{
    data = {};
    if (!json.isObject()) { error = "Presentation record is not an object."; return false; }
    data.nextViewNumber = juce::jmax(1, (int) json.getProperty("nextViewNumber", 1));
    if (const auto* list = json.getProperty("views", {}).getArray())
        for (const auto& item : *list)
        {
            ExplodedView v;
            v.id = item.getProperty("id", "").toString(); v.name = item.getProperty("name", "").toString();
            v.distance = (double) item.getProperty("distance", 150.0);
            readVec(item.getProperty("axes", {}), v.axes);
            v.instances = readStrings(item.getProperty("instances", {}));
            v.assemblies = readStrings(item.getProperty("assemblies", {}));
            v.together = readStrings(item.getProperty("together", {}));
            if (const auto* ov = item.getProperty("overrides", {}).getDynamicObject())
                for (const auto& p : ov->getProperties()) { std::array<double, 3> d {}; if (readVec(p.value, d)) v.overrides[p.name.toString()] = d; }
            if (v.id.isEmpty()) { error = "An exploded view has no id."; return false; }
            data.views.push_back(std::move(v));
        }
    return true;
}

std::map<juce::String, std::array<double, 3>> computeOffsets(const ExplodedView& view, const std::vector<InstanceCentre>& centres, const CadMechanics& mechanics)
{
    std::map<juce::String, std::array<double, 3>> result;
    std::map<juce::String, std::array<double, 3>> centreOf;
    for (const auto& c : centres) centreOf[c.instanceId] = c.centre;

    // Scope.
    std::set<juce::String> scope;
    if (view.instances.isEmpty() && view.assemblies.isEmpty()) for (const auto& c : centres) scope.insert(c.instanceId);
    for (const auto& id : view.instances) if (centreOf.count(id) != 0) scope.insert(id);
    for (const auto& gid : view.assemblies)
        if (const auto* g = mechanics.findAssembly(gid)) for (const auto& id : g->instanceIds) if (centreOf.count(id) != 0) scope.insert(id);

    // Units: rigid subassemblies first, then single instances.
    struct Unit { std::vector<juce::String> members; std::array<double, 3> centre {}; };
    std::vector<Unit> units;
    std::set<juce::String> taken;
    for (const auto& gid : view.together)
        if (const auto* g = mechanics.findAssembly(gid))
        {
            Unit u;
            for (const auto& id : g->instanceIds) if (scope.count(id) != 0 && taken.count(id) == 0) { u.members.push_back(id); taken.insert(id); }
            if (!u.members.empty()) units.push_back(std::move(u));
        }
    for (const auto& id : scope) if (taken.count(id) == 0) { Unit u; u.members.push_back(id); units.push_back(std::move(u)); }
    for (auto& u : units)
    {
        for (const auto& id : u.members) for (int k = 0; k < 3; ++k) u.centre[(size_t) k] += centreOf[id][(size_t) k] / (double) u.members.size();
    }

    if (!units.empty())
    {
        // Centre of the scope: middle of the box around the unit centres.
        std::array<double, 3> lo { 1e300, 1e300, 1e300 }, hi { -1e300, -1e300, -1e300 };
        for (const auto& u : units) for (size_t k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], u.centre[k]); hi[k] = std::max(hi[k], u.centre[k]); }
        std::array<double, 3> c { (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2 };
        std::vector<std::array<double, 3>> d(units.size());
        double maxLen = 0.0;
        for (size_t i = 0; i < units.size(); ++i)
        {
            for (size_t k = 0; k < 3; ++k) d[i][k] = (units[i].centre[k] - c[k]) * view.axes[k];
            maxLen = std::max(maxLen, std::sqrt(d[i][0] * d[i][0] + d[i][1] * d[i][1] + d[i][2] * d[i][2]));
        }
        for (size_t i = 0; i < units.size(); ++i)
        {
            std::array<double, 3> off {};
            if (maxLen > 1e-6) for (size_t k = 0; k < 3; ++k) off[k] = d[i][k] / maxLen * view.distance;
            for (const auto& id : units[i].members) result[id] = off;
        }
    }
    for (const auto& [id, extra] : view.overrides)
    {
        if (centreOf.count(id) == 0) continue;
        auto& r = result[id];
        for (size_t k = 0; k < 3; ++k) r[k] += extra[k];
    }
    return result;
}
}
