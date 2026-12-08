#pragma once

#include <JuceHeader.h>
#include "CadMechanics.h"

#include <array>
#include <map>

namespace djehuti::cad
{
// Presentation data: how the assembly is SHOWN, never how it is built. Exploded views live in their own document
// container, take part in undo/redo and save/open, and never touch placements, joints, couplings, constraints,
// the motion solution or any export. (Appearance colours are the other presentation record; see CadManufacturing.)
namespace pres
{
// An exploded view. At full amount every explosion unit moves away from the centre of the scope by a vector
// proportional to its own offset from that centre: the farthest unit moves exactly `distance` mm and nearer units move
// proportionally less, so neighbours keep their order and nothing crosses. axes weights the three directions
// (0,0,1 = pure vertical lift, 1,1,1 = radial). A unit is one instance, or every instance of an assembly group listed
// in `together` (a subassembly that explodes away as one rigid piece). overrides add a displacement (mm) to one instance.
struct ExplodedView
{
    juce::String id, name;
    double distance = 150.0;
    std::array<double, 3> axes { 1.0, 1.0, 1.0 };
    juce::StringArray instances;     // scope: instance ids (empty together with assemblies = every instance)
    juce::StringArray assemblies;    // scope: assembly group ids (all their instances)
    juce::StringArray together;      // assembly group ids that move as one rigid unit
    std::map<juce::String, std::array<double, 3>> overrides;   // instance id -> extra displacement, mm
};

struct PresentationData
{
    static constexpr int kSchemaVersion = 1;
    std::vector<ExplodedView> views;
    int nextViewNumber = 1;
    bool empty() const { return views.empty(); }
    const ExplodedView* find(const juce::String& id) const;
};

juce::var toJson(const PresentationData& data);
bool fromJson(const juce::var& json, PresentationData& data, juce::String& error);

struct InstanceCentre { juce::String instanceId; std::array<double, 3> centre {}; };

// Displacement of every instance (mm, world axes) at amount 1, from the assembled (true) centres. Instances that do
// not move are absent. Deterministic; reads only its arguments.
std::map<juce::String, std::array<double, 3>> computeOffsets(const ExplodedView& view, const std::vector<InstanceCentre>& centres, const CadMechanics& mechanics);
}
}
