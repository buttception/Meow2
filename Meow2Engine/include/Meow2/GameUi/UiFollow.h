#pragma once

/// @file
/// @brief Where elements that follow entities go (UiFollow): brackets, names and arrows over things in the scene.
///
/// @par Thread safety
/// The function keeps no state; it reads the scene, so it runs where it may be read.

#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Camera.h>

#include <functional>
#include <optional>

namespace Meow2::GameUi
{
/// @brief What the followers are placed for. Plain data.
struct UiFollowView
{
    Math::Transform camera{}; ///< The camera that shows the scene.
    Math::CameraLens lens{};  ///< Its lens.
    float width = 0.0F;       ///< The screen's width, pixels.
    float height = 0.0F;      ///< Its height, pixels.
    bool playing = false;     ///< Whether the game runs: followers without a target are then hidden.
};

/// @brief A sphere around an entity's meshes that doesn't change as it turns; empty when it has none.
using UiTargetBounds = std::function<std::optional<Math::Sphere>(entt::entity)>;

/// @brief Places every follower on a screen canvas for one view (see UiFollow).
/// @param scene  The scene, its world transforms up to date.
/// @param view   The camera and the screen.
/// @param bounds Finds a target's size (only asked for with UiFollow::fit).
/// @return The placements, for layoutUi().
[[nodiscard]] UiPlacements placeFollowers(const Scene::Scene& scene, const UiFollowView& view,
                                          const UiTargetBounds& bounds);
} // namespace Meow2::GameUi
