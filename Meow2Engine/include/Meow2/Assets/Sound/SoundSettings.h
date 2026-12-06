/// @file
/// @brief Sound import settings, kept in the sound's `.meta`: whether it's decoded once or streamed while it plays.

#pragma once

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Meow2::Assets
{
class AssetManager;

/// @brief The file extensions of sound assets (lowercase, with the dot): WAV, MP3, FLAC and OGG Vorbis.
inline constexpr std::array<std::string_view, 4> c_soundExtensions{".wav", ".mp3", ".flac", ".ogg"};

/// @brief Files larger than this are streamed when their settings say `auto`: 1 MiB, about six seconds of 44.1 kHz
///        stereo WAV, or a minute of MP3. Shorter sounds (effects) are decoded once, cheap to play many at a time.
inline constexpr std::size_t c_streamAboveBytes = std::size_t{1} << 20U;

/// @brief Whether a file extension is a sound's (any case).
/// @param extension The extension, with the dot (`".WAV"`).
/// @return True for the c_soundExtensions.
[[nodiscard]] bool isSoundExtension(std::string_view extension) noexcept;

/// @brief How a sound asset is kept once loaded.
enum class SoundLoadingSetting : std::uint8_t
{
    Auto,   ///< Decode small files, stream large ones (c_streamAboveBytes).
    Decode, ///< Always decoded once into samples (effects played often or many at once).
    Stream  ///< Always streamed while playing (music, long ambience).
};

/// @brief How a sound asset is loaded. Kept in the `[sound]` table of its `.meta`; a sound without one uses the
///        defaults. Plain data.
struct SoundSettings
{
    SoundLoadingSetting loading = SoundLoadingSetting::Auto; ///< Decode, stream, or by size.

    /// @brief Settings are equal when every field is.
    friend bool operator==(const SoundSettings&, const SoundSettings&) = default;
};

/// @brief A SoundLoadingSetting's name in `.meta` files and commands: `auto`, `decode` or `stream`.
/// @param loading The setting.
/// @return Its name.
[[nodiscard]] std::string_view soundLoadingName(SoundLoadingSetting loading) noexcept;

/// @brief The setting of a name (soundLoadingName()).
/// @param name The name.
/// @return The setting; ErrorCode::InvalidArgument for an unknown name.
[[nodiscard]] Result<SoundLoadingSetting> soundLoadingFromName(std::string_view name);

/// @brief Whether a sound of this size is streamed under these settings.
/// @param settings Its settings.
/// @param bytes    Its file's size in bytes.
/// @return True to stream, false to decode.
[[nodiscard]] bool streamsSound(const SoundSettings& settings, std::size_t bytes) noexcept;

/// @brief Reads the settings from a `.meta` file's text.
/// @param metaText The `.meta` file's contents (TOML).
/// @param path     Its path, for messages.
/// @return The settings (the defaults for any that are missing); ErrorCode::ParseError for broken TOML or an unknown
///         value.
[[nodiscard]] Result<SoundSettings> parseSoundSettings(std::string_view metaText, std::string_view path);

/// @brief A `.meta` file's text with its `[sound]` table replaced by `settings`; its ID and every other key stay.
/// @param metaText The `.meta` file's contents (TOML).
/// @param settings The settings.
/// @param path     Its path, for messages.
/// @return The new text, or ErrorCode::ParseError for broken TOML.
[[nodiscard]] Result<std::string> withSoundSettings(std::string_view metaText, const SoundSettings& settings,
                                                    std::string_view path);

/// @brief Reads a sound asset's settings from its `.meta`.
/// @param assets The asset manager.
/// @param id     The sound's ID.
/// @return The settings, or why not (unknown ID, unreadable or broken `.meta`).
[[nodiscard]] Result<SoundSettings> readSoundSettings(const AssetManager& assets, AssetId id);

/// @brief Writes a sound asset's settings into its `.meta` (atomically, keeping its ID and other keys).
/// @param assets   The asset manager.
/// @param id       The sound's ID.
/// @param settings The settings.
/// @return Nothing, or why not (unknown ID, read-only or broken `.meta`).
[[nodiscard]] Result<void> writeSoundSettings(const AssetManager& assets, AssetId id, const SoundSettings& settings);
} // namespace Meow2::Assets
