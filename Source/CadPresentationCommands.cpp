#include "CadPresentationCommands.h"

#include <set>

namespace djehuti::cad
{
namespace
{
juce::var fail(const juce::String& message)
{
    auto* o = new juce::DynamicObject(); o->setProperty("ok", false); o->setProperty("error", message); return juce::var(o);
}
juce::var vec3(const std::array<double, 3>& v) { juce::Array<juce::var> a; for (double d : v) a.add(d); return a; }

// Accepts a feature id, an instance id, an assembly id or a unique name of any of them.
struct Resolved { std::vector<juce::String> features; juce::String error; };
Resolved resolveToFeatures(const CadDocument& doc, const juce::String& key)
{
    Resolved r;
    const auto& mech = doc.mechanicsData();
    if (const auto* f = doc.find(key)) { r.features.push_back(f->id); return r; }
    if (const auto* i = mech.findInstance(key)) { r.features.push_back(i->featureId); return r; }
    if (const auto* g = mech.findAssembly(key))
    {
        for (const auto& id : g->instanceIds) if (const auto* i = mech.findInstance(id)) r.features.push_back(i->featureId);
        return r;
    }
    std::vector<juce::String> byName;
    for (const auto& f : doc.features()) if (f.type != "sketch" && f.name == key) byName.push_back(f.id);
    for (const auto& i : mech.instances) if (i.name == key) byName.push_back(i.featureId);
    for (const auto& g : mech.assemblies) if (g.name == key) for (const auto& id : g.instanceIds) if (const auto* i = mech.findInstance(id)) byName.push_back(i->featureId);
    if (byName.empty()) { r.error = "Unknown part, instance or assembly: " + key; return r; }
    r.features = std::move(byName);   // a name shared by several parts selects them all
    return r;
}

bool isSolidFeature(const CadFeature& f) { return f.type != "sketch" && !f.shape.IsNull(); }

juce::var appearanceReport(const CadDocument& doc, const std::set<juce::String>* only)
{
    const auto& mech = doc.mechanicsData();
    const auto& colours = doc.manufacturingData().appearance;
    juce::Array<juce::var> parts;
    for (const auto& f : doc.features())
    {
        if (!isSolidFeature(f)) continue;
        if (only != nullptr && only->count(f.id) == 0) continue;
        auto* o = new juce::DynamicObject();
        o->setProperty("feature", f.id); o->setProperty("name", f.name);
        if (const auto c = colours.find(f.id); c != colours.end()) o->setProperty("colour", mfg::colourToHex(c->second)); else o->setProperty("colour", juce::var());
        juce::Array<juce::var> insts;
        for (const auto& i : mech.instances) if (i.featureId == f.id) { auto* io = new juce::DynamicObject(); io->setProperty("id", i.id); io->setProperty("name", i.name); insts.add(juce::var(io)); }
        o->setProperty("instances", insts);
        parts.add(juce::var(o));
    }
    return parts;
}
}

juce::var appearanceCommand(CadCommandService& service, const juce::var& args)
{
    auto& doc = service.document();
    const auto action = args.getProperty("action", "get").toString();
    auto* reply = new juce::DynamicObject();
    juce::var out(reply);

    if (action == "get")
    {
        std::set<juce::String> only; bool filtered = false;
        if (const auto* ids = args.getProperty("ids", {}).getArray())
            for (const auto& k : *ids) { filtered = true; const auto r = resolveToFeatures(doc, k.toString()); if (r.error.isNotEmpty()) return fail(r.error); only.insert(r.features.begin(), r.features.end()); }
        reply->setProperty("ok", true);
        reply->setProperty("parts", appearanceReport(doc, filtered ? &only : nullptr));
        juce::Array<juce::var> groups;
        for (const auto& g : doc.mechanicsData().assemblies)
        {
            auto* o = new juce::DynamicObject(); o->setProperty("id", g.id); o->setProperty("name", g.name);
            juce::Array<juce::var> m; for (const auto& i : g.instanceIds) m.add(i); o->setProperty("instances", m); groups.add(juce::var(o));
        }
        reply->setProperty("assemblies", groups);
        reply->setProperty("note", "Appearance is separate from physical material. Instances of one body share its colour.");
        return out;
    }

    std::map<juce::String, std::optional<juce::uint32>> changes;
    if (action == "set")
    {
        const auto add = [&](const juce::var& ids, const juce::var& colourVar, juce::String& error) -> bool
        {
            std::optional<juce::uint32> colour;
            if (colourVar.isVoid() || colourVar.isUndefined() || colourVar.toString().isEmpty() || colourVar.toString() == "none") colour = std::nullopt;
            else { juce::uint32 argb = 0; if (!mfg::colourFromText(colourVar.toString(), argb)) { error = "Unreadable colour: " + colourVar.toString() + " (use #RRGGBB or a colour name)."; return false; } colour = argb; }
            juce::StringArray keys;
            if (const auto* a = ids.getArray()) for (const auto& k : *a) keys.add(k.toString()); else if (ids.toString().isNotEmpty()) keys.add(ids.toString());
            if (keys.isEmpty()) { error = "ids is empty."; return false; }
            for (const auto& k : keys) { const auto r = resolveToFeatures(doc, k); if (r.error.isNotEmpty()) { error = r.error; return false; } for (const auto& f : r.features) changes[f] = colour; }
            return true;
        };
        juce::String error;
        if (const auto* list = args.getProperty("assignments", {}).getArray())
        {
            for (const auto& item : *list) if (!add(item.getProperty("ids", item.getProperty("id", {})), item.getProperty("colour", {}), error)) return fail(error);
        }
        else if (!add(args.getProperty("ids", args.getProperty("id", {})), args.getProperty("colour", {}), error)) return fail(error);
    }
    else if (action == "clear")
    {
        if ((bool) args.getProperty("all", false)) { for (const auto& [id, c] : doc.manufacturingData().appearance) { juce::ignoreUnused(c); changes[id] = std::nullopt; } }
        else
        {
            const auto* ids = args.getProperty("ids", {}).getArray();
            if (ids == nullptr || ids->isEmpty()) return fail("clear needs ids or all:true.");
            for (const auto& k : *ids) { const auto r = resolveToFeatures(doc, k.toString()); if (r.error.isNotEmpty()) return fail(r.error); for (const auto& f : r.features) changes[f] = std::nullopt; }
        }
    }
    else return fail("Unknown action: " + action + ". Use get, set or clear.");

    juce::String error;
    if (!changes.empty() && !doc.setAppearanceColours(changes, error)) return fail(error);
    std::set<juce::String> touched; for (const auto& [id, c] : changes) { juce::ignoreUnused(c); touched.insert(id); }
    reply->setProperty("ok", true);
    reply->setProperty("changed", (int) changes.size());
    reply->setProperty("parts", appearanceReport(doc, &touched));
    return out;
}

namespace
{
juce::var viewJson(const pres::ExplodedView& v)
{
    pres::PresentationData d; d.views.push_back(v);
    return pres::toJson(d).getProperty("views", {})[0];
}

// Resolves instance / assembly names to ids; returns an error text or empty.
juce::String resolveIds(const CadDocument& doc, const juce::var& list, juce::StringArray& out, bool assemblies)
{
    out.clear();
    const auto* a = list.getArray();
    if (a == nullptr) return {};
    const auto& mech = doc.mechanicsData();
    for (const auto& k : *a)
    {
        const auto key = k.toString();
        if (assemblies)
        {
            if (mech.findAssembly(key) != nullptr) { out.add(key); continue; }
            int n = 0; juce::String found; for (const auto& g : mech.assemblies) if (g.name == key) { ++n; found = g.id; }
            if (n != 1) return (n == 0 ? "Unknown assembly: " : "Ambiguous assembly name: ") + key;
            out.add(found);
        }
        else
        {
            if (mech.findInstance(key) != nullptr) { out.add(key); continue; }
            int n = 0; juce::String found; for (const auto& i : mech.instances) if (i.name == key) { ++n; found = i.id; }
            if (n != 1) return (n == 0 ? "Unknown instance: " : "Ambiguous instance name: ") + key;
            out.add(found);
        }
    }
    return {};
}

juce::String applyFields(const CadDocument& doc, const juce::var& args, pres::ExplodedView& v)
{
    if (args.hasProperty("name")) v.name = args["name"].toString();
    if (args.hasProperty("distance"))
    {
        const double d = (double) args["distance"];
        if (!(d >= 0.0 && d <= 100000.0)) return "distance must be between 0 and 100000 mm.";
        v.distance = d;
    }
    if (args.hasProperty("axes"))
    {
        const auto* a = args["axes"].getArray();
        if (a == nullptr || a->size() != 3) return "axes must be three numbers [x,y,z] (0 disables an axis).";
        for (int i = 0; i < 3; ++i) { const double w = (double) (*a)[i]; if (!(w >= 0.0 && w <= 10.0)) return "axes weights must be between 0 and 10."; v.axes[(size_t) i] = w; }
    }
    if (args.hasProperty("instances")) { if (auto e = resolveIds(doc, args["instances"], v.instances, false); e.isNotEmpty()) return e; }
    if (args.hasProperty("assemblies")) { if (auto e = resolveIds(doc, args["assemblies"], v.assemblies, true); e.isNotEmpty()) return e; }
    if (args.hasProperty("together")) { if (auto e = resolveIds(doc, args["together"], v.together, true); e.isNotEmpty()) return e; }
    if ((bool) args.getProperty("clearOverrides", false)) v.overrides.clear();
    if (const auto* ov = args.getProperty("overrides", {}).getDynamicObject())
        for (const auto& p : ov->getProperties())
        {
            juce::StringArray ids; juce::Array<juce::var> one; one.add(p.name.toString());
            if (auto e = resolveIds(doc, juce::var(one), ids, false); e.isNotEmpty()) return e;
            if (p.value.isVoid() || p.value.isUndefined()) { v.overrides.erase(ids[0]); continue; }
            const auto* a = p.value.getArray();
            if (a == nullptr || a->size() != 3) return "An override is [dx,dy,dz] in mm (or null to remove it).";
            std::array<double, 3> d {}; for (int i = 0; i < 3; ++i) d[(size_t) i] = (double) (*a)[i];
            v.overrides[ids[0]] = d;
        }
    return {};
}
}

juce::var explodeCommand(CadCommandService& service, CadMotionRuntime& runtime, const juce::var& args)
{
    auto& doc = service.document();
    const auto action = args.getProperty("action", "state").toString();
    auto* reply = new juce::DynamicObject();
    juce::var out(reply);
    const auto id = args.getProperty("id", "").toString();

    const auto status = [&]
    {
        const auto s = runtime.explodeStatus();
        auto* o = new juce::DynamicObject();
        o->setProperty("view", s.viewId); o->setProperty("amount", s.amount); o->setProperty("target", s.target); o->setProperty("animating", s.animating);
        return juce::var(o);
    };
    const auto offsetsJson = [&](const juce::String& viewId)
    {
        auto* o = new juce::DynamicObject();
        for (const auto& [inst, d] : runtime.explodeOffsets(viewId)) o->setProperty(inst, vec3(d));
        return juce::var(o);
    };

    if (action == "state" || action == "list")
    {
        reply->setProperty("ok", true);
        juce::Array<juce::var> views; for (const auto& v : doc.presentationData().views) views.add(viewJson(v));
        reply->setProperty("views", views); reply->setProperty("display", status());
        juce::Array<juce::var> assemblies;
        for (const auto& g : doc.mechanicsData().assemblies) { auto* o = new juce::DynamicObject(); o->setProperty("id", g.id); o->setProperty("name", g.name); assemblies.add(juce::var(o)); }
        reply->setProperty("assemblies", assemblies);
        reply->setProperty("instances", (int) doc.mechanicsData().instances.size());
        return out;
    }
    if (action == "get" || action == "preview")
    {
        const auto* v = doc.presentationData().find(id);
        if (v == nullptr) return fail("Unknown exploded view: " + id);
        reply->setProperty("ok", true); reply->setProperty("view", viewJson(*v)); reply->setProperty("offsetsMm", offsetsJson(id));
        return out;
    }
    if (action == "create" || action == "update")
    {
        auto data = doc.presentationData();
        pres::ExplodedView* target = nullptr;
        if (action == "create")
        {
            pres::ExplodedView v; v.id = "explode-" + juce::String(data.nextViewNumber++); v.name = "Exploded view " + juce::String(data.nextViewNumber - 1);
            data.views.push_back(std::move(v)); target = &data.views.back();
        }
        else
        {
            for (auto& v : data.views) if (v.id == id) target = &v;
            if (target == nullptr) return fail("Unknown exploded view: " + id);
        }
        if (const auto e = applyFields(doc, args, *target); e.isNotEmpty()) return fail(e);
        const auto newId = target->id;
        juce::String error;
        if (!doc.setPresentation(data, error)) return fail(error);
        runtime.synchronize();
        reply->setProperty("ok", true); reply->setProperty("id", newId);
        reply->setProperty("view", viewJson(*doc.presentationData().find(newId))); reply->setProperty("offsetsMm", offsetsJson(newId));
        return out;
    }
    if (action == "delete")
    {
        auto data = doc.presentationData();
        const auto before = data.views.size();
        std::erase_if(data.views, [&](const pres::ExplodedView& v) { return v.id == id; });
        if (data.views.size() == before) return fail("Unknown exploded view: " + id);
        juce::String error;
        if (runtime.explodeStatus().viewId == id) runtime.setExplode({}, 0.0, error);
        if (!doc.setPresentation(data, error)) return fail(error);
        reply->setProperty("ok", true); return out;
    }
    if (action == "show")
    {
        juce::String error;
        if (!runtime.setExplode(id, (double) args.getProperty("amount", 1.0), error)) return fail(error);
        reply->setProperty("ok", true); reply->setProperty("display", status()); return out;
    }
    if (action == "animate")
    {
        juce::String error;
        if (!runtime.animateExplode(id, (double) args.getProperty("to", 1.0), (double) args.getProperty("seconds", 1.5), error)) return fail(error);
        reply->setProperty("ok", true); reply->setProperty("display", status()); return out;
    }
    if (action == "restore")
    {
        juce::String error; const auto s = runtime.explodeStatus();
        const double seconds = (double) args.getProperty("seconds", 0.0);
        if (s.viewId.isNotEmpty() && seconds > 0.0) { if (!runtime.animateExplode(s.viewId, 0.0, seconds, error)) return fail(error); }
        else if (!runtime.setExplode({}, 0.0, error)) return fail(error);
        reply->setProperty("ok", true); reply->setProperty("display", status()); return out;
    }
    if (action == "stop") { runtime.stopExplode(); reply->setProperty("ok", true); reply->setProperty("display", status()); return out; }
    return fail("Unknown action: " + action + ". Use state, get, create, update, delete, show, animate, restore or stop.");
}
}
