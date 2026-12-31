#pragma once

/// @file
/// @brief The nebulas' icons in the editor viewport (an EntityIcons kind), with the outline a nebula fills.

#include "Editing/EntityIcons.h"

#include <Meow2/Effects/Nebula.h>
#include <Meow2/Math/Types.h>

namespace Meow2::Editor
{
/// @brief A nebula's icon: a small cloud, with a bolt when it has lightning. Selected, its outline in metres.
/// @param nebula The nebula.
/// @param scale  The entity's scale in the world, which stretches the outline.
/// @return The shape.
[[nodiscard]] IconShape nebulaIconShape(const Effects::Nebula& nebula, const Math::Vec3& scale);

/// @brief Adds the nebula kind: every entity with an `Effects::Nebula`.
/// @param icons Where to add it.
void registerNebulaIcon(EntityIcons& icons);
} // namespace Meow2::Editor
