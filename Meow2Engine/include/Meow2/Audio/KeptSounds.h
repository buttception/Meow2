/// @file
/// @brief KeptSounds: music and other sounds that play on when the scene changes.

#pragma once

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <optional>
#include <vector>

namespace Meow2::Audio
{
struct SoundChoice;

/// @brief Puts every bus back: no ducking, no effects, no fade (their volumes are settings, and stay).
/// @param audio The audio system.
void resetBuses(AudioSystem& audio);

/// @brief The sounds that belong to the game rather than to a scene, such as its music: at most one per bus.
///
/// Every other voice is an AudioScene's and stops with its scene. These are remembered here, in an object that lives
/// from the game's first scene to its end (Game::GameRun has it), and each scene's AudioScene plays through it. The
/// mixing thread never waits for the main thread, so a kept sound is heard without a gap while a scene loads.
///
/// - **One per bus:** starting another one fades the one before it out.
/// - **The same sound goes on:** goOn() finds it by its asset, so scenes with the same music don't start it again.
/// - A sound that is fading out isn't the bus's any more, but still has to stay loaded: sounds() has both.
/// @par Thread safety
/// Not thread-safe: the main thread.
/// @par Lifetime
/// The AudioSystem must outlive it. Destroying it stops its sounds, and resets the buses a scene left to it.
class KeptSounds
{
public:
    /// @brief Seconds a fade between two kept sounds takes when nothing else is said.
    static constexpr float c_fadeSeconds = 1.0F;

    /// @brief Nothing playing yet.
    /// @param audio Where the sounds play. Must outlive this.
    explicit KeptSounds(AudioSystem& audio);

    /// @brief Stops every kept sound at once.
    ~KeptSounds();

    KeptSounds(const KeptSounds&) = delete;            ///< Not copyable: owns its voices.
    KeptSounds& operator=(const KeptSounds&) = delete; ///< Not copyable.

    /// @brief Lets a bus's sound go on when it's the one asked for.
    /// @param bus         The bus.
    /// @param asset       The sound or sound group it should be.
    /// @param volume      The volume it should have (before a group's variation).
    /// @param fadeSeconds How long a change to that volume takes.
    /// @return Its voice; nothing when the bus has another sound or none, so it has to be started.
    [[nodiscard]] std::optional<VoiceId> goOn(Bus bus, AssetId asset, float volume, float fadeSeconds);

    /// @brief Starts a sound as its bus's, and fades out the one before it.
    /// @param asset  What was asked for: the sound or the sound group.
    /// @param choice The loaded sound, with its variation.
    /// @param desc   How it plays; never spatial, and `fadeInSeconds` isn't used.
    /// @param fade   Seconds to fade out the one before it and to fade in. Unset: c_fadeSeconds, and no fade in from
    ///               silence, so that a track's first notes are heard.
    /// @return The voice; AudioSystem::play()'s errors, and then the sound before it goes on.
    Result<VoiceId> start(AssetId asset, const SoundChoice& choice, const PlayDesc& desc, std::optional<float> fade);

    /// @brief Fades out a bus's sound. Nothing without one.
    /// @param bus         The bus.
    /// @param fadeSeconds How long it takes (0: at once).
    void stop(Bus bus, float fadeSeconds);

    /// @brief What is playing on a bus.
    /// @param bus The bus.
    /// @return The sound or sound group asset; an invalid ID when nothing is, or it's fading out.
    [[nodiscard]] AssetId current(Bus bus) const;

    /// @brief Whether a voice is a kept one (also while it fades out).
    /// @param voice The voice.
    /// @return True when a scene mustn't stop it.
    [[nodiscard]] bool owns(VoiceId voice) const;

    /// @brief Remembers a kept voice's volume after it was changed. Nothing for other voices.
    /// @param voice  The voice.
    /// @param volume Linear gain.
    void noteVolume(VoiceId voice, float volume);

    /// @brief The loaded sounds still being played, which must stay loaded.
    /// @return Their ids.
    [[nodiscard]] std::vector<SoundId> sounds() const;

    /// @brief Whether any kept sound is heard.
    /// @return True while one plays or fades out.
    [[nodiscard]] bool playing() const;

    /// @brief A scene ended and left its buses' mix and fades in place, so that what plays on doesn't change.
    void leaveBuses() noexcept
    {
        m_busesLeft = true;
    }

    /// @brief The next scene takes the buses over.
    /// @return Whether leaveBuses() had been called since the last time.
    [[nodiscard]] bool takeBuses() noexcept
    {
        const bool left = m_busesLeft;
        m_busesLeft = false;
        return left;
    }

private:
    /// @brief A kept voice.
    struct Entry
    {
        VoiceId voice{};     ///< It; 0: none.
        SoundId sound{};     ///< What it reads from.
        AssetId asset{};     ///< What was asked for.
        float volume = 1.0F; ///< Its volume, or where its fade goes.
        float gain = 1.0F;   ///< Its variation: `volume` is this times the volume asked for.
    };

    /// @brief Whether a voice plays and isn't fading out to its end (scripts can stop any voice, not only through us).
    [[nodiscard]] bool goesOn(const Entry& entry) const;

    AudioSystem& m_audio;                   ///< Where they play.
    std::array<Entry, c_busCount> m_kept{}; ///< By Bus.
    std::vector<Entry> m_fading;            ///< Replaced ones on their way out.
    bool m_busesLeft = false;               ///< leaveBuses().
};
} // namespace Meow2::Audio
