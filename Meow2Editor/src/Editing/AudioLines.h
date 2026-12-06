#pragma once

/// @file
/// @brief audioLines(): the selected AudioSources' ranges drawn as circles in the editor viewport.

#include <Meow2/Graphics/Renderer/DebugLines.h>
#include <Meow2/Scene/Scene.h>

#include <span>
#include <vector>

namespace Meow2::Editor
{
/// @brief The colour of a sound's full-volume range (a light blue, apart from colliders and the gizmo).
inline constexpr Math::Color c_audioNearColor{0.45F, 0.75F, 1.0F, 1.0F};

/// @brief The colour of a sound's far range (a darker blue: beyond it the sound gets no quieter).
inline constexpr Math::Color c_audioFarColor{0.25F, 0.4F, 0.85F, 1.0F};

/// @brief The ranges of the spatial AudioSources on the selected entities, in world space: a circle at minDistance
///        (full volume inside) and one at maxDistance (no quieter beyond), around the entity's world position.
///
/// In a 3D scene each range is three circles, one around each world axis; in a 2D scene (Scene::is2D()) one circle in
/// the XY plane, where planar sounds measure their distance. Unity draws an audio source's range the same way.
/// @param scene    The scene (with world transforms up to date).
/// @param selected The selected entities.
/// @return The lines; none for sources that aren't spatial.
[[nodiscard]] std::vector<Renderer::DebugLine> audioLines(const Scene::Scene& scene,
                                                          std::span<const entt::entity> selected);
} // namespace Meow2::Editor
