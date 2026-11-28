/// @file
/// @brief Texture import settings, kept in the texture's `.meta`, and loading a texture asset by ID with them.

#pragma once

#include <Meow2/Assets/Texture/CookedTexture.h>
#include <Meow2/Core/Id/Uuid.h>
#include <Meow2/Core/Result.h>

#include <string>
#include <string_view>

namespace Meow2::Jobs
{
class JobSystem;
} // namespace Meow2::Jobs

namespace Meow2::Assets
{
class AssetManager;

/// @brief How a texture asset is cooked (Unreal's texture settings). Kept in the `[texture]` table of its `.meta`;
///        a texture without one uses the defaults. Plain data.
struct TextureSettings
{
    TextureKind kind = TextureKind::Color; ///< sRGB colour, linear data, or a normal map.
    bool compress = false;                 ///< BC7 (BC5 for normal maps); off keeps RGBA8 (slow to cook in Debug).
    bool mipmaps = true;                   ///< The whole mip chain; off keeps only the full size (UI, pixel art).

    /// @brief Settings are equal when every field is.
    friend bool operator==(const TextureSettings&, const TextureSettings&) = default;
};

/// @brief A TextureKind's name in `.meta` files and commands: `color`, `data` or `normalMap`.
/// @param kind The kind.
/// @return Its name.
[[nodiscard]] std::string_view textureKindName(TextureKind kind);

/// @brief Reads the settings from a `.meta` file's text.
/// @param metaText The `.meta` file's contents (TOML).
/// @param path     Its path, for messages.
/// @return The settings (the defaults for any that are missing); ErrorCode::ParseError for broken TOML or a value of
///         the wrong type or an unknown kind.
[[nodiscard]] Result<TextureSettings> parseTextureSettings(std::string_view metaText, std::string_view path);

/// @brief A `.meta` file's text with its `[texture]` table replaced by `settings`; its ID and every other key stay.
/// @param metaText The `.meta` file's contents (TOML).
/// @param settings The settings.
/// @param path     Its path, for messages.
/// @return The new text, or ErrorCode::ParseError for broken TOML.
[[nodiscard]] Result<std::string> withTextureSettings(std::string_view metaText, const TextureSettings& settings,
                                                      std::string_view path);

/// @brief Reads a texture asset's settings from its `.meta`.
/// @param assets The asset manager.
/// @param id     The texture's ID.
/// @return The settings, or why not (unknown ID, unreadable or broken `.meta`).
[[nodiscard]] Result<TextureSettings> readTextureSettings(const AssetManager& assets, AssetId id);

/// @brief Writes a texture asset's settings into its `.meta` (atomically, keeping its ID and other keys).
/// @param assets   The asset manager.
/// @param id       The texture's ID.
/// @param settings The settings.
/// @return Nothing, or why not (unknown ID, read-only or broken `.meta`).
[[nodiscard]] Result<void> writeTextureSettings(const AssetManager& assets, AssetId id,
                                                const TextureSettings& settings);

/// @brief Loads a texture asset (a PNG or JPEG source) and cooks it with its settings.
/// @param assets The asset manager.
/// @param id     The texture's ID.
/// @param jobs   Compresses in parallel; null cooks on the calling thread.
/// @return The cooked texture, or why not (unknown ID, unreadable or undecodable file, broken `.meta`).
/// @note Thread-safe (the asset manager and file system are).
[[nodiscard]] Result<CookedTexture> loadTexture(const AssetManager& assets, AssetId id,
                                                Jobs::JobSystem* jobs = nullptr);
} // namespace Meow2::Assets
