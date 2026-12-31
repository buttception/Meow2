/// @file
/// @brief The nebulas `nebula.create` makes, ready to change to taste.
#pragma once

#include <Meow2/Effects/Nebula.h>

#include <optional>
#include <span>
#include <string_view>

namespace Meow2::Editor
{
/// @brief A kind of nebula that can be made. Plain data.
struct NebulaKind
{
    std::string_view name;    ///< What the command calls it, such as "storm".
    std::string_view label;   ///< What the menu and the new entity are called.
    Effects::Nebula nebula{}; ///< Its settings.
};

/// @brief The kinds, in the menu's order.
/// @return Them.
[[nodiscard]] std::span<const NebulaKind> nebulaKinds();

/// @brief A kind by its name.
/// @param name One of nebulaKinds()'s names.
/// @return It, or nothing for an unknown one.
[[nodiscard]] std::optional<NebulaKind> nebulaKind(std::string_view name);
} // namespace Meow2::Editor
