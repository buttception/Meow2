/// @file
/// @brief The effects `effect.create` makes: ready-made starting points for explosions, fire, exhausts, beams and
/// trails.
#pragma once

#include <Meow2/Effects/EffectComponents.h>
#include <Meow2/Math/Transform.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Editor
{
/// @brief One entity of an effect. Plain data.
struct EffectPart
{
    std::string_view name;                             ///< The entity's name.
    Math::Transform transform{};                       ///< Where, from the effect's root (the first part: from its own
                                                       ///< parent).
    std::optional<Effects::ParticleEmitter> emitter{}; ///< Its particles.
    std::optional<Effects::Trail> trail{};             ///< Its trail.
    std::optional<Effects::Beam> beam{};               ///< Its beam.
};

/// @brief A kind of effect that can be made. Plain data.
struct EffectKind
{
    std::string_view name;  ///< What the command calls it, such as "explosion".
    std::string_view label; ///< What the menu calls it.
};

/// @brief The kinds, in the menu's order.
/// @return Them.
[[nodiscard]] std::span<const EffectKind> effectKinds();

/// @brief The entities of an effect.
/// @param kind One of effectKinds()'s names.
/// @param twoD For a 2D scene: what goes along +Z in 3D goes along +Y there.
/// @return The root first, then what goes under it; empty for an unknown kind.
[[nodiscard]] std::vector<EffectPart> effectParts(std::string_view kind, bool twoD);
} // namespace Meow2::Editor
