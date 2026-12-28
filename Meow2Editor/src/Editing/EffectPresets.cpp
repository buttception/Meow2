/// @file
/// @brief The ready-made effects (EffectPresets.h).

#include "Editing/EffectPresets.h"

#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>

#include <array>

namespace Meow2::Editor
{
namespace
{
using Effects::Beam;
using Effects::EffectBlend;
using Effects::EmitterShape;
using Effects::ParticleEmitter;
using Effects::Trail;

constexpr std::array c_kinds{
    EffectKind{"particles", "Particles"},
    EffectKind{"explosion", "Explosion"},
    EffectKind{"fire", "Fire"},
    EffectKind{"smoke", "Smoke"},
    EffectKind{"sparks", "Sparks"},
    EffectKind{"engineExhaust", "Engine exhaust"},
    EffectKind{"trail", "Trail"},
    EffectKind{"laserBeam", "Laser beam"},
    EffectKind{"lightningArc", "Lightning arc"},
};

/// @brief Dark smoke that rolls upwards and thins out.
ParticleEmitter smoke()
{
    return {.rate = 12.0F,
            .maxParticles = 200,
            .radius = 0.2F,
            .coneAngle = 12.0F,
            .lifetimeMin = 2.0F,
            .lifetimeMax = 3.5F,
            .speedMin = 0.6F,
            .speedMax = 1.2F,
            .gravity = -0.02F,
            .drag = 0.3F,
            .turbulence = 0.6F,
            .turbulenceSize = 1.5F,
            .sizeStart = 0.5F,
            .sizeEnd = 2.2F,
            .sizeVariation = 0.3F,
            .colorStart = {0.09F, 0.09F, 0.1F, 0.45F},
            .colorEnd = {0.16F, 0.16F, 0.17F, 0.0F},
            .fadeIn = 0.15F,
            .spin = 25.0F,
            .cloudiness = 0.9F,
            .blend = EffectBlend::Alpha,
            .softness = 0.6F};
}

/// @brief Hot streaks that fly out and fall.
ParticleEmitter sparks()
{
    return {.rate = 80.0F,
            .maxParticles = 400,
            .radius = 0.05F,
            .coneAngle = 35.0F,
            .lifetimeMin = 0.3F,
            .lifetimeMax = 0.9F,
            .speedMin = 3.0F,
            .speedMax = 8.0F,
            .gravity = 1.0F,
            .drag = 0.4F,
            .sizeStart = 0.04F,
            .sizeEnd = 0.01F,
            .colorStart = {1.0F, 0.75F, 0.35F, 1.0F},
            .colorEnd = {1.0F, 0.25F, 0.05F, 0.0F},
            .brightness = 8.0F,
            .stretch = 0.04F,
            .softness = 0.0F};
}

std::vector<EffectPart> explosion()
{
    const ParticleEmitter fireball{.loop = false,
                                   .duration = 0.15F,
                                   .rate = 0.0F,
                                   .burst = 26,
                                   .maxParticles = 100,
                                   .shape = EmitterShape::Sphere,
                                   .radius = 0.4F,
                                   .lifetimeMin = 0.35F,
                                   .lifetimeMax = 0.8F,
                                   .speedMin = 1.5F,
                                   .speedMax = 5.0F,
                                   .drag = 3.0F,
                                   .turbulence = 3.0F,
                                   .sizeStart = 1.0F,
                                   .sizeEnd = 2.4F,
                                   .sizeVariation = 0.4F,
                                   .colorStart = {1.0F, 0.5F, 0.12F, 0.8F},
                                   .colorEnd = {0.45F, 0.03F, 0.0F, 0.0F},
                                   .brightness = 2.5F,
                                   .spin = 60.0F,
                                   .cloudiness = 1.0F,
                                   .softness = 0.5F,
                                   .destroyWhenDone = true};
    ParticleEmitter flying = sparks();
    flying.loop = false;
    flying.duration = 0.1F;
    flying.rate = 0.0F;
    flying.burst = 120;
    flying.shape = EmitterShape::Sphere;
    flying.speedMin = 5.0F;
    flying.speedMax = 16.0F;
    flying.lifetimeMax = 1.4F;
    flying.drag = 1.5F;
    ParticleEmitter after = smoke();
    after.loop = false;
    after.duration = 0.3F;
    after.rate = 60.0F;
    after.shape = EmitterShape::Sphere;
    after.radius = 0.7F;
    after.speedMax = 2.5F;
    after.drag = 1.0F;
    after.lifetimeMax = 3.0F;
    after.sizeStart = 1.2F;
    after.sizeEnd = 3.0F;
    const ParticleEmitter flash{.loop = false,
                                .duration = 0.1F,
                                .rate = 0.0F,
                                .burst = 1,
                                .maxParticles = 1,
                                .shape = EmitterShape::Point,
                                .lifetimeMin = 0.12F,
                                .lifetimeMax = 0.12F,
                                .speedMin = 0.0F,
                                .speedMax = 0.0F,
                                .sizeStart = 5.0F,
                                .sizeEnd = 1.0F,
                                .colorStart = {1.0F, 0.85F, 0.6F, 1.0F},
                                .colorEnd = {1.0F, 0.5F, 0.2F, 0.0F},
                                .brightness = 10.0F,
                                .softness = 1.0F};
    return {{.name = "Explosion", .emitter = fireball},
            {.name = "Flash", .emitter = flash},
            {.name = "Sparks", .emitter = flying},
            {.name = "Smoke", .emitter = after}};
}
} // namespace

std::span<const EffectKind> effectKinds()
{
    return c_kinds;
}

std::vector<EffectPart> effectParts(std::string_view kind, bool twoD)
{
    // Emitters open along +Z in 3D, which lies level: what rises is turned to point up. In 2D +Y is up already.
    Math::Transform upwards;
    if (!twoD)
    {
        upwards.rotation = Math::fromEuler({Math::toRadians(-90.0F), 0.0F, 0.0F});
    }
    if (kind == "particles")
    {
        return {{.name = "Particles", .transform = upwards, .emitter = ParticleEmitter{}}};
    }
    if (kind == "explosion")
    {
        return explosion();
    }
    if (kind == "fire")
    {
        const ParticleEmitter flames{.rate = 45.0F,
                                     .maxParticles = 200,
                                     .radius = 0.25F,
                                     .coneAngle = 6.0F,
                                     .lifetimeMin = 0.5F,
                                     .lifetimeMax = 1.1F,
                                     .speedMin = 0.8F,
                                     .speedMax = 1.8F,
                                     .gravity = -0.1F,
                                     .turbulence = 1.5F,
                                     .turbulenceSize = 0.6F,
                                     .sizeStart = 0.7F,
                                     .sizeEnd = 0.3F,
                                     .sizeVariation = 0.4F,
                                     .colorStart = {1.0F, 0.48F, 0.1F, 0.7F},
                                     .colorEnd = {0.9F, 0.06F, 0.0F, 0.0F},
                                     .brightness = 2.5F,
                                     .fadeIn = 0.15F,
                                     .spin = 40.0F,
                                     .cloudiness = 0.8F,
                                     .softness = 0.3F};
        // Under the flames, so it turns with them: the same way up, and starting where they end.
        Math::Transform above;
        above.position = twoD ? Math::Vec3{0.0F, 1.0F, 0.0F} : Math::Vec3{0.0F, 0.0F, 1.0F};
        return {{.name = "Fire", .transform = upwards, .emitter = flames},
                {.name = "Smoke", .transform = above, .emitter = smoke()}};
    }
    if (kind == "smoke")
    {
        return {{.name = "Smoke", .transform = upwards, .emitter = smoke()}};
    }
    if (kind == "sparks")
    {
        return {{.name = "Sparks", .transform = upwards, .emitter = sparks()}};
    }
    if (kind == "engineExhaust")
    {
        // Along the entity's own way: a ship puts it at its engine, turned backwards.
        return {{.name = "Engine exhaust",
                 .emitter = ParticleEmitter{.rate = 250.0F,
                                            .maxParticles = 300,
                                            .radius = 0.12F,
                                            .coneAngle = 3.0F,
                                            .lifetimeMin = 0.15F,
                                            .lifetimeMax = 0.4F,
                                            .speedMin = 6.0F,
                                            .speedMax = 9.0F,
                                            .sizeStart = 0.35F,
                                            .sizeEnd = 0.05F,
                                            .colorStart = {0.35F, 0.65F, 1.0F, 0.5F},
                                            .colorEnd = {0.05F, 0.15F, 1.0F, 0.0F},
                                            .brightness = 5.0F,
                                            .worldSpace = false}}};
    }
    if (kind == "trail")
    {
        return {{.name = "Trail", .trail = Trail{.duration = 0.8F, .brightness = 3.0F}}};
    }
    if (kind == "laserBeam")
    {
        return {{.name = "Laser beam", .beam = Beam{}}};
    }
    if (kind == "lightningArc")
    {
        return {{.name = "Lightning arc",
                 .beam = Beam{.length = 5.0F,
                              .widthStart = 0.08F,
                              .widthEnd = 0.05F,
                              .colorStart = {0.55F, 0.75F, 1.0F, 1.0F},
                              .colorEnd = {0.4F, 0.55F, 1.0F, 1.0F},
                              .brightness = 10.0F,
                              .jitter = 0.35F}}};
    }
    return {};
}
} // namespace Meow2::Editor
