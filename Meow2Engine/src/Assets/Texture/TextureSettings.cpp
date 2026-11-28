/// @file
/// @brief Texture import settings (TextureSettings.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/Image.h>
#include <Meow2/Assets/Texture/TextureSettings.h>
#include <Meow2/Platform/FileSystem/FileSystem.h>

#include <toml++/toml.h>

#include <array>
#include <format>
#include <optional>
#include <sstream>

namespace Meow2::Assets
{
namespace
{
/// @brief TextureKind's names, by value.
constexpr std::array<std::string_view, 3> c_kindNames{"color", "data", "normalMap"};
/// @brief The table the settings live in.
constexpr std::string_view c_table = "texture";

/// @brief Builds the "path: texture.key: problem" error.
Unexpected<Error> settingsError(std::string_view path, std::string_view key, std::string_view problem)
{
    return fail(ErrorCode::ParseError, std::format("{}: {}.{}: {}", path, c_table, key, problem));
}

/// @brief The `.meta` record of a texture asset.
Result<AssetRecord> textureRecord(const AssetManager& assets, AssetId id)
{
    std::optional<AssetRecord> record = assets.find(id);
    if (!record)
    {
        return fail(ErrorCode::NotFound, std::format("no texture {}", id.uuid().toString()));
    }
    return *record;
}
} // namespace

std::string_view textureKindName(TextureKind kind)
{
    return c_kindNames[static_cast<std::size_t>(kind)];
}

Result<TextureSettings> parseTextureSettings(std::string_view metaText, std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    TextureSettings settings;
    const toml::table* table = parsed.table()[c_table].as_table();
    if (table == nullptr)
    {
        return settings; // never configured: the defaults
    }
    if (const toml::node* kind = table->get("kind"))
    {
        const std::optional<std::string> name = kind->value_exact<std::string>();
        const auto found = name ? std::ranges::find(c_kindNames, *name) : c_kindNames.end();
        if (found == c_kindNames.end())
        {
            return settingsError(path, "kind", "expected \"color\", \"data\" or \"normalMap\"");
        }
        settings.kind = static_cast<TextureKind>(found - c_kindNames.begin());
    }
    for (const auto& [key, field] :
         {std::pair{"compress", &settings.compress}, std::pair{"mipmaps", &settings.mipmaps}})
    {
        if (const toml::node* node = table->get(key))
        {
            const std::optional<bool> flag = node->value_exact<bool>();
            if (!flag)
            {
                return settingsError(path, key, "expected true or false");
            }
            *field = *flag;
        }
    }
    return settings;
}

Result<std::string> withTextureSettings(std::string_view metaText, const TextureSettings& settings,
                                        std::string_view path)
{
    toml::parse_result parsed = toml::parse(metaText);
    if (!parsed)
    {
        return fail(ErrorCode::ParseError, std::format("{}: {}", path, parsed.error().description()));
    }
    toml::table table = std::move(parsed.table());
    toml::table texture;
    texture.insert("kind", std::string{textureKindName(settings.kind)});
    texture.insert("compress", settings.compress);
    texture.insert("mipmaps", settings.mipmaps);
    table.insert_or_assign(c_table, std::move(texture));
    // toml++ writes keys in its own sorted layout, the same every time, as AssetManager::meshIds() does.
    std::ostringstream out;
    out << table << '\n';
    return out.str();
}

Result<TextureSettings> readTextureSettings(const AssetManager& assets, AssetId id)
{
    Result<AssetRecord> record = textureRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    return parseTextureSettings(*text, record->metaPath);
}

Result<void> writeTextureSettings(const AssetManager& assets, AssetId id, const TextureSettings& settings)
{
    Result<AssetRecord> record = textureRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<std::string> text = assets.files().readText(record->metaPath);
    if (!text)
    {
        return Unexpected<Error>{text.error()};
    }
    Result<std::string> updated = withTextureSettings(*text, settings, record->metaPath);
    if (!updated)
    {
        return Unexpected<Error>{updated.error()};
    }
    return assets.files().writeText(record->metaPath, *updated);
}

Result<CookedTexture> loadTexture(const AssetManager& assets, AssetId id, Jobs::JobSystem* jobs)
{
    Result<AssetRecord> record = textureRecord(assets, id);
    if (!record)
    {
        return Unexpected<Error>{record.error()};
    }
    Result<TextureSettings> settings = readTextureSettings(assets, id);
    if (!settings)
    {
        return Unexpected<Error>{settings.error()};
    }
    Result<std::vector<std::byte>> bytes = assets.files().readFile(record->sourcePath);
    if (!bytes)
    {
        return Unexpected<Error>{bytes.error()};
    }
    Result<Image> image = decodeImage(*bytes);
    if (!image)
    {
        return fail(image.error().code, std::format("{}: {}", record->sourcePath, image.error().message));
    }
    Result<CookedTexture> cooked = cookTexture(*image, settings->kind, settings->compress, jobs);
    if (cooked && !settings->mipmaps && cooked->mips.size() > 1)
    {
        cooked->mips.resize(1); // the full size only
    }
    return cooked;
}
} // namespace Meow2::Assets
