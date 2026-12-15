#pragma once

#include <JuceHeader.h>

#include <map>

namespace djehuti::cad
{
// Djehuti Engine asset identity for glTF/GLB exports (Creation-Engine docs/DJEHUTI_BRIDGE_PROTOCOL.md, section 5).
//
// The Engine mints a durable id ("asset:" + UUID) the first time a file arrives through the Bridge and returns it in
// Imports/.results/<file>.json. Sending a later export with that id in asset.extras.djehuti_asset_id makes the Engine
// re-import it as a new version of the same asset instead of creating a duplicate. DjehutiCAD never mints these ids:
// an id the Engine does not know is ignored by the Engine (treated as a new asset), so only Engine-returned ids are kept.
//
// The document stores one link per export scope:
//   "assembly"            the whole visible modeled assembly (no parts chosen)
//   "<id>[,<id>...]"      an explicit part selection: body or instance ids, sorted and de-duplicated
// so a single-part export is linked per part and a whole-model export per project.
namespace engineasset
{
inline constexpr const char* assemblyKey = "assembly";

// "asset:" followed by a hexadecimal UUID, dashed (8-4-4-4-12) or plain (32 digits). Ids are kept verbatim.
bool isValidId(const juce::String& id);

// Accepts either an asset id or the Bridge result JSON ({"ok":true,"assetId":"asset:..."}) as written by the Engine.
// Returns the id unchanged; on failure returns an empty string and sets error (including {"ok":false} results).
juce::String parseIdOrBridgeResult(const juce::String& text, juce::String& error);

// Scope key for a set of part ids (see above). Empty input gives "assembly".
juce::String scopeKey(const juce::StringArray& partIds);
}

struct CadEngineAssetLinks
{
    std::map<juce::String, juce::String> byScope;   // scope key -> Engine asset id

    bool empty() const { return byScope.empty(); }
    juce::String find(const juce::String& scope) const;
};

namespace engineasset
{
// { "formatVersion": 1, "links": [ { "scope": "...", "assetId": "asset:..." } ] }
juce::var toJson(const CadEngineAssetLinks& links);
bool fromJson(const juce::var& json, CadEngineAssetLinks& links, juce::String& error);
}
}
