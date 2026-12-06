#pragma once

/// @file
/// @brief The audio components: AudioSource (a sound an entity plays) and AudioListener (where the game is heard).

#include <Meow2/Audio/AudioTypes.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Scene/ComponentRegistry.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace Meow2::Audio
{
/// @brief The bus an AudioSource plays on (Bus without Master, which only mixes the others).
enum class SourceBus : std::uint8_t
{
    Effects, ///< Sound effects (the default).
    Music,   ///< Background music.
    Ui       ///< Interface sounds.
};

/// @brief The Bus of a SourceBus.
/// @param bus The source's bus.
/// @return The audio system's bus.
[[nodiscard]] Bus toBus(SourceBus bus) noexcept;

/// @brief A sound an entity plays while the game runs (AudioScene). Plain data.
///
/// A spatial source is heard from where its entity is (its WorldTransform), followed while it moves, panned and
/// attenuated from the listener; a source that isn't spatial (music, interface) is heard the same everywhere.
struct AudioSource
{
    AssetId sound{}; ///< The sound asset (a `.wav`, `.mp3`, `.flac` or `.ogg` file); none plays nothing.
    SourceBus bus = SourceBus::Effects; ///< The bus it mixes into.
    float volume = 1.0F;                ///< Linear gain, ≥ 0 (1: as recorded).
    float pitch = 1.0F;                 ///< Playback speed, > 0.
    bool loop = false;                  ///< Starts again at the end, until stopped.
    bool playOnStart = true;            ///< Starts when the game starts (Play), else only when a script plays it.
    bool spatial = true;                ///< Placed at its entity, heard from the listener.
    float minDistance = 1.0F;           ///< Metres: full volume closer than this (spatial).
    float maxDistance = 50.0F;          ///< Metres: no quieter further than this (spatial).
    float rolloff = 1.0F;               ///< How fast it gets quieter between the two, ≥ 0.
};

/// @brief Where the game is heard from: its entity's WorldTransform (looking along +Z, +Y up). Plain data.
///
/// Usually on the camera. With none (or none active), the main camera listens; with no camera, the world origin.
struct AudioListener
{
    bool active = true; ///< The first active listener (in EntityId order) is the one used.
};

/// @brief Registers AudioSource and AudioListener with a component registry, for scene files, the inspector and MCP.
/// @param registry The registry.
void registerAudioComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Audio

/// @brief Names of Audio::SourceBus's values (busName()).
template <>
struct Meow2::Scene::EnumNames<Meow2::Audio::SourceBus>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 3> c_names{"effects", "music", "ui"};
};
