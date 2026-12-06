#pragma once

/// @file
/// @brief Sound groups: a `.m2soundgroup` file listing sounds, one of which plays each time (variation).

#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Meow2::Assets
{
class AssetManager;

/// @brief A sound group file's extension.
inline constexpr std::string_view c_soundGroupExtension = ".m2soundgroup";

/// @brief Whether a path is a sound group's (by its extension, any case).
/// @param path A file path.
/// @return True for `.m2soundgroup`.
[[nodiscard]] bool isSoundGroupPath(std::string_view path) noexcept;

/// @brief How a sound group picks the sound to play.
enum class SoundPick : std::uint8_t
{
    Random,         ///< Any of them, each time.
    RandomNoRepeat, ///< Any but the last one played (the default: no audible repeats).
    Sequence,       ///< In order, round and round.
    Shuffle         ///< Each once in a random order, then a new order (no sound twice in a round).
};

/// @brief SoundPick's names in files, commands and scripts: `"random"`, `"randomNoRepeat"`, `"sequence"`, `"shuffle"`.
inline constexpr std::array<std::string_view, 4> c_soundPickNames{"random", "randomNoRepeat", "sequence", "shuffle"};

/// @brief A pick mode's name (c_soundPickNames).
/// @param pick The mode.
/// @return Its name.
[[nodiscard]] std::string_view soundPickName(SoundPick pick) noexcept;

/// @brief The pick mode of a name (c_soundPickNames), any case.
/// @param name The name.
/// @return The mode; ErrorCode::InvalidArgument for an unknown name.
[[nodiscard]] Result<SoundPick> soundPickFromName(std::string_view name);

/// @brief A group of sounds played as one: each play picks one of them, with its own random volume and pitch.
///        Plain data, the contents of a `.m2soundgroup` file.
///
/// ```toml
/// format = "meow2.soundgroup"
/// version = 1
/// sounds = ["01a2...", "01a2..."]   # sound assets (.wav, .mp3, .flac, .ogg)
/// pick = "randomNoRepeat"
/// volumeVariation = 0.1             # each play's volume within ±10 %
/// pitchVariation = 0.05             # each play's pitch within ±5 %
/// ```
struct SoundGroup
{
    std::vector<AssetId> sounds;                ///< The sound assets it picks from (not other groups).
    SoundPick pick = SoundPick::RandomNoRepeat; ///< How.
    float volumeVariation = 0.0F;               ///< 0..1: each play's volume is scaled by 1 ± up to this.
    float pitchVariation = 0.0F;                ///< 0..1: each play's pitch is scaled by 1 ± up to this.
    /// @brief Groups are equal when every field is.
    friend bool operator==(const SoundGroup&, const SoundGroup&) = default;
};

/// @brief Reads a group from a file's text.
/// @param text The TOML text.
/// @param path For messages.
/// @return The group; ErrorCode::ParseError for bad TOML, another format or a newer version; ErrorCode::InvalidArgument
///         for a bad sound ID, an unknown pick mode or a variation outside 0..1.
[[nodiscard]] Result<SoundGroup> parseSoundGroup(std::string_view text, std::string_view path);

/// @brief A group's file text, deterministic (the same group always gives the same text, for clean diffs).
/// @param group The group.
/// @return The TOML text.
[[nodiscard]] std::string soundGroupText(const SoundGroup& group);

/// @brief Reads a group asset through the asset manager's file system.
/// @param assets The asset manager.
/// @param id     The group's asset ID.
/// @return The group; ErrorCode::NotFound for an unknown asset; parseSoundGroup()'s errors.
[[nodiscard]] Result<SoundGroup> readSoundGroup(const AssetManager& assets, AssetId id);

/// @brief Writes a group asset (atomically, through the file system).
/// @param assets The asset manager.
/// @param id     The group's asset ID.
/// @param group  What to write.
/// @return Nothing; ErrorCode::NotFound for an unknown asset; the file system's error.
[[nodiscard]] Result<void> writeSoundGroup(const AssetManager& assets, AssetId id, const SoundGroup& group);
} // namespace Meow2::Assets
