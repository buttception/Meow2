#pragma once

/// @file
/// @brief AudioSystem: loads sounds, plays voices on buses, places them in 3D, and mixes them off the main thread.

#include <Meow2/Audio/AudioTypes.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace Meow2::Audio
{
/// @brief The audio library this build was made with: `"Miniaudio"` or `"None"` (`MEOW2_AUDIO_BACKEND`).
/// @return Its name.
[[nodiscard]] std::string_view audioBackendName() noexcept;

/// @brief Whether this build has sound at all (`MEOW2_AUDIO_BACKEND` isn't `None`).
/// @return False in a build without it: AudioSystem::create() then fails with ErrorCode::Unsupported.
[[nodiscard]] bool audioAvailable() noexcept;

/// @brief The process's sound: loaded sounds, the voices playing them, the buses they mix into, and the listener.
///
/// Mixing runs on the output's own thread (AudioOutput::Device and Silent), never in the frame: the main thread only
/// starts, stops and moves voices, and update() forgets voices that have finished. With AudioOutput::Manual there's
/// no thread, and readFrames() mixes on the caller's thread (tests).
///
/// - **Sounds** are loaded from their file's bytes (WAV, MP3, FLAC, OGG Vorbis), decoded at once or kept encoded and
///   streamed (SoundLoading). A sound can play on many voices at once.
/// - **Voices** play a sound on a bus with their own volume, pitch, loop and fades; a spatial voice has a position,
///   and is panned and attenuated from the listener (inverse distance between minDistance and maxDistance).
/// - **Coordinates** are the engine's (techstack.md §10: left-handed, +Y up, +Z forward), converted for the library.
///
/// It's a composition-root object (techstack.md §18), one per process, created by the app before anything plays.
/// Memory is counted under MemTag::Audio (with memory tracking: Debug, RelWithDebInfo).
/// @par Thread safety
/// Not thread-safe: one thread (the main thread) calls it; the mixing thread is internal.
/// @par Lifetime
/// The Logger must outlive it. Destroying it stops every voice and unloads every sound.
class AudioSystem
{
public:
    /// @brief Starts the audio library and its output.
    /// @param log  Receives the library's warnings and the fallback to Silent. Must outlive the system.
    /// @param desc Where the sound goes, the mixing rate and the bus volumes.
    /// @return The system; ErrorCode::Unsupported in a build without sound; ErrorCode::NotFound when the output
    ///         device can't be opened and `silentIfNoDevice` is off.
    [[nodiscard]] static Result<std::unique_ptr<AudioSystem>> create(Log::Logger& log, const AudioDesc& desc);

    /// @brief Stops every voice, unloads every sound and closes the output.
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;            ///< Not copyable: owns the output.
    AudioSystem& operator=(const AudioSystem&) = delete; ///< Not copyable.

    /// @brief Loads a sound from its file's bytes.
    /// @param name    For messages (its path).
    /// @param bytes   The whole file; kept by the system while the sound is loaded (a stream reads from it).
    /// @param loading Decode now, or stream while playing.
    /// @return Its id; ErrorCode::ParseError when the data isn't a sound the library can read.
    [[nodiscard]] Result<SoundId> loadSound(std::string_view name, std::vector<std::byte> bytes, SoundLoading loading);

    /// @brief Stops the sound's voices and frees it. Nothing for an unknown id.
    /// @param sound The sound.
    void unloadSound(SoundId sound);

    /// @brief What a loaded sound is.
    /// @param sound The sound.
    /// @return Its length and format; ErrorCode::NotFound for an unknown id.
    [[nodiscard]] Result<SoundInfo> soundInfo(SoundId sound) const;

    /// @brief Starts a voice.
    /// @param sound The sound.
    /// @param desc  How it plays.
    /// @return The voice; ErrorCode::NotFound for an unknown sound; ErrorCode::InvalidArgument for a bad desc (Master
    ///         or Count bus, negative volume, pitch ≤ 0, maxDistance ≤ minDistance).
    [[nodiscard]] Result<VoiceId> play(SoundId sound, const PlayDesc& desc);

    /// @brief Stops a voice, at once or after fading out. Nothing for a voice that's finished.
    /// @param voice        The voice.
    /// @param fadeSeconds  How long it fades to silence first (0: at once).
    void stop(VoiceId voice, float fadeSeconds = 0.0F);

    /// @brief Changes a voice's volume, at once or as a fade. Nothing for a voice that's finished.
    /// @param voice       The voice.
    /// @param volume      Linear gain, ≥ 0.
    /// @param fadeSeconds How long it takes to get there (0: at once).
    void setVolume(VoiceId voice, float volume, float fadeSeconds = 0.0F);

    /// @brief Moves a spatial voice. Nothing for a voice that's finished or not spatial.
    /// @param voice    The voice.
    /// @param position Where it is now, in world space.
    void setPosition(VoiceId voice, const Math::Vec3& position);

    /// @brief Whether a voice is still playing (or paused, or fading out).
    /// @param voice The voice.
    /// @return False once it has reached its end (not looping) or was stopped, and for unknown ids.
    [[nodiscard]] bool isPlaying(VoiceId voice) const;

    /// @brief Stops every voice at once (the sounds stay loaded).
    void stopAll();

    /// @brief Pauses or resumes every voice where it is (the editor's Pause). New voices start paused while paused.
    /// @param paused Whether to pause.
    void setPaused(bool paused);

    /// @brief Whether setPaused(true) is in effect.
    /// @return True while paused.
    [[nodiscard]] bool paused() const;

    /// @brief Places the listener: what spatial voices are heard from.
    /// @param position Its position in world space.
    /// @param forward  Where it looks (normalised; +Z by default).
    /// @param up       Its up (normalised; +Y by default).
    void setListener(const Math::Vec3& position, const Math::Vec3& forward, const Math::Vec3& up);

    /// @brief Sets a bus's volume.
    /// @param bus    The bus (not Count).
    /// @param volume Linear gain, clamped to 0..1.
    void setBusVolume(Bus bus, float volume);

    /// @brief A bus's volume.
    /// @param bus The bus.
    /// @return Its linear gain, 0..1 (0 for Count).
    [[nodiscard]] float busVolume(Bus bus) const;

    /// @brief Fades a bus to a level, a multiplier on top of its volume (so a game's sound settings and a fade in
    ///        gameplay don't overwrite each other). Applied by update().
    /// @param bus         The bus (not Count).
    /// @param level       Where it goes, clamped to 0..1 (1: as its volume says).
    /// @param fadeSeconds How long it takes (0: at the next update()).
    void fadeBus(Bus bus, float level, float fadeSeconds = 0.0F);

    /// @brief How loud a bus is now beyond its volume: its fade times its ducking.
    /// @param bus The bus.
    /// @return 0..1 (1: neither faded nor ducked); 0 for Count.
    [[nodiscard]] float busLevel(Bus bus) const;

    /// @brief Whether a bus is being ducked now (its trigger bus has a voice playing).
    /// @param bus The bus.
    /// @return True while ducked or on its way down.
    [[nodiscard]] bool busDucked(Bus bus) const;

    /// @brief Sets a bus's ducking and effects. Effects take effect at once; ducking at the next update().
    /// @param bus The bus (not Count).
    /// @param mix What to do; out-of-range values are clamped (BusMix's ranges). A bus can't duck under itself.
    /// @note Reverb needs a mono or stereo output; with more channels it's left out (with a warning).
    void setBusMix(Bus bus, const BusMix& mix);

    /// @brief A bus's ducking and effects, as set (after clamping).
    /// @param bus The bus.
    /// @return Its mix; the default for Count.
    [[nodiscard]] BusMix busMix(Bus bus) const;

    /// @brief How far to the side a planar (2D) voice is fully panned (PlayDesc::planar).
    /// @param metres Distance along X from the listener, > 0 (default 10).
    void setPlanarWidth(float metres);

    /// @brief The planar pan width (setPlanarWidth()).
    /// @return Metres.
    [[nodiscard]] float planarWidth() const;

    /// @brief The voices not finished yet, for debug views and tests, in the order they started.
    /// @return A snapshot.
    [[nodiscard]] std::vector<VoiceInfo> voices() const;

    /// @brief Forgets voices that have finished, moves bus fades and ducking along, and places planar voices. Call
    ///        once a frame on the main thread. Fades and ducking follow the mixer's clock, so they keep time in
    ///        AudioOutput::Manual too (as frames are read).
    void update();

    /// @brief Mixes the next frames into a buffer (AudioOutput::Manual only).
    /// @param interleaved Where to write: `frames × channels` floats, interleaved by channel.
    /// @return How many frames were written (0 unless the output is Manual).
    std::size_t readFrames(std::span<float> interleaved);

    /// @brief Counters: sounds, voices, the output in use.
    /// @return A snapshot.
    [[nodiscard]] AudioStats stats() const;

    /// @brief The backend's state.
    struct Impl;

    /// @brief Use create(); Impl is the backend's, so nothing else can make one.
    /// @param impl The backend's state.
    explicit AudioSystem(std::unique_ptr<Impl> impl);

private:
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Audio
