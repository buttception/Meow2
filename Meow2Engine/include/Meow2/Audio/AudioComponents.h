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
    Ui,      ///< Interface sounds.
    Voice    ///< Dialogue (other buses can duck under it).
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
    AssetId sound{}; ///< The sound asset (`.wav`, `.mp3`, `.flac`, `.ogg`) or sound group (`.m2soundgroup`); none plays
                     ///< nothing.
    SourceBus bus = SourceBus::Effects; ///< The bus it mixes into.
    float volume = 1.0F;                ///< Linear gain, ≥ 0 (1: as recorded).
    float pitch = 1.0F;                 ///< Playback speed, > 0.
    bool loop = false;                  ///< Starts again at the end, until stopped.
    bool playOnStart = true;            ///< Starts when the game starts (Play), else only when a script plays it.
    bool spatial = true;                ///< Placed at its entity, heard from the listener.
    float minDistance = 1.0F;           ///< Metres: full volume closer than this (spatial).
    float maxDistance = 50.0F;          ///< Metres: no quieter further than this (spatial).
    float rolloff = 1.0F;               ///< How fast it gets quieter between the two, ≥ 0.
    float volumeVariation = 0.0F;       ///< 0..1: each play's volume is scaled by 1 ± up to this (a sound group's too).
    float pitchVariation = 0.0F;        ///< 0..1: each play's pitch is scaled by 1 ± up to this (a sound group's too).
    bool keepPlaying = false; ///< Plays on when the scene changes (KeptSounds): one such sound per bus, never spatial.
};

/// @brief Where the game is heard from: its entity's WorldTransform (looking along +Z, +Y up). Plain data.
///
/// Usually on the camera. With none (or none active), the main camera listens; with no camera, the world origin.
struct AudioListener
{
    bool active = true;       ///< The first active listener (in EntityId order) is the one used.
    float panWidth2D = 10.0F; ///< 2D scenes: metres to the side at which a sound is fully left or right.
};

/// @brief A scene's mix: each bus's ducking and effects (BusMix), by Bus. A scene setting kept in the registry's
///        context, saved as `[settings.MasterBus]`, `[settings.MusicBus]`, `[settings.EffectsBus]`, `[settings.UiBus]`
///        and `[settings.VoiceBus]`; AudioScene applies it while the game runs. Plain data.
struct AudioMix
{
    std::array<BusMix, c_busCount> buses{}; ///< By Bus (Master included).
    /// @brief Mixes are equal when every bus's is.
    friend bool operator==(const AudioMix&, const AudioMix&) = default;
};

/// @brief The scene's mix.
/// @param scene The scene.
/// @return Its own, or the default one (nothing ducked, no effects) when it has none.
[[nodiscard]] AudioMix audioMix(const Scene::Scene& scene);

/// @brief Sets the scene's mix (it then has its own, and files keep it).
/// @param scene The scene.
/// @param mix   The mix.
void setAudioMix(Scene::Scene& scene, const AudioMix& mix);

/// @brief The setting's name of a bus in scene files: `"MasterBus"`, `"MusicBus"`, `"EffectsBus"`, `"UiBus"`,
///        `"VoiceBus"`.
/// @param bus The bus.
/// @return Its setting's name; empty for Count.
[[nodiscard]] std::string_view busSettingName(Bus bus) noexcept;

/// @brief Registers AudioSource and AudioListener with a component registry, for scene files, the inspector and MCP,
///        and the buses' mix as the scene settings MasterBus, MusicBus, EffectsBus, UiBus and VoiceBus.
/// @param registry The registry.
void registerAudioComponents(Scene::ComponentRegistry& registry);
} // namespace Meow2::Audio

/// @brief Names of Audio::SourceBus's values (busName()).
template <>
struct Meow2::Scene::EnumNames<Meow2::Audio::SourceBus>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 4> c_names{"effects", "music", "ui", "voice"};
};

/// @brief Names of Audio::DuckBy's values.
template <>
struct Meow2::Scene::EnumNames<Meow2::Audio::DuckBy>
{
    /// @brief By value.
    static constexpr std::array<std::string_view, 5> c_names{"none", "music", "effects", "ui", "voice"};
};
