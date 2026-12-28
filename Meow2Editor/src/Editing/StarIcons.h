#pragma once

/// @file
/// @brief The stars' icons in the editor viewport (an EntityIcons kind): a star is easily lost far away, its icon
/// isn't.

#include "Editing/EntityIcons.h"

#include <Meow2/Scene/Star.h>

namespace Meow2::Editor
{
/// @brief A star's icon: a disc with long rays, filled while it's on. Selected, its surface in metres, and the distance
///        at which it lights with its intensity when it has one.
/// @param star The star.
/// @return The shape.
[[nodiscard]] IconShape starIconShape(const Scene::Star& star);

/// @brief Adds the star kind: every entity with a `Scene::Star`.
/// @param icons Where to add it.
void registerStarIcon(EntityIcons& icons);
} // namespace Meow2::Editor
