#pragma once

/// @file
/// @brief Canvases in the world (UiWorldCanvas): their page, their bend, and where a ray from the pointer meets them.
///
/// A panel has three spaces: its **page** in canvas units (x right, y down from the top-left corner, as UiBox counts),
/// its **local** space in metres (the entity's own: x right, y up, the reader at −Z), and the world. Bent, the page is
/// laid around a cylinder whose axis is vertical: a distance along the page stays that distance along the bend, so
/// nothing on it is stretched.
/// @par Thread safety
/// The functions keep no state; those taking a Scene read it, so they run where it may be read.

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/Math/Ray.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <optional>
#include <vector>

namespace Meow2::GameUi
{
/// @brief One canvas in the world, ready to draw or to point at. Plain data.
struct UiPanel
{
    entt::entity canvas = entt::null;  ///< The canvas's entity.
    Math::Mat4 world{};                ///< Its local space to the world, as its entity has it (UiFacing::Fixed).
    float width = 0.0F;                ///< Local metres across, along the bend.
    float height = 0.0F;               ///< Local metres up.
    float unitsPerMeter = 1.0F;        ///< Page units in a local metre.
    float bend = 0.0F;                 ///< Radians around the vertical axis, positive towards the reader; 0 flat.
    UiFacing facing = UiFacing::Fixed; ///< Whether it turns to the camera.
    bool onTop = false;                ///< Drawn over the scene.
    float brightness = 1.0F;           ///< Multiplies its colours.
    float lens = 0.0F;                 ///< Its UiEffects' bulge or pinch (canvasLens()).
};

/// @brief A panel and what's on it, for the renderer. Plain data.
struct UiPanelPicture
{
    UiPanel panel{};             ///< The panel.
    std::vector<UiQuad> quads{}; ///< What to draw, in page units.
};

/// @brief Where a ray meets a panel. Plain data.
struct UiPanelHit
{
    float x = 0.0F;        ///< Page units from the left.
    float y = 0.0F;        ///< From the top.
    float distance = 0.0F; ///< Along the ray, in its direction's lengths.
};

/// @brief Every canvas in the world that isn't hidden or inside another canvas, in EntityId order.
/// @param scene The scene, its world transforms up to date.
/// @return The panels.
[[nodiscard]] std::vector<UiPanel> worldPanels(const Scene::Scene& scene);

/// @brief One canvas in the world.
/// @param scene  The scene, its world transforms up to date.
/// @param canvas The canvas.
/// @return The panel, or nothing when the entity isn't a canvas in the world.
[[nodiscard]] std::optional<UiPanel> worldPanel(const Scene::Scene& scene, entt::entity canvas);

/// @brief A panel's page: its size in canvas units.
/// @param panel The panel.
/// @return Width and height.
[[nodiscard]] Math::Vec2 panelPage(const UiPanel& panel) noexcept;

/// @brief A panel's local space to the world as a camera sees it: turned to the camera when it faces it.
/// @param panel  The panel.
/// @param camera The camera.
/// @return The matrix.
[[nodiscard]] Math::Mat4 panelMatrix(const UiPanel& panel, const Math::Transform& camera) noexcept;

/// @brief A point of the page in the panel's local space.
/// @param panel The panel.
/// @param x     Page units from the left.
/// @param y     From the top.
/// @return Metres from the panel's middle.
[[nodiscard]] Math::Vec3 panelPoint(const UiPanel& panel, float x, float y) noexcept;

/// @brief Where a ray first meets a panel, from either side.
/// @param panel The panel.
/// @param world Its panelMatrix() for the camera the ray is from.
/// @param ray   The ray, in the world.
/// @return The place on its page that shows there (its bulge or pinch undone), or nothing when the ray passes it.
[[nodiscard]] std::optional<UiPanelHit> hitPanel(const UiPanel& panel, const Math::Mat4& world,
                                                 const Math::Ray& ray) noexcept;
} // namespace Meow2::GameUi
