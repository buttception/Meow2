#pragma once

/// @file
/// @brief AudioScene: plays a scene's AudioSources while the game runs, and hears them from its listener.

#include <Meow2/Audio/AudioComponents.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Math/Random.h>
#include <Meow2/Scene/Scene.h>

#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Audio
{
/// @brief What an AudioScene works on. Plain data (references); everything must outlive it.
struct AudioSceneDeps
{
    Scene::Scene& scene;    ///< The entities, with their audio components and world transforms.
    AudioSystem& audio;     ///< Where voices play.
    SoundBank& sounds;      ///< The sound assets.
    Log::Logger& log;       ///< Receives sources that couldn't play.
    std::uint64_t seed = 0; ///< Seeds the random variations and group picks; 0: a different seed each run.
};

/// @brief Plays a scene's AudioSources while the game runs: the audio twin of Physics::PhysicsScene.
///
/// - **start()** plays every AudioSource with `playOnStart`, in EntityId order.
/// - **An entity has one voice:** play() on an entity that is playing starts it again from the beginning.
/// - **update()** (each frame, after the transforms) places the listener (the first active AudioListener, else the
///   main camera, else the world origin), moves spatial voices to their entities, and forgets voices that ended or
///   whose entity is gone (stopping those).
/// - **One-shots** (playSound()) aren't tied to an entity's AudioSource: a script plays a sound once, here or there.
/// - **Variation:** each play of a source (or one-shot) picks from a sound group and scales its volume and pitch by
///   the source's and the group's variations, from its own seeded Math::Random.
/// - **Mix:** the scene's AudioMix (its bus settings) is applied to the audio system at start() and whenever it
///   changes; destroying the scene puts the buses back to no ducking, no effects and no fade.
/// - **2D scenes:** spatial voices are planar (PlayDesc::planar), panned with the listener's `panWidth2D`.
/// - The editor makes one on Play and destroys it on Stop; destroying it stops every voice it started.
/// @par Thread safety
/// Not thread-safe: the main thread.
/// @par Lifetime
/// Everything in AudioSceneDeps must outlive it.
class AudioScene
{
public:
    /// @brief A scene with nothing playing yet.
    /// @param deps What it works on.
    explicit AudioScene(const AudioSceneDeps& deps);

    /// @brief Stops every voice it started.
    ~AudioScene();

    AudioScene(const AudioScene&) = delete;            ///< Not copyable: owns its voices.
    AudioScene& operator=(const AudioScene&) = delete; ///< Not copyable.

    /// @brief Plays every AudioSource with `playOnStart` (once, when the game starts).
    void start();

    /// @brief Plays the sources with `playOnStart` among entities made while the game runs.
    /// @param entities The new entities, with their world transforms in place.
    void startNew(std::span<const entt::entity> entities);

    /// @brief Places the listener, follows spatial voices, forgets finished ones. Once a frame.
    void update();

    /// @brief Plays an entity's AudioSource (again from the start, if it was playing).
    /// @param entity The entity.
    /// @param fadeInSeconds How long it takes to reach its volume (0: at once).
    /// @return The voice; ErrorCode::NotFound when the entity has no AudioSource or no sound; the bank's error for a
    ///         sound that can't be loaded.
    Result<VoiceId> play(entt::entity entity, float fadeInSeconds = 0.0F);

    /// @brief Stops an entity's voice, at once or after fading out. Nothing when it isn't playing.
    /// @param entity      The entity.
    /// @param fadeSeconds How long it fades first (0: at once).
    void stop(entt::entity entity, float fadeSeconds = 0.0F);

    /// @brief Whether an entity's AudioSource is playing.
    /// @param entity The entity.
    /// @return True while its voice plays (or fades out).
    [[nodiscard]] bool isPlaying(entt::entity entity) const;

    /// @brief Changes the volume of an entity's voice (its AudioSource's volume stays as saved).
    /// @param entity      The entity.
    /// @param volume      Linear gain, ≥ 0.
    /// @param fadeSeconds How long it takes (0: at once).
    void setVolume(entt::entity entity, float volume, float fadeSeconds = 0.0F);

    /// @brief Plays a sound asset once, not tied to an AudioSource.
    /// @param sound A sound or sound group asset.
    /// @param desc  How it plays (spatial at `desc.position`, or not; planar in a 2D scene).
    /// @return The voice; the bank's error for a sound that can't be loaded; the audio system's for a bad desc.
    /// @param volumeVariation 0..1: the volume is scaled by 1 ± up to this (on top of a group's own).
    /// @param pitchVariation  0..1: the pitch is scaled by 1 ± up to this (on top of a group's own).
    Result<VoiceId> playSound(AssetId sound, const PlayDesc& desc, float volumeVariation = 0.0F,
                              float pitchVariation = 0.0F);

    /// @brief Stops every voice it started.
    void stopAll();

    /// @brief Where the listener is now (as of the last update()).
    /// @return Its world position.
    [[nodiscard]] Math::Vec3 listenerPosition() const noexcept
    {
        return m_listener;
    }

private:
    /// @brief The entity that listens: the first active AudioListener, else the main camera.
    std::optional<entt::entity> findListener() const;

    /// @brief Gives the audio system the scene's mix when it differs from the one last given.
    void applyMix();

    AudioSceneDeps m_deps;                              ///< What it works on.
    std::unordered_map<entt::entity, VoiceId> m_voices; ///< Each source entity's voice.
    std::vector<VoiceId> m_oneShots;                    ///< playSound()'s voices, until they end.
    Math::Vec3 m_listener{};                            ///< listenerPosition().
    Math::Random m_random;                              ///< Variations and group picks.
    std::optional<AudioMix> m_appliedMix;               ///< The mix last given to the audio system.
};
} // namespace Meow2::Audio
