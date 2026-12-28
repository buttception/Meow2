#pragma once

/// @file
/// @brief Point and spot lights for the GPU: what a light is to the renderer, and the per-view list and depth bins
///        that tiled lighting reads.

#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Meow2::Renderer
{
/// @brief One point or spot light for GpuScene::setLights(). Plain data.
struct LightDesc
{
    bool spot = false;                         ///< A cone along `direction`, or light in every direction.
    Math::Vec3 position{};                     ///< In the instances' space.
    Math::Vec3 direction{0.0F, 0.0F, 1.0F};    ///< Spot: the unit axis it shines along.
    Math::Color color{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour; alpha unused.
    float intensity = 1.0F;                    ///< Multiplies `color`: the brightness one metre away.
    float range = 10.0F;                       ///< Metres it reaches; > 0.
    float innerAngle = 0.3F;                   ///< Spot: radians from the axis to the edge of full brightness.
    float outerAngle = 0.5F;                   ///< Spot: radians from the axis to the cone's edge, below π / 2.
    bool castShadows = false;                  ///< Whether what it shines on casts shadows.
    float size = 0.0F;                         ///< Metres: the lamp's radius, which softens its shadows; 0: sharp.
    float fogStrength = 1.0F;                  ///< How brightly it shows in fog; 1 is realistic, 0 not at all.
    bool everywhere = false; ///< A sun: it reaches everything in view, however far, and is never left out.
    std::uint64_t key = 0;   ///< Names it from frame to frame, so its shadow maps are kept; 0: its place in the list.
};

/// @brief One view's lights, ready to upload: what buildLightGrid() makes. Plain data.
struct LightGrid
{
    std::vector<Shader::LightData> lights{};            ///< The lights in view, nearest first by view depth.
    std::vector<std::uint32_t> sources{};               ///< Each one's index in the list it was picked from.
    std::vector<float> fogStrengths{};                  ///< How brightly each one shows in fog.
    std::array<std::uint32_t, MEOW2_LIGHT_BINS> bins{}; ///< Per slice of view depth: the first and last light that
                                                        ///< reach it (low and high 16 bits).
    float binScale = 0.0F;                              ///< Bins per metre of view depth.
    std::uint32_t dropped = 0;                          ///< Lights in view past MEOW2_MAX_LIGHTS, left out.
};

/// @brief A sphere around everything a light reaches. For a narrow spot it's much smaller than its range.
/// @param light The light.
/// @return The sphere, in the light's space.
[[nodiscard]] Math::Sphere lightBounds(const LightDesc& light);

/// @brief A light as shaders read it, without shadows.
/// @param light The light.
/// @return Its record.
[[nodiscard]] Shader::LightData lightData(const LightDesc& light);

/// @brief Picks a view's lights and sorts them into depth bins.
///
/// Lights outside the frustum, or that emit nothing, are left out. The rest are sorted by view depth, so the lights
/// that reach any one slice of depth are close together in the list, and a first and last index per slice describe them
/// well (Drobot 2017, "Improved culling for tiled and clustered rendering").
/// Lights that shine `everywhere` come first, are in every slice, and don't make the slices any thicker.
/// @param lights  The scene's lights.
/// @param view    World → view.
/// @param frustum The view's frustum, in the lights' space.
/// @param grid    [out] Filled; its memory is reused from call to call.
void buildLightGrid(std::span<const LightDesc> lights, const Math::Mat4& view, const Math::Frustum& frustum,
                    LightGrid& grid);
} // namespace Meow2::Renderer
