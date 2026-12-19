#pragma once

/// @file
/// @brief The lights' icons in the editor viewport (an EntityIcons kind): a bulb or a lamp, and how far it reaches when
///        selected.

#include "Editing/EntityIcons.h"

#include <Meow2/Scene/Light.h>

namespace Meow2::Editor
{
/// @brief A light's icon: a bulb with rays for a point light, a shade opening along +Z for a spot; filled while it's
/// on.
///        Selected, its reach in metres: three circles of its range, or the spot's outer cone with its inner one.
/// @param light The light.
/// @return The shape.
[[nodiscard]] IconShape lightIconShape(const Scene::Light& light);

/// @brief Adds the light kind: every entity with a `Scene::Light`.
/// @param icons Where to add it.
void registerLightIcon(EntityIcons& icons);
} // namespace Meow2::Editor
