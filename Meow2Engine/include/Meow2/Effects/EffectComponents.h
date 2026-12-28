/// @file
/// @brief The components that make effects: ParticleEmitter, Trail and Beam.
/// @see docs/wiki/Effects.md

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Math/Color.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Scene/ComponentRegistry.h>
#include <Meow2/Scene/Scene.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace Meow2::Effects
{
/// @brief How an effect's colours go onto the picture.
enum class EffectBlend : std::uint8_t
{
    Additive, ///< Added to what's behind: fire, sparks, lasers. Never darkens, and needs no sorting.
    Alpha,    ///< Laid over what's behind: smoke, dust.
};

/// @brief Where an emitter's particles start and which way they go. In a 2D scene +Y takes the place of +Z.
enum class EmitterShape : std::uint8_t
{
    Point,  ///< From the entity, in every direction.
    Sphere, ///< From inside a sphere, outwards.
    Box,    ///< From inside a box, along the entity's +Z.
    Cone,   ///< From a disc, along the entity's +Z, spreading by `coneAngle`.
};

/// @brief Makes particles: small camera-facing pictures that move, change and die. Simulated and drawn on the GPU.
///        A component: plain data.
///
/// The entity's scale scales its shape, speeds and sizes. Numbers that make no sense (negative, not finite) count as
/// the nearest that do.
struct ParticleEmitter
{
    bool playing = true;       ///< Whether it makes particles. Turning it on starts it from the beginning; off, those
                               ///< it made live on.
    bool loop = true;          ///< Start again after `duration`; off: it's over then.
    float duration = 1.0F;     ///< How long one cycle makes particles, seconds; at least 0.01.
    float rate = 50.0F;        ///< Particles per second.
    float ratePerMetre = 0.0F; ///< Particles per metre the entity moves, so a fast missile's smoke has no gaps.
    std::int32_t burst = 0;    ///< Particles made at once at the start of each cycle (an explosion).
    std::int32_t maxParticles = 1000;        ///< The most alive at once, 1 to 100 000; the oldest make room.
    EmitterShape shape = EmitterShape::Cone; ///< Where they start.
    float radius = 0.1F;                     ///< Sphere, Cone: the size of where they start, metres.
    float coneAngle = 15.0F;                 ///< Cone: how far they spread from its middle, degrees, 0 to 90.
    Math::Vec3 boxSize{1.0F, 1.0F, 1.0F};    ///< Box: its whole width, height and depth, metres.
    float lifetimeMin = 0.5F;                ///< The shortest life, seconds; at least 0.01.
    float lifetimeMax = 1.0F;                ///< The longest life, seconds, at most 60.
    float speedMin = 1.0F;                   ///< The slowest start, m/s.
    float speedMax = 2.0F;                   ///< The fastest start, m/s.
    float inheritVelocity = 0.0F;            ///< How much of the entity's own movement they start with: 0 none, 1 all.
    float gravity = 0.0F;        ///< How strongly they fall: 1 as things do (9.81 m/s²); below 0 they rise (smoke).
    float drag = 0.0F;           ///< How quickly the air slows them: the share of speed lost per second, roughly.
    float turbulence = 0.0F;     ///< How strongly swirls push them, m/s².
    float turbulenceSize = 1.0F; ///< The size of the swirls, metres.
    float sizeStart = 0.1F;      ///< Their width when born, metres.
    float sizeEnd = 0.0F;        ///< Their width when they die.
    float sizeVariation = 0.0F;  ///< How different their sizes are: 0.5 is up to half larger or smaller; 0 to 1.
    Math::Color colorStart{1.0F, 0.6F, 0.2F, 1.0F}; ///< Linear colour when born; `a` is the opacity.
    Math::Color colorEnd{1.0F, 0.1F, 0.0F, 0.0F};   ///< And when they die.
    float brightness = 1.0F;                        ///< Multiplies the colours; above 1 they glow in the bloom.
    float fadeIn = 0.0F;      ///< The share of a life spent fading in, 0 to 1, so smoke doesn't pop up.
    float spin = 0.0F;        ///< The fastest they turn, degrees per second; each its own speed, either way.
    float stretch = 0.0F;     ///< Drawn as streaks along their movement, as long as this many seconds of it.
    bool worldSpace = true;   ///< They stay where they were made when the entity moves on; off: they move with it.
    AssetId texture{};        ///< Their picture; none: a soft round dot.
    float cloudiness = 0.0F;  ///< Without a picture: how far the soft dot breaks up into wisps, 0..1 (fire, smoke).
    std::int32_t columns = 1; ///< The picture is a sheet of frames this wide, played once over a life.
    std::int32_t rows = 1;    ///< And this high.
    EffectBlend blend = EffectBlend::Additive; ///< Added, or laid over.
    float softness = 0.2F;        ///< Fades over this many metres where they go into something; 0: a sharp cut.
    bool destroyWhenDone = false; ///< While playing: the entity and those under it go once every effect there is over.
};

/// @brief Draws a ribbon where the entity has been: behind a ship, a missile, a blade. A component: plain data.
struct Trail
{
    bool emitting = true;    ///< Whether it grows; turned off, what's there fades. Turning it on starts a new one.
    float duration = 0.5F;   ///< How long each part of it stays, seconds, 0.01 to 60.
    float widthStart = 0.2F; ///< Its width at the entity, metres.
    float widthEnd = 0.0F;   ///< And at its far end.
    Math::Color colorStart{0.3F, 0.7F, 1.0F, 1.0F}; ///< Linear colour at the entity; `a` is the opacity.
    Math::Color colorEnd{0.1F, 0.2F, 1.0F, 0.0F};   ///< And at its far end.
    float brightness = 1.0F;                        ///< Multiplies the colours; above 1 it glows in the bloom.
    float minDistance = 0.1F;   ///< How far the entity moves before a point is added, metres: smaller is smoother.
    AssetId texture{};          ///< Drawn along it, its X from the entity to the far end; none: a soft-edged band.
    float textureLength = 0.0F; ///< Metres one repeat of the texture covers; 0: once over the whole trail.
    EffectBlend blend = EffectBlend::Additive; ///< Added, or laid over.
    float softness = 0.2F; ///< Fades over this many metres where it goes into something; 0: a sharp cut.
};

/// @brief Draws a line of light from the entity to a target, or straight ahead (+Z; +Y in a 2D scene): lasers, arcs.
///        A component: plain data. It only draws: a script finds what it hits and sets `length`.
struct Beam
{
    bool on = true;                   ///< Whether it's drawn.
    entt::entity target = entt::null; ///< What it reaches to; null: `length` metres ahead.
    float length = 10.0F;             ///< Without a target: how far, metres (the entity's scale applies).
    float widthStart = 0.1F;          ///< Its width at the entity, metres.
    float widthEnd = 0.1F;            ///< And at its far end.
    Math::Color colorStart{1.0F, 0.1F, 0.05F, 1.0F}; ///< Linear colour at the entity; `a` is the opacity.
    Math::Color colorEnd{1.0F, 0.1F, 0.05F, 1.0F};   ///< And at its far end.
    float brightness = 4.0F;                         ///< Multiplies the colours; above 1 it glows in the bloom.
    float jitter = 0.0F;        ///< How far it strays from the straight line, metres: an electric arc.
    float jitterRate = 20.0F;   ///< How often it takes another path, times per second; 0: it keeps one.
    AssetId texture{};          ///< Drawn along it; none: a soft-edged band.
    float textureLength = 0.0F; ///< Metres one repeat of the texture covers; 0: once over the whole beam.
    float scroll = 0.0F;        ///< How fast the texture runs along it, repeats per second.
    EffectBlend blend = EffectBlend::Additive; ///< Added, or laid over.
    float softness = 0.0F; ///< Fades over this many metres where it goes into something; 0: a sharp cut.
};

/// @brief Registers ParticleEmitter, Trail and Beam for scene files, the Inspector, scripts and MCP.
/// @param registry Where.
void registerEffectComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Effects

namespace Meow2::Scene
{
/// @brief Names of Effects::EffectBlend's values.
template <>
struct EnumNames<Effects::EffectBlend>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 2> c_names{"additive", "alpha"};
};

/// @brief Names of Effects::EmitterShape's values.
template <>
struct EnumNames<Effects::EmitterShape>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 4> c_names{"point", "sphere", "box", "cone"};
};
} // namespace Meow2::Scene
