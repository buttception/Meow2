/// @file
/// @brief MaterialLibrary (MaterialLibrary.h).

#include <Meow2/Assets/AssetManager.h>
#include <Meow2/Assets/Texture/TextureSettings.h>
#include <Meow2/Graphics/Renderer/MaterialLibrary.h>

#include <algorithm>
#include <format>

namespace Meow2::Renderer
{
MaterialLibrary::MaterialLibrary(const MaterialLibraryDeps& deps)
    : m_deps(deps)
{
}

Result<std::uint32_t> MaterialLibrary::requireTexture(AssetId texture)
{
    if (const auto found = m_textures.find(texture); found != m_textures.end())
    {
        return found->second;
    }
    Result<Assets::CookedTexture> cooked = Assets::loadTexture(m_deps.assets, texture, m_deps.jobs);
    if (!cooked)
    {
        return Unexpected<Error>{cooked.error()};
    }
    const std::optional<Assets::AssetRecord> record = m_deps.assets.find(texture);
    Result<std::uint32_t> added =
        m_deps.gpu.addTexture(std::move(*cooked), record ? record->sourcePath : texture.uuid().toString());
    if (!added)
    {
        return Unexpected<Error>{added.error()};
    }
    m_textures.insert_or_assign(texture, *added);
    return *added;
}

Result<MaterialDesc> MaterialLibrary::build(AssetId material, Entry& entry)
{
    entry.chain.clear();
    entry.textures.clear();
    Result<Assets::MaterialParameters> values =
        Assets::resolveMaterial(material,
                                [this, &entry](AssetId id)
                                {
                                    entry.chain.push_back(id);
                                    return Assets::loadMaterial(m_deps.assets, id);
                                });
    if (!values)
    {
        return Unexpected<Error>{values.error()};
    }
    // Each texture slot: its GPU texture, or none (-1: white, or a flat normal) when the slot has no texture.
    Result<void> failed{};
    const auto slot = [&](AssetId texture) -> MaterialTexture
    {
        if (!texture.isValid())
        {
            return {};
        }
        entry.textures.push_back(texture);
        Result<std::uint32_t> index = requireTexture(texture);
        if (!index)
        {
            failed = Unexpected<Error>{index.error()};
            return {};
        }
        return {.texture = static_cast<std::int32_t>(*index)};
    };
    MaterialDesc desc{.baseColorFactor = values->baseColor,
                      .baseColor = slot(values->baseColorTexture),
                      .metallic = values->metallic,
                      .roughness = values->roughness,
                      .metallicRoughness = slot(values->metallicRoughnessTexture),
                      .normal = slot(values->normalTexture),
                      .normalScale = values->normalScale,
                      .occlusion = slot(values->occlusionTexture),
                      .occlusionStrength = values->occlusionStrength,
                      .emissiveFactor = values->emissive,
                      .emissive = slot(values->emissiveTexture),
                      .alphaMask = values->alpha == Assets::MaterialAlpha::Mask,
                      .alphaCutoff = values->alphaCutoff,
                      .blend = values->alpha == Assets::MaterialAlpha::Blend,
                      .doubleSided = values->doubleSided,
                      .clearCoat = values->clearCoat,
                      .clearCoatTexture = slot(values->clearCoatTexture),
                      .clearCoatRoughness = values->clearCoatRoughness,
                      .clearCoatRoughnessTexture = slot(values->clearCoatRoughnessTexture),
                      .clearCoatNormal = slot(values->clearCoatNormalTexture),
                      .clearCoatNormalScale = values->clearCoatNormalScale,
                      .sheenColor = values->sheenColor,
                      .sheenColorTexture = slot(values->sheenColorTexture),
                      .sheenRoughness = values->sheenRoughness,
                      .sheenRoughnessTexture = slot(values->sheenRoughnessTexture),
                      .specular = values->specular,
                      .specularTexture = slot(values->specularTexture),
                      .specularColor = values->specularColor,
                      .specularColorTexture = slot(values->specularColorTexture),
                      .ior = values->ior,
                      .transmission = values->transmission,
                      .transmissionTexture = slot(values->transmissionTexture),
                      .thickness = values->thickness,
                      .thicknessTexture = slot(values->thicknessTexture),
                      .attenuationColor = values->attenuationColor,
                      .attenuationDistance = values->attenuationDistance,
                      .edgeColor = values->edgeColor,
                      .edgeWidth = values->edgeWidth,
                      .gridColor = values->gridColor,
                      .gridSize = values->gridSize,
                      .gridWidth = values->gridWidth};
    if (!failed)
    {
        // Drawn as a pink and black checker until the texture is back (textureChanged()) or the material changes.
        MEOW2_LOG_WARN(m_deps.log, "Material {}: a texture can't be loaded: {}", material.uuid().toString(),
                       failed.error());
        return missingTextureMaterial(values->doubleSided);
    }
    return desc;
}

Result<std::uint32_t> MaterialLibrary::require(AssetId material)
{
    if (const auto found = m_materials.find(material); found != m_materials.end())
    {
        return found->second.gpu;
    }
    Entry entry;
    Result<MaterialDesc> desc = build(material, entry);
    if (!desc)
    {
        return Unexpected<Error>{desc.error()};
    }
    Result<std::uint32_t> added = m_deps.gpu.addMaterial(*desc);
    if (!added)
    {
        return Unexpected<Error>{added.error()};
    }
    entry.gpu = *added;
    m_materials.insert_or_assign(material, std::move(entry));
    return *added;
}

std::optional<std::uint32_t> MaterialLibrary::find(AssetId material) const
{
    const auto found = m_materials.find(material);
    return found != m_materials.end() ? std::optional<std::uint32_t>{found->second.gpu} : std::nullopt;
}

void MaterialLibrary::prepare(Scene::Scene& scene)
{
    for (const auto [entity, renderer] : scene.registry().view<MeshRenderer>().each())
    {
        for (const AssetId material : renderer.materials)
        {
            if (!material.isValid() || m_materials.contains(material) || m_failed.contains(material))
            {
                continue;
            }
            if (Result<std::uint32_t> loaded = require(material); !loaded)
            {
                m_failed.insert(material);
                MEOW2_LOG_WARN(m_deps.log, "Material {} can't be used; the mesh keeps its own: {}",
                               material.uuid().toString(), loaded.error());
            }
        }
    }
}

void MaterialLibrary::materialChanged(AssetId material)
{
    m_failed.erase(material);
    for (auto& [id, entry] : m_materials)
    {
        if (std::ranges::find(entry.chain, material) == entry.chain.end())
        {
            continue;
        }
        Result<MaterialDesc> desc = build(id, entry);
        if (!desc)
        {
            // Keeps drawing as it was (a half-saved file, a parent that was deleted); the next change tries again.
            MEOW2_LOG_WARN(m_deps.log, "Material {} not updated: {}", id.uuid().toString(), desc.error());
            continue;
        }
        if (Result<void> set = m_deps.gpu.setMaterial(entry.gpu, *desc); !set)
        {
            MEOW2_LOG_WARN(m_deps.log, "Material {} not updated: {}", id.uuid().toString(), set.error());
        }
    }
}

void MaterialLibrary::textureChanged(AssetId texture)
{
    m_textures.erase(texture); // not there if it couldn't be loaded before: its materials get another try
    for (auto& [id, entry] : m_materials)
    {
        if (std::ranges::find(entry.textures, texture) == entry.textures.end())
        {
            continue;
        }
        Result<MaterialDesc> desc = build(id, entry); // uploads the texture again, once (requireTexture() caches it)
        if (desc)
        {
            static_cast<void>(m_deps.gpu.setMaterial(entry.gpu, *desc));
        }
    }
}

MaterialLookup MaterialLibrary::lookup() const
{
    return [this](AssetId material)
    {
        return find(material);
    };
}
} // namespace Meow2::Renderer
