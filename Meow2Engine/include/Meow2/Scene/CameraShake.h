#pragma once

/// @file
/// @brief CameraShake: explosions and hits that shake what the game's camera shows.
///
/// @code
/// Meow2::Scene::CameraShake shake;
/// shake.add({.strength = 0.8F, .seconds = 0.6F, .position = explosion, .radius = 60.0F});
/// shake.advance(frameSeconds);                                  // once a frame
/// const Math::Transform seen = shake.apply(camera, lens); // what to draw from; the entity stays where it is
/// @endcode
/// @see docs/wiki/GameFeel.md

#include <Meow2/Math/Camera.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Meow2::Scene
{
/// @brief One shake. Plain data.
struct ShakeDesc
{
    float strength = 0.5F; ///< 0..1: 0.3 a hit, 1 an explosion next to the camera. The movement grows with its square.
    float seconds = 0.5F;  ///< How long it takes to die down.
    float frequency = 15.0F;                       ///< Changes of direction per second: 5 is a sway, 25 a rattle.
    std::optional<Math::WorldPosition> position{}; ///< Where it comes from; without it, it's as strong everywhere.
    float radius = 50.0F;                          ///< With a position: the distance in metres it no longer reaches.
};

/// @brief The shakes under way, and the camera moved by them.
///
/// Every shake fades out and gets weaker with the camera's distance; together they never exceed strength 1. The square
/// of that is how far the camera moves, so small ones stay subtle and big ones hit. A perspective camera only turns
/// (moving it could push it through a wall); an orthographic one, for which turning would show the edge of a flat
/// world, slides and tilts a little. The movement is smooth noise, not random jumps, and the same every time the same
/// shakes are added.
/// @par Thread safety
/// Not thread-safe; owned by the game's world on the main thread.
class CameraShake
{
public:
    /// @brief The most a perspective camera turns, at strength 1, about X and Y, in radians.
    static constexpr float c_maxTurn = Math::toRadians(2.5F);
    /// @brief The most a perspective camera rolls, in radians.
    static constexpr float c_maxRoll = Math::toRadians(3.5F);
    /// @brief The most an orthographic camera slides, as a share of the height it shows.
    static constexpr float c_maxSlide = 0.05F;
    /// @brief The most an orthographic camera rolls, in radians.
    static constexpr float c_maxFlatRoll = Math::toRadians(2.0F);
    /// @brief The most shakes at once; one more replaces the weakest.
    static constexpr std::size_t c_maxShakes = 32;

    /// @brief Starts a shake; one without strength, time or (with a position) radius does nothing.
    /// @param shake It; strength is clamped to 1.
    void add(const ShakeDesc& shake);

    /// @brief Lets time pass; shakes that are over go.
    /// @param seconds Since the last call: real time, so a freeze frame still shakes.
    void advance(float seconds);

    /// @brief Ends every shake at once.
    void clear();

    /// @brief How many are under way.
    /// @return The count.
    [[nodiscard]] std::size_t count() const
    {
        return m_shakes.size();
    }

    /// @brief How strongly a camera is shaken now.
    /// @param camera Where it is.
    /// @param lens   Its projection; for an orthographic one distance along its view doesn't count.
    /// @return 0..1.
    [[nodiscard]] float strengthAt(const Math::Transform& camera, const Math::CameraLens& lens) const;

    /// @brief The camera as shaken now.
    /// @param camera Where it really is.
    /// @param lens   Its projection.
    /// @return Where to draw from; `camera` itself when nothing shakes it.
    [[nodiscard]] Math::Transform apply(const Math::Transform& camera, const Math::CameraLens& lens) const;

private:
    /// @brief A shake under way. Plain data.
    struct Running
    {
        ShakeDesc desc{};       ///< As added.
        float age = 0.0F;       ///< Seconds since.
        std::uint32_t seed = 0; ///< Makes two at once move differently.
    };

    /// @brief A shake's strength for a camera now, 0..1.
    [[nodiscard]] static float strengthOf(const Running& shake, const Math::Transform& camera,
                                          const Math::CameraLens& lens);

    std::vector<Running> m_shakes; ///< Under way.
    std::uint32_t m_nextSeed = 0;  ///< Of the next one.
};
} // namespace Meow2::Scene
