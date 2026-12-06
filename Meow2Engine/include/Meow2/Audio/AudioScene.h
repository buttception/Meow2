#pragma once

/// @file
/// @brief AudioScene: plays a scene's AudioSources while the game runs, and hears them from its listener.

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Audio/SoundBank.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Scene/Scene.h>

#include <optional>
#include <unordered_map>
#include <vector>

namespace Meow2::Audio
{
/// @brief What an AudioScene works on. Plain data (references); everything must outlive it.
struct AudioSceneDeps
{
    Scene::Scene& scene; ///< The entities, with their audio components and world transforms.
    AudioSystem& audio;  ///< Where voices play.
    SoundBank& sounds;   ///< The sound assets.
    Log::Logger& log;    ///< Receives sources that couldn't play.
};

/// @brief Plays a scene's AudioSources while the game runs: the audio twin of Physics::PhysicsScene.
///
/// - **start()** plays every AudioSource with `playOnStart`, in EntityId order.
/// - **An entity has one voice:** play() on an entity that is playing starts it again from the beginning.
/// - **update()** (each frame, after the transforms) places the listener (the first active AudioListener, else the
///   main camera, else the world origin), moves spatial voices to their entities, and forgets voices that ended or
///   whose entity is gone (stopping those).
/// - **One-shots** (playSound()) aren't tied to an entity's AudioSource: a script plays a sound once, here or there.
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
    /// @param sound The sound asset.
    /// @param desc  How it plays (spatial at `desc.position`, or not).
    /// @return The voice; the bank's error for a sound that can't be loaded; the audio system's for a bad desc.
    Result<VoiceId> playSound(AssetId sound, const PlayDesc& desc);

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

    AudioSceneDeps m_deps;                              ///< What it works on.
    std::unordered_map<entt::entity, VoiceId> m_voices; ///< Each source entity's voice.
    std::vector<VoiceId> m_oneShots;                    ///< playSound()'s voices, until they end.
    Math::Vec3 m_listener{};                            ///< listenerPosition().
};
} // namespace Meow2::Audio
