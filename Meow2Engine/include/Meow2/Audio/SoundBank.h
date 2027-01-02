#pragma once

/// @file
/// @brief SoundBank: sound assets loaded into the AudioSystem on first use, by AssetId, and sound groups picked from.

#include <Meow2/Assets/Sound/SoundGroup.h>
#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>
#include <Meow2/Math/Random.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace Meow2::Assets
{
class AssetManager;
} // namespace Meow2::Assets

namespace Meow2::Audio
{
/// @brief What to play for a sound or sound group asset (SoundBank::pick()). Plain data.
struct SoundChoice
{
    SoundId sound{};     ///< The loaded sound.
    float volume = 1.0F; ///< Multiplies the voice's volume (a group's variation; 1 for a sound).
    float pitch = 1.0F;  ///< Multiplies the voice's pitch (a group's variation; 1 for a sound).
};

/// @brief A factor 1 ± up to `variation`, uniformly, for random volume and pitch.
/// @param random    The generator.
/// @param variation 0..1 (0: always 1).
/// @return The factor, ≥ 0.
[[nodiscard]] float varied(Math::Random& random, float variation);

/// @brief Loads sound assets into an AudioSystem the first time they're asked for, and keeps them.
///
/// A sound's file is read through the AssetManager, decoded or streamed as its `.meta` says (Assets::SoundSettings:
/// `auto` streams files over Assets::c_streamAboveBytes). A sound that can't be loaded is reported once and asked for
/// again only after forget().
/// @par Thread safety
/// Not thread-safe: the AudioSystem's thread (the main thread).
/// @par Lifetime
/// The AudioSystem, AssetManager and Logger must outlive it. Destroying it unloads its sounds.
class SoundBank
{
public:
    /// @brief An empty bank.
    /// @param audio  Where sounds are loaded. Must outlive the bank.
    /// @param assets Finds and reads the sound files. Must outlive the bank.
    /// @param log    Receives sounds that couldn't be loaded. Must outlive the bank.
    SoundBank(AudioSystem& audio, const Assets::AssetManager& assets, Log::Logger& log);

    /// @brief Unloads every sound it loaded.
    ~SoundBank();

    SoundBank(const SoundBank&) = delete;            ///< Not copyable: owns its sounds.
    SoundBank& operator=(const SoundBank&) = delete; ///< Not copyable.

    /// @brief The loaded sound of an asset, loading it now if it isn't yet.
    /// @param sound The sound asset.
    /// @return Its sound; ErrorCode::NotFound for an unknown asset, the loader's error for a file that isn't a sound.
    [[nodiscard]] Result<SoundId> get(AssetId sound);

    /// @brief What to play for an asset: a sound asset is itself; a sound group (`.m2soundgroup`) picks one of its
    ///        sounds by its pick mode, with its volume and pitch variation.
    /// @param asset  A sound or a sound group asset.
    /// @param random Draws the random picks and variations (the caller's, so a seed repeats a run).
    /// @return The choice; get()'s errors; ErrorCode::NotFound for an empty group; the group file's errors.
    [[nodiscard]] Result<SoundChoice> pick(AssetId asset, Math::Random& random);

    /// @brief Whether an asset is a sound group (by its file's extension).
    /// @param asset Any asset.
    /// @return True for a `.m2soundgroup`.
    [[nodiscard]] bool isGroup(AssetId asset) const;

    /// @brief Unloads an asset's sound (its voices stop), or forgets a group, so the next get() or pick() reads it
    ///        again: after its file or its settings changed.
    /// @param sound The sound asset.
    void forget(AssetId sound);

    /// @brief Unloads every sound (their voices stop) and forgets every group, so their files are read again.
    /// @param keep Sounds that stay loaded: those a kept voice still plays (KeptSounds::sounds()).
    void clear(std::span<const SoundId> keep = {});

    /// @brief How many sounds are loaded.
    /// @return The count.
    [[nodiscard]] std::size_t size() const noexcept
    {
        return m_loaded.size();
    }

private:
    AudioSystem& m_audio;                          ///< Where sounds go.
    const Assets::AssetManager& m_assets;          ///< Where files come from.
    Log::Logger& m_log;                            ///< Load failures.
    std::unordered_map<AssetId, SoundId> m_loaded; ///< Loaded sounds, by asset.
    std::unordered_map<AssetId, Error> m_failed;   ///< Assets that failed, reported once each.

    /// @brief A group as read, with where its sequence or shuffle has got to.
    struct Group
    {
        Assets::SoundGroup group;      ///< The file.
        std::size_t last = SIZE_MAX;   ///< Index of the last pick (randomNoRepeat, sequence).
        std::vector<std::size_t> deck; ///< Shuffle: this round's remaining indices, drawn from the back.
    };
    std::unordered_map<AssetId, Group> m_groups; ///< Groups read so far.
};
} // namespace Meow2::Audio
