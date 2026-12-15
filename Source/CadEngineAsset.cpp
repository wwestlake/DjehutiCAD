#include "CadEngineAsset.h"

namespace djehuti::cad
{
namespace engineasset
{
bool isValidId(const juce::String& id)
{
    // The Engine looks ids up by exact string, so the "asset:" prefix is matched as written and nothing is re-cased.
    // The UUID may be dashed (8-4-4-4-12) or plain 32 hexadecimal digits.
    if (!id.startsWith("asset:")) return false;
    const auto uuid = id.substring(6);
    const bool dashed = uuid.length() == 36;
    if (!dashed && uuid.length() != 32) return false;
    for (int i = 0; i < uuid.length(); ++i)
    {
        const auto c = uuid[i];
        if (dashed && (i == 8 || i == 13 || i == 18 || i == 23)) { if (c != '-') return false; }
        else if (!juce::CharacterFunctions::isDigit(c) && !((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

juce::String parseIdOrBridgeResult(const juce::String& text, juce::String& error)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty()) { error = "No Djehuti Engine asset id was given."; return {}; }
    juce::String candidate = trimmed;
    if (trimmed.startsWithChar('{'))
    {
        const auto parsed = juce::JSON::parse(trimmed);
        auto* object = parsed.getDynamicObject();
        if (object == nullptr) { error = "The Bridge result is not valid JSON."; return {}; }
        if (object->hasProperty("ok") && !(bool) object->getProperty("ok"))
        {
            error = "The Engine reported a failed import: " + object->getProperty("error").toString();
            return {};
        }
        candidate = object->getProperty("assetId").toString().trim();
        if (candidate.isEmpty()) { error = "The Bridge result has no assetId."; return {}; }
    }
    if (!isValidId(candidate))
    {
        error = "\"" + candidate + "\" is not a Djehuti Engine asset id (expected asset:<uuid>, as returned in Imports/.results/<file>.json).";
        return {};
    }
    return candidate;   // verbatim: the Engine compares ids exactly
}

juce::String scopeKey(const juce::StringArray& partIds)
{
    juce::StringArray ids;
    for (const auto& id : partIds) if (id.trim().isNotEmpty()) ids.addIfNotAlreadyThere(id.trim());
    if (ids.isEmpty()) return assemblyKey;
    ids.sortNatural();
    return ids.joinIntoString(",");
}

juce::var toJson(const CadEngineAssetLinks& links)
{
    auto root = std::make_unique<juce::DynamicObject>();
    root->setProperty("formatVersion", 1);
    juce::Array<juce::var> list;
    for (const auto& [scope, id] : links.byScope)
    {
        auto o = std::make_unique<juce::DynamicObject>();
        o->setProperty("scope", scope);
        o->setProperty("assetId", id);
        list.add(juce::var(o.release()));
    }
    root->setProperty("links", list);
    return juce::var(root.release());
}

bool fromJson(const juce::var& json, CadEngineAssetLinks& links, juce::String& error)
{
    CadEngineAssetLinks loaded;
    if (json.isVoid() || json.isUndefined()) { links = loaded; return true; }
    const auto* list = json.getProperty("links", juce::var()).getArray();
    if (json.getDynamicObject() == nullptr || (list == nullptr && json.hasProperty("links"))) { error = "Engine asset links are invalid."; return false; }
    if (list != nullptr)
        for (const auto& entry : *list)
        {
            const auto scope = entry.getProperty("scope", "").toString().trim();
            juce::String idError;
            const auto id = parseIdOrBridgeResult(entry.getProperty("assetId", "").toString(), idError);
            if (scope.isEmpty() || id.isEmpty()) { error = "Engine asset link is invalid: " + (scope.isEmpty() ? juce::String("missing scope") : idError); return false; }
            loaded.byScope[scope] = id;
        }
    links = std::move(loaded);
    return true;
}
}

juce::String CadEngineAssetLinks::find(const juce::String& scope) const
{
    const auto it = byScope.find(scope);
    return it == byScope.end() ? juce::String() : it->second;
}
}
