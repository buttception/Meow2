/// @file
/// @brief Sound import settings (SoundSettings.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Sound/SoundSettings.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <toml++/toml.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <optional>
#include <sstream>

namespace Meow2::Assets
{
namespace
{
/// @brief SoundLoadingSetting's names, by value.
constexpr std::array<std::string_view, 3> c_loadingNames{"auto", "decode", "stream"};
/// @brief The table the settings live in.
constexpr std::string_view c_table = "sound";

/// @brief The `.meta` record of a sound asset.
Result<AssetRecord> soundRecord(const AssetManager& assets, AssetId id)
{
    std::optional<AssetRecord> record = assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no sound {}", id.uuid().toString()));
    }
    return *record;
}
} // namespace

bool isSoundExtension(std::string_view extension) noexcept
{
    return std::ranges::any_of(
        c_soundExtensions,
        [extension](std::string_view known)
        {
            return std::ranges::equal(
                extension, known, [](char a, char b)
                { return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b); });
        });
}

std::string_view soundLoadingName(SoundLoadingSetting loading) noexcept
{
    return c_loadingNames[static_cast<std::size_t>(loading)];
}

Result<SoundLoadingSetting> soundLoadingFromName(std::string_view name)
{
    const auto found = std::ranges::find(c_loadingNames, name);
    if (found == c_loadingNames.end())
    {
        return fail(ErrorCode::InvalidArgument,
                    std::format("unknown loading \"{}\": expected \"auto\", \"decode\" or \"stream\"", name));
    }
    return static_cast<SoundLoadingSetting>(found - c_loadingNames.begin());
}

bool streamsSound(const SoundSettings& settings, std::size_t bytes) noexcept
{
    switch (settings.loading)
    {
        case SoundLoadingSetting::Decode:
            return false;
        case SoundLoadingSetting::Stream:
            return true;
        case SoundLoadingSetting::Auto:
            break;
    }
    return bytes > c_streamAboveBytes;
}

Result<SoundSettings> parseSoundSettings(std::string_view metaText, std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    SoundSettings settings;
    const toml::table* table = parsed.table()[c_table].as_table();
    if (table == nullptr)
    {
        return settings; // never configured: the defaults
    }
    if (const toml::node* loading = table->get("loading"))
    {
        const std::optional<std::string> name = loading->value_exact<std::string>();
        Result<SoundLoadingSetting> value =
            name ? soundLoadingFromName(*name) : Result<SoundLoadingSetting>{fail(ErrorCode::InvalidArgument, "")};
        if (!value)
        {
            return fail(ErrorCode::ParseError,
                        std::format("{}: {}.loading: expected \"auto\", \"decode\" or \"stream\"", path, c_table));
        }
        settings.loading = *value;
    }
    return settings;
}

Result<std::string> withSoundSettings(std::string_view metaText, const SoundSettings& settings, std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    toml::table table = std::move(parsed.table());
    toml::table sound;
    sound.insert("loading", std::string{soundLoadingName(settings.loading)});
    table.insert_or_assign(c_table, std::move(sound));
    // toml++ writes keys in its own sorted layout, the same every time (as TextureSettings does).
    std::ostringstream out;
    out << table << '\n';
    return out.str();
}

Result<SoundSettings> readSoundSettings(const AssetManager& assets, AssetId id)
{
    Result<AssetRecord> record = soundRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return parseSoundSettings(*text, record->metaPath);
}

Result<void> writeSoundSettings(const AssetManager& assets, AssetId id, const SoundSettings& settings)
{
    Result<AssetRecord> record = soundRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    Result<std::string> updated = withSoundSettings(*text, settings, record->metaPath);
    if (!updated)
    {
        return Unexpected<Error>{updated.error()};
    }
    return assets.files().writeText(record->metaPath, *updated);
}
} // namespace Meow2::Assets
