/// @file
/// @brief Environment (Environment.h).

#include <Meow2/Math/Color.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Scene/Environment.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Meow2::Scene
{
namespace
{
/// @brief The unit direction at two angles in degrees.
Math::Vec3 directionAt(float elevationDegrees, float azimuthDegrees)
{
    const float elevation = Math::toRadians(elevationDegrees);
    const float azimuth = Math::toRadians(azimuthDegrees);
    return {std::cos(elevation) * std::sin(azimuth), std::sin(elevation), std::cos(elevation) * std::cos(azimuth)};
}

// The sun's light is gone at this elevation, and the moon's begins: never both, since there's one set of sun shadows.
constexpr float c_sunGone = -2.0F;
constexpr float c_moonFull = -8.0F; ///< The sun's elevation from which the moon shines with all its light.
} // namespace

Math::Vec3 sunDirection(const Environment& environment)
{
    return directionAt(environment.sunElevation, environment.sunAzimuth);
}

Math::Vec3 moonDirection(const Environment& environment)
{
    return directionAt(environment.moonElevation, environment.moonAzimuth);
}

float nightAmount(const Environment& environment)
{
    if (environment.sky == SkyKind::Space || !(environment.sunIntensity > 0.0F))
    {
        return 1.0F;
    }
    return 1.0F - Math::smoothstep(-10.0F, 0.0F, environment.sunElevation);
}

float moonLitFraction(float phase)
{
    return 0.5F - 0.5F * std::cos(phase * 2.0F * std::numbers::pi_v<float>);
}

KeyLight keyLight(const Environment& environment)
{
    KeyLight sun{.direction = sunDirection(environment),
                 .color = environment.sunColor,
                 .intensity = environment.sunIntensity,
                 .sizeDegrees = environment.sunSize};
    // Scenes without a moon keep their sun as it is, also below the horizon: they were made that way.
    if (environment.sky == SkyKind::Space || !(environment.moon > 0.0F))
    {
        return sun;
    }
    const bool noSun = !(environment.sunIntensity > 0.0F);
    if (!noSun && environment.sunElevation > c_sunGone)
    {
        sun.intensity *= Math::smoothstep(c_sunGone, 1.0F, environment.sunElevation);
        return sun;
    }
    const float dark = noSun ? 1.0F : 1.0F - Math::smoothstep(c_moonFull, c_sunGone, environment.sunElevation);
    // Rising and setting, as the sun does.
    const float risen = Math::smoothstep(-1.0F, 2.0F, environment.moonElevation);
    return {.direction = moonDirection(environment),
            .color = environment.moonColor,
            .intensity = environment.moon * moonLitFraction(environment.moonPhase) * dark * risen,
            .sizeDegrees = environment.sunSize, // the scene's softness: the moon looks as large as the sun
            .moon = true};
}

Environment randomSky(std::uint32_t seed, Environment environment, bool keepColors)
{
    constexpr std::uint32_t c_seedMask = 0xFFFFFF; // the shader gets it as a float, exact up to 24 bits
    environment.skySeed = seed & c_seedMask;
    if (keepColors)
    {
        return environment;
    }
    Math::Random random{environment.skySeed};
    // Hues in turns of the colour wheel. One, a neighbour and one from the other side of the wheel: colours picked one
    // by one rarely go together.
    const auto color = [&random](float hue, float leastSaturation, float mostSaturation, float value)
    {
        return Math::fromHsv({(hue - std::floor(hue)) * 360.0F, random.range(leastSaturation, mostSaturation), value});
    };
    const float hue = random.nextFloat();
    const float neighbour = hue + random.range(0.08F, 0.2F) * (random.chance(0.5F) ? 1.0F : -1.0F);
    environment.nebulaColor = color(hue, 0.7F, 0.95F, random.range(0.45F, 0.7F));
    environment.nebulaColor2 = color(neighbour, 0.7F, 0.95F, random.range(0.4F, 0.65F));
    environment.nebulaColor3 = color(hue + random.range(0.4F, 0.6F), 0.6F, 0.9F, random.range(0.35F, 0.55F));
    // Stars are pale: strong colours would look like lamps.
    const float starHue = random.nextFloat();
    environment.starColor = color(starHue, 0.3F, 0.55F, 1.0F);
    environment.starColor2 = color(starHue + 0.25F, 0.0F, 0.12F, 1.0F);
    environment.starColor3 = color(starHue + random.range(0.35F, 0.65F), 0.25F, 0.5F, 1.0F);
    environment.stars = random.range(0.8F, 1.4F);
    environment.starDensity = random.range(0.7F, 2.2F);
    environment.milkyWay = random.chance(0.6F) ? random.range(0.4F, 1.2F) : 0.0F;
    environment.nebula = random.range(0.5F, 1.4F);
    return environment;
}

Environment skyPreset(SkyPreset preset, Environment environment)
{
    environment.sky = preset == SkyPreset::Space ? SkyKind::Space : SkyKind::Planet;
    environment.sunColor = {1.0F, 1.0F, 1.0F, 1.0F};
    environment.sunIntensity = 3.0F;
    environment.stars = 1.0F;
    environment.starDensity = 1.0F;
    environment.milkyWay = 1.0F;
    environment.nebula = 0.0F;
    environment.moon = 0.15F;
    environment.moonElevation = 40.0F;
    environment.moonPhase = 0.5F;
    switch (preset)
    {
        case SkyPreset::Day:
            environment.sunElevation = 55.0F;
            environment.exposure = 2.5F;
            break;
        case SkyPreset::Sunset:
            environment.sunElevation = 2.0F;
            environment.exposure = 4.0F;
            break;
        case SkyPreset::Night:
            environment.sunElevation = -20.0F;
            environment.exposure = 4.0F;
            break;
        case SkyPreset::Space:
            environment.sunElevation = 35.0F;
            environment.exposure = 1.5F;
            environment.starDensity = 1.5F;
            environment.milkyWay = 0.7F;
            environment.nebula = 1.0F;
            environment.moon = 0.0F;
            break;
    }
    return environment;
}

std::optional<entt::entity> findEnvironment(const Scene& scene)
{
    const Scene::Registry& registry = scene.registry();
    if (!scene.isRegistered<Environment>())
    {
        return std::nullopt;
    }
    // The storage directly: EnTT views over a const registry need an allocator with a default constructor, which the
    // scene's hasn't.
    const auto* storage = registry.storage<Environment>();
    if (storage == nullptr || storage->empty())
    {
        return std::nullopt;
    }
    // A storage iterates its components; each() gives the entity with each.
    return std::get<0>(*storage->each().begin());
}

// The setting lives in the registry's context: one value per scene, outside any entity, gone with the scene.
Environment environment(const Scene& scene)
{
    const Environment* found = scene.registry().ctx().find<Environment>();
    return found != nullptr ? *found : Environment{};
}

void setEnvironment(Scene& scene, const Environment& environment)
{
    scene.registry().ctx().insert_or_assign(environment);
}

bool hasEnvironment(const Scene& scene)
{
    return scene.registry().ctx().contains<Environment>();
}
} // namespace Meow2::Scene
