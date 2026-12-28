/// @file
/// @brief The icons of particles, trails and beams in the editor viewport.
#pragma once

#include "Editing/EntityIcons.h"

#include <Meow2/Effects/EffectComponents.h>

namespace Meow2::Editor
{
/// @brief An emitter's icon: a burst of short lines. Selected, where its particles start and which way they go.
/// @param emitter The emitter.
/// @param twoD    Whether its scene is a 2D one: a cone opens along +Y there.
/// @return The shape.
[[nodiscard]] IconShape emitterIconShape(const Effects::ParticleEmitter& emitter, bool twoD = false);

/// @brief Adds the effect kinds: every entity with a ParticleEmitter, a Trail or a Beam.
/// @param icons Where to add them.
void registerEffectIcons(EntityIcons& icons);
} // namespace Meow2::Editor
