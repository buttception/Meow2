/// @file
/// @brief The ready-made nebulas (NebulaPresets.h).

#include "Editing/NebulaPresets.h"

#include <algorithm>
#include <array>

namespace Meow2::Editor
{
namespace
{
using Effects::Nebula;
using Effects::NebulaShape;

constexpr std::array c_kinds{
    NebulaKind{.name = "nebula", .label = "Nebula"},
    // Thick enough to hide a ship, and dangerous to stay in.
    NebulaKind{.name = "storm",
               .label = "Lightning storm",
               .nebula = Nebula{.size = {500.0F, 260.0F, 500.0F},
                                .visibility = 40.0F,
                                .coverage = 0.8F,
                                .puffSize = 90.0F,
                                .color = {0.4F, 0.5F, 0.8F, 1.0F},
                                .colorDeep = {0.08F, 0.07F, 0.22F, 1.0F},
                                .glow = {0.08F, 0.1F, 0.35F, 1.0F},
                                .glowStrength = 0.08F,
                                .lightning = true}},
    // Glows by itself, as gas around young stars does.
    NebulaKind{.name = "ember",
               .label = "Glowing red nebula",
               .nebula = Nebula{.visibility = 90.0F,
                                .color = {1.0F, 0.45F, 0.2F, 1.0F},
                                .colorDeep = {0.6F, 0.04F, 0.08F, 1.0F},
                                .glow = {1.0F, 0.22F, 0.1F, 1.0F},
                                .glowStrength = 0.25F}},
    // Hides best: dust passes no light on.
    NebulaKind{.name = "dust",
               .label = "Dark dust cloud",
               .nebula = Nebula{.visibility = 30.0F,
                                .coverage = 0.65F,
                                .detail = 0.8F,
                                .color = {0.3F, 0.22F, 0.17F, 1.0F},
                                .colorDeep = {0.07F, 0.05F, 0.04F, 1.0F},
                                .glowStrength = 0.0F}},
    // Flat and wide, to fly over and dive into; several fit side by side.
    NebulaKind{.name = "bank",
               .label = "Cloud bank",
               .nebula = Nebula{.shape = NebulaShape::Box,
                                .size = {1200.0F, 120.0F, 1200.0F},
                                .visibility = 70.0F,
                                .coverage = 0.7F,
                                .softness = 0.4F,
                                .puffSize = 110.0F}},
};
} // namespace

std::span<const NebulaKind> nebulaKinds()
{
    return c_kinds;
}

std::optional<NebulaKind> nebulaKind(std::string_view name)
{
    const auto found = std::ranges::find(c_kinds, name, &NebulaKind::name);
    return found != c_kinds.end() ? std::optional{*found} : std::nullopt;
}
} // namespace Meow2::Editor
