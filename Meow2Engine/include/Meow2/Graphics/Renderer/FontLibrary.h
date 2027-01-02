#pragma once

/// @file
/// @brief FontLibrary: font assets cooked and their atlases put on the GPU, for the game UI.

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Font/Font.h>
#include <Meow2/Core/Log/Logger.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/Graphics/Renderer/GpuScene.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>

namespace Meow2::Renderer
{
/// @brief What a FontLibrary uses. Plain data.
struct FontLibraryDeps
{
    GpuScene& gpu;                ///< Holds the atlases (restored after a backend switch).
    Assets::AssetManager& assets; ///< Loads the font assets.
    Log::Logger& log;             ///< Receives fonts that can't be loaded (once each).
};

/// @brief Loads fonts on first use and keeps their atlases on the GPU: a font asset's (reloaded when the asset is),
///        and a default font for texts that name none.
/// @par Thread safety
/// Not thread-safe; use on the main thread.
/// @par Lifetime
/// The GpuScene, AssetManager and Logger must outlive it. Fonts it returns stay valid until it's next asked for the
/// same font (a reload may replace one).
class FontLibrary
{
public:
    /// @brief An empty library: no default font until setDefaultFont().
    /// @param deps What it uses.
    explicit FontLibrary(const FontLibraryDeps& deps);

    /// @brief Cooks the default font from a TrueType or OpenType file (the engine's Barlow Semi Condensed in the apps).
    /// @param file The font file's bytes.
    /// @param name For messages.
    /// @return Nothing, or why it couldn't be cooked (the default font is then unchanged).
    [[nodiscard]] Result<void> setDefaultFont(std::span<const std::byte> file, std::string_view name);

    /// @brief The default font, cooked already: cooking takes a tenth of a second, so the app does it once.
    /// @param font The font; null for none.
    void setDefaultFont(std::shared_ptr<const Assets::FontAsset> font);

    /// @brief A font, loading and uploading it the first time (and again after its asset was reloaded).
    /// @param id The font asset, or an empty ID for the default font.
    /// @return The font; empty when it can't be loaded (logged once) or there's no default font.
    [[nodiscard]] std::optional<GameUi::UiFont> font(AssetId id);

    /// @brief This library as a GameUi::UiFontLookup (the library must outlive the function).
    /// @return A function calling font().
    [[nodiscard]] GameUi::UiFontLookup lookup();

private:
    /// @brief One loaded font.
    struct Entry
    {
        std::shared_ptr<const Assets::FontAsset> asset{}; ///< The cooked font (kept while it's drawn with).
        std::optional<Assets::AssetHandle<Assets::FontAsset>> handle{}; ///< Its asset, to notice reloads.
        std::uint32_t version = 0;                                      ///< The handle's version when uploaded.
        std::uint32_t texture = 0;                                      ///< Its atlas, a GpuScene texture.
        bool failed = false;                                            ///< Couldn't be loaded: not tried again.
    };

    /// @brief Puts an atlas on the GPU as an RGBA texture (every channel the distance; the RHI has no one-channel
    ///        format).
    [[nodiscard]] Result<std::uint32_t> upload(const Assets::FontData& font);

    FontLibraryDeps m_deps;
    std::unordered_map<AssetId, Entry> m_fonts;           ///< By asset.
    std::shared_ptr<const Assets::FontAsset> m_default{}; ///< The default font.
    std::optional<std::uint32_t> m_defaultTexture;        ///< Its atlas, once uploaded.
};
} // namespace Meow2::Renderer
