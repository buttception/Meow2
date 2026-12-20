#pragma once

/// @file
/// @brief 2D lighting: a scene's lights and what blocks them, turned into the light grid and shadow maps that
///        `shaders/Sprites.hlsl` lights sprites with.

#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Meow2::Renderer
{
/// @brief The most 2D lights one view is lit by; those farthest from its middle are left out.
inline constexpr std::uint32_t c_maxLights2D = 256;

/// @brief The most of them that cast shadows in one view; the rest shine through, the farthest from its middle first.
inline constexpr std::uint32_t c_maxShadowLights2D = 64;

/// @brief Directions in a light's shadow map, evenly round the circle: about a third of a degree each.
inline constexpr std::uint32_t c_shadowDirections2D = 1024;

/// @brief Numbers in a light's shadow map: the directions, then halved and halved again down to one (the last is
///        unused, so a map's size is a power of two).
inline constexpr std::uint32_t c_shadowMapSize2D = 2 * c_shadowDirections2D;

/// @brief The most cells the light grid has on each side.
inline constexpr std::uint32_t c_maxLightCells2D = 64;

/// @brief What shape a 2D light has.
enum class Light2DKind : std::uint8_t
{
    Point, ///< A circle.
    Spot,  ///< A cone in the plane.
    Global ///< Everywhere alike.
};

/// @brief One 2D light, from a Scene::Light. Plain data.
struct Light2DDesc
{
    Light2DKind kind = Light2DKind::Point;                              ///< Its shape.
    Math::Vec3 position{};                                              ///< Where it is; Z only matters to normal maps.
    Math::Vec2 direction{0.0F, 1.0F};                                   ///< Spot: where it points, a unit vector.
    Math::Vec3 color{1.0F, 1.0F, 1.0F};                                 ///< Linear colour × intensity.
    float range = 10.0F;                                                ///< How far it reaches, world units; > 0.
    float innerAngle = 0.0F;                                            ///< Spot: full brightness up to here, radians.
    float outerAngle = 0.0F;                                            ///< Spot: nothing from here on, radians.
    bool castShadows = false;                                           ///< Whether occluders block it.
    float size = 0.0F;                                                  ///< The lamp's radius: softens shadows; ≥ 0.
    std::int32_t firstLayer = std::numeric_limits<std::int32_t>::min(); ///< The lowest sorting layer it lights.
    std::int32_t lastLayer = std::numeric_limits<std::int32_t>::max();  ///< The highest sorting layer it lights.
};

/// @brief Something that blocks 2D light: closed outlines, or an open line. Plain data.
///
/// A closed shape is lit itself and casts its shadow from its far side, as seen from the light: a wall shows its
/// bricks, and what's behind it is dark. A light inside a closed shape (a torch held within its carrier's collider)
/// isn't blocked by it. An open line has no inside, so it casts from where it is.
struct Occluder2D
{
    std::vector<std::vector<Math::Vec2>> outlines; ///< World X and Y. Closed: counter-clockwise round what's solid,
                                                   ///< clockwise round holes in it.
    bool closed = true;                            ///< Whether each outline's last point joins its first.
    Math::Vec2 min{};                              ///< The box around all points.
    Math::Vec2 max{};                              ///< The box around all points.
};

/// @brief Everything that lights a 2D scene's sprites, ready for any camera. Plain data, cheap to copy: occluders are
///        shared, never changed in place.
struct SpriteLighting
{
    Math::Color ambient{1.0F, 1.0F, 1.0F, 1.0F};                ///< The light everywhere (Environment::ambient).
    std::vector<Light2DDesc> lights{};                          ///< The scene's lights.
    std::vector<std::shared_ptr<const Occluder2D>> occluders{}; ///< What blocks them.
    float bounce = 0.0F; ///< How strong the light from glowing sprites and lit walls is (Bounce2D); 0: none.
};

/// @brief A 2D light as `shaders/Sprites.hlsl` reads it. Plain data.
struct Light2DGpu
{
    Math::Vec4 position{};       ///< xyz: where it is; w: 1 / range (0: global).
    Math::Vec4 color{};          ///< rgb: linear colour × intensity; w: the lamp's radius.
    Math::Vec4 cone{};           ///< xy: where a spot points; z: cosine of its outer angle (−2: not a spot); w: 1 /
                                 ///< (cosine of its inner angle − z).
    std::int32_t firstLayer = 0; ///< The lowest sorting layer it lights.
    std::int32_t lastLayer = 0;  ///< The highest sorting layer it lights.
    std::int32_t shadowMap = -1; ///< Its place among the shadow maps; −1: no shadows.
    std::uint32_t padding = 0;   ///< Pads to 64 bytes.
};
static_assert(sizeof(Light2DGpu) == 64, "Sprites.hlsl reads 64 bytes per light");

/// @brief The lights of one view: a grid over an area of the world, with a bit per light in each cell that the light
///        reaches, so a pixel only looks at the lights near it. Plain data.
struct LightGrid2D
{
    Math::Vec2 origin{};              ///< The corner with the smallest X and Y.
    float cellSize = 1.0F;            ///< A cell's width and height, world units.
    std::uint32_t wide = 0;           ///< Cells across.
    std::uint32_t high = 0;           ///< Cells up.
    std::uint32_t words = 0;          ///< 32-bit words per cell: a bit per light.
    std::vector<Light2DGpu> lights;   ///< The lights that reach the area.
    std::vector<std::uint32_t> cells; ///< wide × high × words, row by row from the origin.
    std::vector<float> shadowMaps;    ///< c_shadowMapSize2D numbers for each light with a shadow map (shadowMap2D()).
    std::uint32_t dropped = 0;        ///< Lights left out past c_maxLights2D.
};

/// @brief A scene's enabled lights as 2D ones, for entities with a WorldTransform.
/// @param scene    The scene.
/// @param[out] out Cleared, then filled.
void gatherLights2D(Scene::Scene& scene, std::vector<Light2DDesc>& out);

/// @brief Makes an occluder's box from its outlines, and turns a closed shape's single outline counter-clockwise.
/// @param[in,out] occluder The occluder; shapes with several outlines must already turn the right way.
void finishOccluder(Occluder2D& occluder);

/// @brief What blocks a light in each direction: 1 / the distance to the nearest blocker (0 for none), for
///        c_shadowDirections2D directions counter-clockwise from +X (each at its middle), followed by coarser versions
///        that hold the larger of each two.
///
/// 1 / distance because it changes evenly along a straight wall, so in-between directions can be interpolated, and the
/// coarser versions find a blocker anywhere in a wide range of directions with one look.
/// @param light     The light.
/// @param occluders What may block it.
/// @param[out] out  c_shadowMapSize2D numbers; replaced.
void shadowMap2D(const Light2DDesc& light, std::span<const std::shared_ptr<const Occluder2D>> occluders,
                 std::span<float, c_shadowMapSize2D> out);

/// @brief The part of the world an orthographic camera sees.
/// @param viewProjection The camera's view-projection matrix.
/// @return The box around it; nothing for a perspective camera, which sees more of the world the farther away it is.
[[nodiscard]] std::optional<Math::MinMax> orthographicView(const Math::Mat4& viewProjection);

/// @brief The light grid and shadow maps for an area of the world: what the sprites in a view cover.
/// @param lighting The lights and occluders.
/// @param min      The area's corner with the smallest X and Y.
/// @param max      The opposite corner; not below `min`.
/// @param[out] out Replaced; its memory is reused.
void buildLightGrid2D(const SpriteLighting& lighting, Math::Vec2 min, Math::Vec2 max, LightGrid2D& out);
} // namespace Meow2::Renderer
