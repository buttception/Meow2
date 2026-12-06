#pragma once

/// @file
/// @brief Plain data of the audio system: buses, outputs, sound and voice ids, and what a voice plays with.

#include <Meow2/Math/Types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace Meow2::Audio
{
/// @brief A mixing group every voice plays through, with a volume of its own (techstack.md §3, M11).
///
/// Music, Effects and Ui mix into Master, which is the output. Their volumes are what a game's sound settings change.
enum class Bus : std::uint8_t
{
    Master,  ///< Everything; its volume scales the whole output.
    Music,   ///< Background music.
    Effects, ///< Sound effects, 3D sources (the default).
    Ui,      ///< Menu and interface sounds.
    Count    ///< Number of buses; not a bus.
};

/// @brief Number of buses (Bus::Count), for arrays indexed by bus.
inline constexpr std::size_t c_busCount = static_cast<std::size_t>(Bus::Count);

/// @brief A bus's name in files, settings and scripts: `"master"`, `"music"`, `"effects"`, `"ui"`.
/// @param bus Any bus.
/// @return Its name; `"unknown"` for Bus::Count.
[[nodiscard]] std::string_view busName(Bus bus) noexcept;

/// @brief The bus of a name (busName()), any case.
/// @param name The name.
/// @return The bus, or nothing for an unknown name.
[[nodiscard]] std::optional<Bus> busFromName(std::string_view name) noexcept;

/// @brief Where the mixed sound goes.
enum class AudioOutput : std::uint8_t
{
    Device, ///< The system's default playback device, mixed on its own thread.
    Silent, ///< No sound card: a thread mixes in real time and throws the result away (headless runs, CI).
    Manual  ///< No thread at all: nothing plays until the caller pulls frames with AudioSystem::readFrames() (tests).
};

/// @brief How a sound's data is kept once loaded.
enum class SoundLoading : std::uint8_t
{
    Decode, ///< Decoded once into samples when loaded: cheap to play, many at once (short effects).
    Stream  ///< Kept encoded and decoded while it plays, a little at a time: small in memory (music, long ambience).
};

/// @brief A loaded sound (AudioSystem::loadSound()). Plain data.
///
/// Ids aren't reused, so an id of a sound that was unloaded stays invalid for good.
struct SoundId
{
    std::uint64_t value = 0; ///< 0: no sound.

    /// @brief Ids are equal when they name the same sound.
    friend bool operator==(const SoundId&, const SoundId&) = default;
};

/// @brief One playing instance of a sound (AudioSystem::play()). Plain data.
///
/// Ids aren't reused: once the voice has finished (or was stopped) its id names nothing, and calls with it do nothing.
struct VoiceId
{
    std::uint64_t value = 0; ///< 0: no voice.

    /// @brief Ids are equal when they name the same voice.
    friend bool operator==(const VoiceId&, const VoiceId&) = default;
};

/// @brief How a voice plays. Plain data.
struct PlayDesc
{
    Bus bus = Bus::Effects;     ///< The bus it mixes into (not Master or Count).
    float volume = 1.0F;        ///< Linear gain, ≥ 0 (1: as recorded).
    float pitch = 1.0F;         ///< Playback speed, > 0 (2: an octave up and twice as fast).
    bool loop = false;          ///< Starts again at the end, until stopped.
    bool spatial = false;       ///< Placed in the world: panned and attenuated from the listener.
    Math::Vec3 position{};      ///< Where it is, in world space (metres), when spatial.
    float minDistance = 1.0F;   ///< Metres: full volume closer than this (spatial).
    float maxDistance = 50.0F;  ///< Metres: no quieter further than this (spatial), > minDistance.
    float rolloff = 1.0F;       ///< How fast it gets quieter between the two (inverse distance), ≥ 0.
    float fadeInSeconds = 0.0F; ///< Starts silent and reaches its volume after this long.
};

/// @brief What the audio system was made with. Plain data.
struct AudioDesc
{
    AudioOutput output = AudioOutput::Device; ///< Where the sound goes.
    bool silentIfNoDevice = true;             ///< Device: fall back to Silent (with a warning) when there's none.
    std::uint32_t sampleRate = 48000;         ///< Mixing rate in Hz (Device uses the device's when it differs).
    std::uint32_t channels = 2;               ///< Output channels (2: stereo).
    std::array<float, c_busCount> busVolumes{1.0F, 1.0F, 1.0F, 1.0F}; ///< Starting volumes, by Bus.
};

/// @brief What a loaded sound is. Plain data.
struct SoundInfo
{
    double seconds = 0.0;                        ///< Its length (0 when the format doesn't say, e.g. some MP3 streams).
    std::uint32_t channels = 0;                  ///< Its channels (1 mono, 2 stereo).
    std::uint32_t sampleRate = 0;                ///< Its rate in Hz.
    SoundLoading loading = SoundLoading::Decode; ///< How it's kept.
};

/// @brief Counters of the audio system, for stats and tests. Plain data.
struct AudioStats
{
    std::size_t sounds = 0;                   ///< Loaded sounds.
    std::size_t voices = 0;                   ///< Voices not finished yet (playing or paused).
    AudioOutput output = AudioOutput::Device; ///< Where the sound goes now (Silent after a fallback).
    std::uint32_t sampleRate = 0;             ///< The mixing rate in Hz.
    std::uint32_t channels = 0;               ///< The output channels.
};
} // namespace Meow2::Audio
