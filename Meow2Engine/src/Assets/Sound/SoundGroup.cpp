/// @file
/// @brief Sound group files (SoundGroup.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundGroup.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <toml++/toml.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <optional>

namespace Meow2::Assets
{
namespace
{
/// @brief The `format` key's value in every sound group file.
constexpr std::string_view c_format = "meow2.soundgroup";
/// @brief The file version this build writes (and the newest it reads).
constexpr std::int64_t c_version = 1;

/// @brief Equal, ignoring ASCII case.
bool equalsNoCase(std::string_view a, std::string_view b)
{
    return std::ranges::equal(
        a, b, [](char x, char y)
        { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

/// @brief Reads a 0..1 variation; nothing when it's absent, an error when it's not a number in range.
Result<std::optional<float>> variation(const toml::table& table, std::string_view key, std::string_view path)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return std::optional<float>{};
    }
    const std::optional<double> value = node->value<double>(); // integers too (0, 1)
    if (!value || !(*value >= 0.0) || !(*value <= 1.0))
    {
        return fail(ErrorCode::InvalidArgument, std::format("{}: {} must be a number from 0 to 1", path, key));
    }
    return std::optional<float>{static_cast<float>(*value)};
}

/// @brief The `.meta` record of a group asset.
Result<AssetRecord> groupRecord(const AssetManager& assets, AssetId id)
{
    std::optional<AssetRecord> record = assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no sound group {}", id.uuid().toString()));
    }
    return *record;
}
} // namespace

bool isSoundGroupPath(std::string_view path) noexcept
{
    return path.size() >= c_soundGroupExtension.size() &&
           equalsNoCase(path.substr(path.size() - c_soundGroupExtension.size()), c_soundGroupExtension);
}

std::string_view soundPickName(SoundPick pick) noexcept
{
    const auto index = static_cast<std::size_t>(pick);
    return index < c_soundPickNames.size() ? c_soundPickNames[index] : std::string_view{"randomNoRepeat"};
}

Result<SoundPick> soundPickFromName(std::string_view name)
{
    for (std::size_t i = 0; i < c_soundPickNames.size(); ++i)
    {
        if (equalsNoCase(name, c_soundPickNames[i]))
        {
            return static_cast<SoundPick>(i);
        }
    }
    return fail(
        ErrorCode::InvalidArgument,
        std::format("unknown pick \"{}\": expected \"random\", \"randomNoRepeat\", \"sequence\" or \"shuffle\"", name));
}

Result<SoundGroup> parseSoundGroup(std::string_view text, std::string_view path)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    const toml::table& root = parsed.table();
    if (root["format"].value_or(std::string_view{}) != c_format)
    {
        return fail(ErrorCode::ParseError, std::format("{}: not a sound group (format \"{}\")", path, c_format));
    }
    const std::int64_t version = root["version"].value_or(std::int64_t{0});
    if (version < 1 || version > c_version)
    {
        return fail(ErrorCode::ParseError,
                    std::format("{}: version {} isn't one this build reads (1 to {})", path, version, c_version));
    }
    SoundGroup group;
    if (const toml::node* sounds = root.get("sounds"))
    {
        const toml::array* list = sounds->as_array();
        if (list == nullptr)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: sounds must be a list of asset IDs", path));
        }
        for (const toml::node& entry : *list)
        {
            const std::optional<std::string> idText = entry.value_exact<std::string>();
            Result<Uuid> id = idText ? Uuid::parse(*idText) : Result<Uuid>{fail(ErrorCode::InvalidArgument, "")};
            if (!id || id->kind() != IdKind::Asset)
            {
                return fail(ErrorCode::InvalidArgument,
                            std::format("{}: sounds: \"{}\" isn't an asset ID", path, idText.value_or("")));
            }
            group.sounds.emplace_back(*id);
        }
    }
    if (const toml::node* pick = root.get("pick"))
    {
        const std::optional<std::string> name = pick->value_exact<std::string>();
        Result<SoundPick> mode = soundPickFromName(name.value_or(""));
        if (!mode)
        {
            return fail(ErrorCode::InvalidArgument, std::format("{}: {}", path, mode.error().message));
        }
        group.pick = *mode;
    }
    Result<std::optional<float>> volume = variation(root, "volumeVariation", path);
    if (!volume)
    {
        return Unexpected<Error>{volume.error()};
    }
    Result<std::optional<float>> pitch = variation(root, "pitchVariation", path);
    if (!pitch)
    {
        return Unexpected<Error>{pitch.error()};
    }
    group.volumeVariation = volume->value_or(0.0F);
    group.pitchVariation = pitch->value_or(0.0F);
    return group;
}

std::string soundGroupText(const SoundGroup& group)
{
    // Written by hand, in a fixed order, so a group's file reads naturally and diffs stay small.
    std::string text = std::format("# Meow2 sound group: one of the sounds plays each time.\nformat = \"{}\"\n"
                                   "version = {}\n",
                                   c_format, c_version);
    text += "sounds = [";
    for (std::size_t i = 0; i < group.sounds.size(); ++i)
    {
        text += std::format("{}\"{}\"", i == 0 ? "" : ", ", group.sounds[i].uuid().toString());
    }
    text += "]\n";
    text += std::format("pick = \"{}\"\n", soundPickName(group.pick));
    // Floats as their shortest exact text (0.1, not 0.100000001...), so they read back as the same float.
    text += std::format("volumeVariation = {}\n", group.volumeVariation);
    text += std::format("pitchVariation = {}\n", group.pitchVariation);
    return text;
}

Result<SoundGroup> readSoundGroup(const AssetManager& assets, AssetId id)
{
    Result<AssetRecord> record = groupRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->sourcePath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return parseSoundGroup(*text, record->sourcePath);
}

Result<void> writeSoundGroup(const AssetManager& assets, AssetId id, const SoundGroup& group)
{
    Result<AssetRecord> record = groupRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    return assets.files().writeText(record->sourcePath, soundGroupText(group));
}
} // namespace Meow2::Assets
