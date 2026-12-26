#pragma once

/// @file
/// @brief Environment: a scene's sun and exposure, saved with the scene until lights are entities of their own.

#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace Meow2::Scene
{
/// @brief Whether a scene is a 3D or a 2D one.
enum class SceneMode : std::uint8_t
{
    ThreeD, ///< A 3D scene: the sky behind it, the editor's orbit and fly cameras.
    TwoD, ///< A 2D scene in the XY plane: Environment::background behind it instead of the sky, and the editor views it
          ///< from the front, orthographic, panning and zooming (sprites, tilemaps, 2D physics).
};

/// @brief How much GPU time 3D bounced light may take: more gives steadier light.
enum class BounceQuality : std::uint8_t
{
    Low,    ///< 64 rays per probe and update: the cheapest; light in corners lit only by bounces may shimmer a little.
    Medium, ///< 128 rays: steady in most scenes, about 1.5 times Low's GPU time.
    High,   ///< 256 rays, averaged over more updates: the steadiest, about 2.5 times Low's GPU time.
};

/// @brief How 3D bounced light traces its rays.
enum class BounceTracing : std::uint8_t
{
    Auto,     ///< With ray tracing where the GPU has it, through the scene as voxels where it doesn't.
    Software, ///< Through voxels everywhere: the same light on every GPU, but coarser (walls thinner than about a
              ///< quarter of a metre near the camera may let light through).
};

/// @brief A scene's sun, sky light and exposure: a scene setting (environment(), setEnvironment()), one per scene,
///        saved as the scene file's `[settings.Environment]`. Plain data.
///
/// The sun is given by two angles, as a person would set it: how high it stands and which way it comes from.
struct Environment
{
    float sunElevation = 35.0F;                   ///< Degrees above the horizon: −10 (just set) to 90 (overhead).
    float sunAzimuth = 30.0F;                     ///< Degrees around +Y from +Z, towards +X.
    Math::Color sunColor{1.0F, 1.0F, 1.0F, 1.0F}; ///< Linear colour; the sky tints it further.
    float sunIntensity = 3.0F;                    ///< Multiplies sunColor (the sun's illuminance in scene units).
    float exposure = 1.0F;                        ///< Scales the final colour before the tone curve.
    SceneMode mode = SceneMode::ThreeD;           ///< 3D or 2D (what's drawn behind it, how editors view it).
    Math::Color background{0.19F, 0.3F, 0.47F,
                           1.0F}; ///< 2D: the colour behind everything, linear (a 3D scene has the sky).
    bool autoExposure = false;    ///< 3D: follow the picture's brightness, as an eye does; exposure then brightens or
                                  ///< darkens the result.
    float autoExposureMin = 0.1F; ///< The least automatic exposure multiplies by (bright scenes). Above 0.
    float autoExposureMax = 8.0F; ///< The most it multiplies by, so night stays dark. At least autoExposureMin.
    float autoExposureToLight = 3.0F; ///< How fast it adapts when the picture gets brighter, per second.
    float autoExposureToDark = 1.0F; ///< How fast it adapts when the picture gets darker, per second (eyes are slower).
    float sunSize = 0.0F; ///< Degrees across the sun's disc: the larger, the softer its shadows get with distance from
                          ///< what casts them (the real sun: 0.53). 0: sharp edges, as before version 4. The sun in
                          ///< the sky is drawn this wide too, but never smaller than the real one.
    bool rayTracedShadows = false; ///< Trace the shadows of the sun and the four lights largest on screen with rays
                                   ///< where the GPU can; elsewhere, and for other lights, shadow maps.
    Math::Color ambient{1.0F, 1.0F, 1.0F, 1.0F}; ///< 2D: the light everywhere, on sprites that are `lit`. White shows
                                                 ///< them as they are; darken it for lights to stand out.
    bool bloom = false;          ///< Bright parts of the picture glow over what's around them, as in a camera's lens.
    float bloomIntensity = 0.6F; ///< How strong the glow is; 0 and up.
    float bloomThreshold = 1.0F; ///< How bright a colour must be to glow: 1 is white, 0 makes everything glow a little.
    float bloomSpread = 0.7F;    ///< How far it reaches, 0 (close) to 1 (wide).
    bool bouncedLight = false;   ///< Glowing things light what's around them, and lit surfaces pass some light on, in
                                 ///< their colour. 2D: colliders block it as they do shadows. 3D: the sky lights only
                                 ///< what it can be seen from; traced with ray tracing or through voxels.
    float bounceIntensity = 1.0F; ///< How strong the light passed on is; 0 and up. 1 is realistic.
    BounceQuality bounceQuality = BounceQuality::Medium; ///< 3D: how much GPU time bounced light may take.
    BounceTracing bounceTracing = BounceTracing::Auto;   ///< 3D: how its rays are traced.
    bool ambientOcclusion = false;    ///< 3D: corners, creases and what stands close to something get less of the light
                                      ///< from all around, worked out from the picture.
    float occlusionRadius = 1.0F;     ///< How far away something may be to darken a surface, in metres; above 0.
    float occlusionStrength = 1.0F;   ///< How dark it gets; 1 is realistic, 0 not at all.
    bool screenReflections = false;   ///< 3D: polished surfaces reflect what's in the picture; what isn't in it comes
                                      ///< from the sky and the bounced light, as without this.
    float reflectionRoughness = 0.5F; ///< The roughness from which surfaces don't, 0..1. Lower is cheaper.
    bool fog = false; ///< 3D: haze between the camera and what it sees, lit by the sun, the sky and the lamps.
    Math::Color fogColor{1.0F, 1.0F, 1.0F,
                         1.0F};                  ///< How much of the light that hits it it passes on, linear: tints it.
    Math::Color fogGlow{0.0F, 0.0F, 0.0F, 1.0F}; ///< Light of its own, linear, as a nebula has: what very deep fog
                                                 ///< shows without any other light.
    float fogDensity =
        0.02F;               ///< How thick it is, per metre: 0.02 hides about two thirds of what's 50 m away. 0 and up.
    float fogHeight = 0.0F;  ///< The height (Y, in metres) up to which it's that thick.
    float fogFalloff = 0.0F; ///< How fast it thins out above that, per metre: 0.2 leaves a third 5 m higher. 0: the
                             ///< same at every height.
    float fogAnisotropy = 0.5F; ///< How much brighter it is when looking towards a light, 0 (the same from everywhere)
                                ///< to 0.9 (a tight glow); below 0, looking away from it.
    float fogSky = 1.0F;        ///< How much of it covers the empty sky, 0 (none) to 1.
    bool lightShafts = true;    ///< Lamps light the fog and shadows show in it, as beams; without, it's evenly lit and
                                ///< costs next to nothing.
    float fogDistance = 64.0F;  ///< How far away lamps and shadows show in it, in metres. Nearer is finer.
    float contrast = 1.0F;      ///< Below 1 brings dark and bright closer together, above 1 apart; 0 to 3.
    float saturation = 1.0F;    ///< How strong colours are: 0 is black and white, 1 leaves them, up to 3.
    float temperature = 0.0F;   ///< Warmer (orange, up to 1) or colder (blue, down to -1).
    float tint = 0.0F;          ///< Towards magenta (up to 1) or green (down to -1).
    Math::Color shadowTint{1.0F, 1.0F, 1.0F, 1.0F};    ///< Multiplies the dark parts, linear; white leaves them.
    Math::Color midtoneTint{1.0F, 1.0F, 1.0F, 1.0F};   ///< Likewise, what's neither dark nor bright.
    Math::Color highlightTint{1.0F, 1.0F, 1.0F, 1.0F}; ///< Likewise, the bright parts.
    float vignette = 0.0F;                             ///< How much darker the corners are: 0 not at all, 1 black.
    float filmGrain = 0.0F;                            ///< How grainy the picture is, 0 to 1.
    float colorFringing = 0.0F;  ///< How far red and blue drift apart towards the corners, as in a cheap lens, 0 to 1.
    bool depthOfField = false;   ///< 3D: only one distance is sharp, as in a photo; perspective cameras only.
    float focusDistance = 10.0F; ///< That distance from the camera, in metres; above 0.
    float focusRange = 2.0F;     ///< How deep the zone around it is that's sharp too, in metres.
    float focusBlur = 1.0F;      ///< How blurred the far distance is: the blur's radius in percent of the picture's
                                 ///< height, 0 to 5.
    bool motionBlur = false;     ///< 3D: what moves fast smears, the camera's turning included.
    float motionBlurAmount = 0.5F; ///< How long the smears are: 1 is a film camera (1/48 s), up to 2. The same at any
                                   ///< frame rate.
};

/// @brief The unit direction towards the sun.
/// @param environment The angles.
/// @return The direction (left-handed, +Y up).
[[nodiscard]] Math::Vec3 sunDirection(const Environment& environment);

/// @brief The scene's environment setting.
/// @param scene The scene.
/// @return Its Environment, or the default one when none was set.
[[nodiscard]] Environment environment(const Scene& scene);

/// @brief Sets the scene's environment.
/// @param scene       The scene.
/// @param environment The sun and exposure.
void setEnvironment(Scene& scene, const Environment& environment);

/// @brief Whether the scene has its own environment (one was set or read from its file).
/// @param scene The scene.
/// @return True if it has.
[[nodiscard]] bool hasEnvironment(const Scene& scene);

/// @brief Whether a scene is 2D (its Environment's mode).
/// @param scene The scene.
/// @return True for a 2D scene.
[[nodiscard]] inline bool is2D(const Scene& scene)
{
    return environment(scene).mode == SceneMode::TwoD;
}

/// @brief An entity with an Environment component: how scene files before Environment became a setting kept it
///        (readScene() folds it into the setting).
/// @param scene The scene.
/// @return The first such entity, or nothing.
[[nodiscard]] std::optional<entt::entity> findEnvironment(const Scene& scene);
} // namespace Meow2::Scene
