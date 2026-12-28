/// @file
/// @brief The stars `star.create` makes: suns of every type, and systems of several.
#pragma once

#include <Meow2/Math/Transform.h>
#include <Meow2/Scene/Star.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Editor
{
/// @brief One entity of a star system. Plain data.
struct StarPart
{
    std::string_view name;             ///< The entity's name.
    Math::Transform transform{};       ///< Where, from the system's root (the first part: from its own parent).
    std::optional<Scene::Star> star{}; ///< The star; none on the root of a system, which its stars turn with.
};

/// @brief A kind of star or system that can be made. Plain data.
struct StarKind
{
    std::string_view name;  ///< What the command calls it, such as "redDwarf".
    std::string_view label; ///< What the menu calls it.
};

/// @brief The kinds, in the menu's order.
/// @return Them.
[[nodiscard]] std::span<const StarKind> starKinds();

/// @brief The entities of a star or a system of them.
/// @param kind One of starKinds()'s names.
/// @return The root first, then what goes under it; empty for an unknown kind.
[[nodiscard]] std::vector<StarPart> starParts(std::string_view kind);
} // namespace Meow2::Editor
