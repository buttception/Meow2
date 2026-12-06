#pragma once

/// @file
/// @brief SoundBank: sound assets loaded into the AudioSystem on first use, by AssetId.

#include <Meow2/Audio/AudioSystem.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/Core/Result.h>

#include <cstddef>
#include <unordered_map>

namespace Meow2::Assets
{
class AssetManager;
} // namespace Meow2::Assets

namespace Meow2::Audio
{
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

    /// @brief Unloads an asset's sound (its voices stop), so the next get() reads it again: after its file or its
    ///        settings changed.
    /// @param sound The sound asset.
    void forget(AssetId sound);

    /// @brief Unloads every sound.
    void clear();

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
};
} // namespace Meow2::Audio
