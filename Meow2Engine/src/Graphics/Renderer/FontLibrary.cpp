/// @file
/// @brief FontLibrary (FontLibrary.h).

#include "Meow2/Graphics/Renderer/FontLibrary.h"

#include <Meow2/Assets/Texture/CookedTexture.h>

#include <format>

namespace Meow2::Renderer
{
FontLibrary::FontLibrary(const FontLibraryDeps& deps)
    : m_deps(deps)
{
}

Result<void> FontLibrary::setDefaultFont(std::span<const std::byte> file, std::string_view name)
{
    Result<Assets::FontData> cooked = Assets::cookFont(file, Assets::FontSettings{}, name);
    if (!cooked)
    {
        return Unexpected<Error>{cooked.error()};
    }
    setDefaultFont(std::make_shared<const Assets::FontAsset>(Assets::FontAsset{.data = std::move(*cooked)}));
    return {};
}

void FontLibrary::setDefaultFont(std::shared_ptr<const Assets::FontAsset> font)
{
    m_default = std::move(font);
    m_defaultTexture.reset();
}

Result<std::uint32_t> FontLibrary::upload(const Assets::FontData& font)
{
    if (font.atlasWidth == 0 || font.atlasHeight == 0)
    {
        return fail(ErrorCode::InvalidArgument, std::format("font {} has no atlas", font.family));
    }
    // Linear, not sRGB: the values are distances, which filtering must interpolate as they are.
    Assets::CookedMip mip{.width = font.atlasWidth, .height = font.atlasHeight, .bytes = {}};
    mip.bytes.resize(font.atlas.size() * 4);
    for (std::size_t i = 0; i < font.atlas.size(); ++i)
    {
        const auto value = static_cast<std::byte>(font.atlas[i]);
        mip.bytes[i * 4 + 0] = value;
        mip.bytes[i * 4 + 1] = value;
        mip.bytes[i * 4 + 2] = value;
        mip.bytes[i * 4 + 3] = value;
    }
    Assets::CookedTexture texture{.format = Assets::CookedFormat::Rgba8Unorm, .mips = {}};
    texture.mips.push_back(std::move(mip));
    return m_deps.gpu.addTexture(std::move(texture), std::format("Font {}", font.family));
}

std::optional<GameUi::UiFont> FontLibrary::font(AssetId id)
{
    if (!id.isValid())
    {
        if (!m_default)
        {
            return std::nullopt;
        }
        if (!m_defaultTexture)
        {
            Result<std::uint32_t> texture = upload(m_default->data);
            if (!texture)
            {
                MEOW2_LOG_WARN(m_deps.log, "Default font not uploaded: {}", texture.error());
                m_default.reset();
                return std::nullopt;
            }
            m_defaultTexture = *texture;
        }
        return GameUi::UiFont{.data = &m_default->data, .heapIndex = m_deps.gpu.textureHeapIndex(*m_defaultTexture)};
    }

    Entry& entry = m_fonts[id];
    if (entry.failed)
    {
        return std::nullopt;
    }
    if (!entry.handle)
    {
        Result<Assets::AssetHandle<Assets::FontAsset>> handle = m_deps.assets.load<Assets::FontAsset>(id);
        if (!handle)
        {
            MEOW2_LOG_WARN(m_deps.log, "Font {} can't be loaded: {}", id.uuid().toString(), handle.error());
            entry.failed = true;
            return std::nullopt;
        }
        entry.handle = *handle;
    }
    // The first use, or the asset was reloaded (its file or settings changed): a new atlas. The old one stays in the
    // GPU scene, which has no way to remove a texture; reloads are rare edits, not per-frame work.
    if (!entry.asset || entry.version != entry.handle->version())
    {
        std::shared_ptr<const Assets::FontAsset> asset = entry.handle->get();
        Result<std::uint32_t> texture = upload(asset->data);
        if (!texture)
        {
            MEOW2_LOG_WARN(m_deps.log, "Font {} not uploaded: {}", id.uuid().toString(), texture.error());
            entry.failed = true;
            return std::nullopt;
        }
        entry.asset = std::move(asset);
        entry.version = entry.handle->version();
        entry.texture = *texture;
    }
    return GameUi::UiFont{.data = &entry.asset->data, .heapIndex = m_deps.gpu.textureHeapIndex(entry.texture)};
}

GameUi::UiFontLookup FontLibrary::lookup()
{
    return [this](AssetId id)
    {
        return font(id);
    };
}
} // namespace Meow2::Renderer
