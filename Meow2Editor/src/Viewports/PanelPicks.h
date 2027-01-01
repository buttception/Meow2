#pragma once

/// @file
/// @brief Canvases in the world among what a click in the editor viewport hit.

#include "Viewports/GameTypes.h"

#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Scene/Scene.h>

#include <span>
#include <vector>

namespace Meow2::Editor
{
/// @brief The view a pick was made in. Plain data.
struct PickView
{
    Math::Transform camera{}; ///< The camera.
    Math::CameraLens lens{};  ///< Its lens.
    float width = 0.0F;       ///< The viewport's width, pixels.
    float height = 0.0F;      ///< Its height.
};

/// @brief Puts the canvases in the world under the cursor among a pick's hits, by depth: they aren't meshes, so the
///        GPU's pick pass doesn't see them. Each gives two hits, the canvas and then the element there, so a click
///        takes the panel and a second one at the same place what's on it. One that's on top comes before the meshes.
/// @param scene    The scene.
/// @param view     The view.
/// @param result   The pick.
/// @param entities Its hits' entities, one for each of `result.hits`.
/// @return The entities, the one to select first first.
[[nodiscard]] std::vector<entt::entity> withPanels(const Scene::Scene& scene, const PickView& view,
                                                   const PickResult& result, std::span<const entt::entity> entities);
} // namespace Meow2::Editor
