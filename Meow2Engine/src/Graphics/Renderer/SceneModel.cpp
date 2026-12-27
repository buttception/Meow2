/// @file
/// @brief Imported models in the Scene and on the GPU.

#include "Meow2/Graphics/Renderer/SceneModel.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Graphics/Renderer/MeshProcessing.h"
#include "Meow2/Graphics/Renderer/Sprites.h"
#include "Meow2/Math/Packing.h"
#include "Meow2/Math/Quaternion.h"
#include "Meow2/Math/Scalar.h"
#include "Meow2/Scene/Light.h"

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <unordered_set>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr float c_anisotropy = 8.0F; // clamped to what the GPU supports by the RHI
} // namespace

void RenderMeshes::add(AssetId mesh, std::vector<GpuSubmesh> parts)
{
    m_meshes[mesh] = std::move(parts);
}

std::span<const GpuSubmesh> RenderMeshes::find(AssetId mesh) const
{
    const auto found = m_meshes.find(mesh);
    return found == m_meshes.end() ? std::span<const GpuSubmesh>{} : std::span<const GpuSubmesh>{found->second};
}

namespace
{
/// @brief Gives a packed mesh its primitive's joints, weights and morph targets.
void addDeformation(MeshData& mesh, const Assets::ImportedPrimitive& primitive)
{
    const auto pair = [](std::uint16_t low, std::uint16_t high)
    {
        return static_cast<std::uint32_t>(low) | (static_cast<std::uint32_t>(high) << 16U);
    };
    mesh.influences.reserve(primitive.influences.size());
    for (const Assets::ImportedInfluences& by : primitive.influences)
    {
        mesh.influences.push_back(
            {.joints01 = pair(by.joints[0], by.joints[1]),
             .joints23 = pair(by.joints[2], by.joints[3]),
             .weights01 = pair(Math::packUnorm16(by.weights[0]), Math::packUnorm16(by.weights[1])),
             .weights23 = pair(Math::packUnorm16(by.weights[2]), Math::packUnorm16(by.weights[3]))});
    }
    for (const Assets::ImportedMorph& morph : primitive.morphs)
    {
        const auto at = [](const std::vector<Math::Vec3>& values, std::size_t vertex)
        {
            return vertex < values.size() ? values[vertex] : Math::Vec3{};
        };
        std::vector<Shader::MorphDelta>& target = mesh.morphs.emplace_back();
        target.reserve(mesh.vertices.size());
        for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        {
            const Math::Vec3 position = at(morph.positions, v);
            const Math::Vec3 normal = at(morph.normals, v);
            const Math::Vec3 tangent = at(morph.tangents, v);
            target.push_back({.x = position.x,
                              .y = position.y,
                              .z = position.z,
                              .normalXy = pair(Math::toHalf(normal.x), Math::toHalf(normal.y)),
                              .normalZTangentX = pair(Math::toHalf(normal.z), Math::toHalf(tangent.x)),
                              .tangentYz = pair(Math::toHalf(tangent.y), Math::toHalf(tangent.z))});
        }
    }
}
} // namespace

Result<std::vector<AssetId>> uploadModel(GpuScene& scene, const Assets::ImportedModel& model, UuidGenerator& ids,
                                         RenderMeshes& meshes, Log::Logger& log, const TextureCooking& cooking,
                                         std::span<const AssetId> givenIds)
{
    MEOW2_ASSERT(givenIds.empty() || givenIds.size() == model.meshes.size(), "one mesh ID per mesh, or none");
    // Only images a material uses are uploaded, each once per kind: colour (base colour, emissive) is sRGB, data
    // (metallic-roughness, occlusion) linear, normal maps BC5 when compressed. An image used two ways is cooked twice.
    std::vector<std::array<std::int32_t, 3>> textureOf(model.images.size(), {-1, -1, -1});

    // Cooking (mipmaps, and compression when asked) is most of a big model's upload, and each texture is independent:
    // with a job system, every texture the materials use is cooked in parallel first. They're still added to the scene
    // one by one below, in the same order as without jobs, so texture indices don't depend on threads.
    const auto cookIndex = [](std::int32_t image, Assets::TextureKind kind)
    {
        return static_cast<std::size_t>(image) * 3 + static_cast<std::size_t>(kind);
    };
    std::vector<std::optional<Result<Assets::CookedTexture>>> precooked(model.images.size() * 3);
    if (cooking.jobs != nullptr)
    {
        std::vector<std::pair<std::int32_t, Assets::TextureKind>> wanted;
        const auto want = [&](const Assets::ImportedTexture& imported, Assets::TextureKind kind)
        {
            const std::int32_t image = imported.image;
            if (image >= 0 && static_cast<std::size_t>(image) < model.images.size() &&
                !model.images[static_cast<std::size_t>(image)].pixels.empty() &&
                std::ranges::find(wanted, std::pair{image, kind}) == wanted.end())
            {
                wanted.emplace_back(image, kind);
            }
        };
        for (const Assets::ImportedMaterial& material : model.materials)
        {
            want(material.baseColor, Assets::TextureKind::Color);
            want(material.metallicRoughness, Assets::TextureKind::Data);
            want(material.normal, Assets::TextureKind::NormalMap);
            want(material.occlusion, Assets::TextureKind::Data);
            want(material.emissive, Assets::TextureKind::Color);
            want(material.clearCoatTexture, Assets::TextureKind::Data);
            want(material.clearCoatRoughnessTexture, Assets::TextureKind::Data);
            want(material.clearCoatNormal, Assets::TextureKind::NormalMap);
            // Strengths in alpha are linear in an sRGB texture too, so a texture shared with the colour is cooked once.
            want(material.sheenColorTexture, Assets::TextureKind::Color);
            want(material.sheenRoughnessTexture, Assets::TextureKind::Color);
            want(material.specularTexture, Assets::TextureKind::Color);
            want(material.specularColorTexture, Assets::TextureKind::Color);
            want(material.transmissionTexture, Assets::TextureKind::Data);
            want(material.thicknessTexture, Assets::TextureKind::Data);
        }
        const Jobs::Job cookAll = cooking.jobs->parallelFor(
            static_cast<std::uint32_t>(wanted.size()), 1,
            [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
            {
                for (std::uint32_t i = begin; i < end; ++i)
                {
                    const auto [image, kind] = wanted[i];
                    const Assets::Image& source = model.images[static_cast<std::size_t>(image)];
                    precooked[cookIndex(image, kind)] =
                        cooking.cache != nullptr ? cooking.cache->cook(source, kind, cooking.compress, cooking.jobs)
                                                 : Assets::cookTexture(source, kind, cooking.compress, cooking.jobs);
                }
            });
        cooking.jobs->wait(cookAll);
    }

    const auto texture = [&](std::int32_t image, Assets::TextureKind kind) -> std::int32_t
    {
        if (image < 0 || static_cast<std::size_t>(image) >= model.images.size())
        {
            return -1;
        }
        std::int32_t& slot = textureOf[static_cast<std::size_t>(image)][static_cast<std::size_t>(kind)];
        if (slot < 0 && !model.images[static_cast<std::size_t>(image)].pixels.empty())
        {
            const Assets::Image& source = model.images[static_cast<std::size_t>(image)];
            std::optional<Result<Assets::CookedTexture>>& ready = precooked[cookIndex(image, kind)];
            Result<Assets::CookedTexture> cooked =
                ready                      ? std::move(*ready)
                : cooking.cache != nullptr ? cooking.cache->cook(source, kind, cooking.compress, cooking.jobs)
                                           : Assets::cookTexture(source, kind, cooking.compress, cooking.jobs);
            Result<std::uint32_t> added = cooked ? scene.addTexture(std::move(*cooked), std::format("Image {}", image))
                                                 : Result<std::uint32_t>{Unexpected<Error>{cooked.error()}};
            if (added)
            {
                slot = static_cast<std::int32_t>(*added);
            }
            else
            {
                MEOW2_LOG_WARN(log, "Image {} not uploaded: {}", image, added.error());
            }
        }
        return slot;
    };

    // The file's samplers; the scene shares identical ones. Linear filtering gets anisotropy, which keeps textures
    // sharp on surfaces seen at a grazing angle (floors, Sponza's walls).
    std::vector<std::int32_t> samplerOf;
    for (const Assets::ImportedSampler& imported : model.samplers)
    {
        const auto address = [](Assets::ImportedWrap wrap)
        {
            switch (wrap)
            {
                case Assets::ImportedWrap::Clamp:
                    return Rhi::SamplerAddress::Clamp;
                case Assets::ImportedWrap::Mirror:
                    return Rhi::SamplerAddress::Mirror;
                case Assets::ImportedWrap::Repeat:
                    break;
            }
            return Rhi::SamplerAddress::Repeat;
        };
        Result<std::uint32_t> added =
            scene.addSampler({.filter = imported.linear ? Rhi::SamplerFilter::Linear : Rhi::SamplerFilter::Nearest,
                              .addressU = address(imported.wrapU),
                              .addressV = address(imported.wrapV),
                              .maxAnisotropy = imported.linear ? c_anisotropy : 1.0F,
                              .name = "glTF sampler"});
        if (!added)
        {
            MEOW2_LOG_WARN(log, "Sampler not created, using the default: {}", added.error());
        }
        samplerOf.push_back(added ? static_cast<std::int32_t>(*added) : -1);
    }
    bool missing = false; // whether a texture of the material at hand couldn't be found, read or uploaded
    const auto slot = [&](const Assets::ImportedTexture& imported, Assets::TextureKind kind) -> MaterialTexture
    {
        const bool hasSampler = imported.sampler >= 0 && static_cast<std::size_t>(imported.sampler) < samplerOf.size();
        const std::int32_t uploaded = texture(imported.image, kind);
        missing = missing || (imported.image >= 0 && uploaded < 0);
        return {.texture = uploaded,
                .sampler = hasSampler ? samplerOf[static_cast<std::size_t>(imported.sampler)] : -1,
                .uvOffset = imported.offset,
                .uvRotation = imported.rotation,
                .uvScale = imported.scale};
    };

    // The model's materials, then one default (white, opaque) for primitives that name none.
    std::vector<std::uint32_t> materialOf;
    for (const Assets::ImportedMaterial& material : model.materials)
    {
        missing = false;
        const MaterialDesc desc{
            .baseColorFactor = material.baseColorFactor,
            .baseColor = slot(material.baseColor, Assets::TextureKind::Color),
            .metallic = material.metallicFactor,
            .roughness = material.roughnessFactor,
            .metallicRoughness = slot(material.metallicRoughness, Assets::TextureKind::Data),
            .normal = slot(material.normal, Assets::TextureKind::NormalMap),
            .normalScale = material.normalScale,
            .occlusion = slot(material.occlusion, Assets::TextureKind::Data),
            .occlusionStrength = material.occlusionStrength,
            .emissiveFactor = material.emissiveFactor,
            .emissive = slot(material.emissive, Assets::TextureKind::Color),
            .alphaMask = material.alphaMode == Assets::AlphaMode::Mask,
            .alphaCutoff = material.alphaCutoff,
            .blend = material.alphaMode == Assets::AlphaMode::Blend,
            .doubleSided = material.doubleSided,
            .clearCoat = material.clearCoat,
            .clearCoatTexture = slot(material.clearCoatTexture, Assets::TextureKind::Data),
            .clearCoatRoughness = material.clearCoatRoughness,
            .clearCoatRoughnessTexture = slot(material.clearCoatRoughnessTexture, Assets::TextureKind::Data),
            .clearCoatNormal = slot(material.clearCoatNormal, Assets::TextureKind::NormalMap),
            .clearCoatNormalScale = material.clearCoatNormalScale,
            .sheenColor = material.sheenColor,
            .sheenColorTexture = slot(material.sheenColorTexture, Assets::TextureKind::Color),
            .sheenRoughness = material.sheenRoughness,
            .sheenRoughnessTexture = slot(material.sheenRoughnessTexture, Assets::TextureKind::Color),
            .specular = material.specular,
            .specularTexture = slot(material.specularTexture, Assets::TextureKind::Color),
            .specularColor = material.specularColor,
            .specularColorTexture = slot(material.specularColorTexture, Assets::TextureKind::Color),
            .ior = material.ior,
            .transmission = material.transmission,
            .transmissionTexture = slot(material.transmissionTexture, Assets::TextureKind::Data),
            .thickness = material.thickness,
            .thicknessTexture = slot(material.thicknessTexture, Assets::TextureKind::Data),
            .attenuationColor = material.attenuationColor,
            .attenuationDistance = material.attenuationDistance};
        Result<std::uint32_t> added = scene.addMaterial(missing ? missingTextureMaterial(material.doubleSided) : desc);
        if (!added)
        {
            return Unexpected<Error>{added.error()};
        }
        materialOf.push_back(*added);
    }
    Result<std::uint32_t> fallback = scene.addMaterial({});
    if (!fallback)
    {
        return Unexpected<Error>{fallback.error()};
    }

    std::vector<AssetId> meshIds;
    meshIds.reserve(model.meshes.size());
    for (const Assets::ImportedMesh& mesh : model.meshes)
    {
        std::vector<GpuSubmesh> parts;
        for (const Assets::ImportedPrimitive& primitive : mesh.primitives)
        {
            MeshData packed = makeMesh({.positions = primitive.positions,
                                        .normals = primitive.normals,
                                        .tangents = primitive.tangents,
                                        .uvs = primitive.uvs,
                                        .colors = primitive.colors,
                                        .indices = primitive.indices},
                                       primitive.bounds);
            addDeformation(packed, primitive);
            // Ordered for the GPU's caches and split into meshlets once, here, rather than on every backend switch.
            optimizeMesh(packed);
            buildLevels(packed);
            buildMeshlets(packed);
            Result<std::uint32_t> uploaded = scene.addMesh(packed);
            if (!uploaded)
            {
                return Unexpected<Error>{uploaded.error()};
            }
            const bool named =
                primitive.material >= 0 && static_cast<std::size_t>(primitive.material) < materialOf.size();
            parts.push_back({.mesh = *uploaded,
                             .material = named ? materialOf[static_cast<std::size_t>(primitive.material)] : *fallback,
                             .slot = named ? static_cast<std::uint32_t>(primitive.material) : c_noMaterialSlot,
                             .bounds = primitive.bounds});
        }
        const AssetId id = givenIds.empty() ? ids.next<AssetId::c_kind>() : givenIds[meshIds.size()];
        meshes.add(id, std::move(parts));
        meshIds.push_back(id);
    }
    return meshIds;
}

namespace
{
/// @brief Gives a node's entity its glTF light. A spot light gets a child of its own, turned half way round Y, because
///        glTF's shines along −Z and ours along +Z; the node itself can't be turned, its mesh, children and animation
///        use it as it is.
void addLight(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy, const Assets::ImportedLight& imported,
              entt::entity node)
{
    Scene::Light light;
    light.type = imported.spot ? Scene::LightType::Spot : Scene::LightType::Point;
    light.color = imported.color;
    light.intensity = imported.intensity;
    light.range = imported.range;
    entt::entity entity = node;
    if (imported.spot)
    {
        light.innerAngle = Math::toDegrees(imported.innerAngle);
        light.outerAngle = Math::toDegrees(imported.outerAngle);
        entity = scene.create(imported.name.empty() ? "Spot light" : imported.name);
        hierarchy.add(entity,
                      Math::Transform{.position = {}, .rotation = Math::fromEuler(Math::Vec3{0.0F, Math::c_pi, 0.0F})},
                      node);
    }
    scene.registry().emplace<Scene::Light>(entity, light);
}
} // namespace

std::vector<entt::entity> instantiateModel(Scene::Scene& scene, Scene::TransformHierarchy& hierarchy,
                                           const Assets::ImportedModel& model, std::span<const AssetId> meshIds,
                                           entt::entity parent)
{
    MEOW2_ASSERT(meshIds.size() == model.meshes.size(), "One AssetId per mesh, from uploadModel()");
    scene.registerComponent<MeshRenderer>();
    scene.registerComponent<Scene::Light>();
    std::vector<entt::entity> entities;
    entities.reserve(model.nodes.size());
    for (const Assets::ImportedNode& node : model.nodes)
    {
        const entt::entity entity = scene.create(node.name);
        // Parents come before their children, so the parent's entity already exists.
        const entt::entity nodeParent = node.parent >= 0 ? entities[static_cast<std::size_t>(node.parent)] : parent;
        hierarchy.add(entity, node.local, nodeParent);
        if (node.mesh >= 0)
        {
            scene.registry().emplace<MeshRenderer>(entity, MeshRenderer{meshIds[static_cast<std::size_t>(node.mesh)]});
        }
        if (node.light >= 0)
        {
            addLight(scene, hierarchy, model.lights[static_cast<std::size_t>(node.light)], entity);
        }
        entities.push_back(entity);
    }
    return entities;
}

void gatherLights(Scene::Scene& scene, std::vector<LightDesc>& out)
{
    using namespace DirectX;
    out.clear();
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, light] : registry.view<Scene::Light>().each()) // one storage walked: see gatherInstances()
    {
        const Scene::WorldTransform* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !light.enabled || light.type == Scene::LightType::Global) // a 2D scene's only
        {
            continue;
        }
        const Math::Mat4& matrix = world->matrix;
        LightDesc desc{.spot = light.type == Scene::LightType::Spot,
                       .position = {matrix._41, matrix._42, matrix._43},
                       .color = light.color,
                       .intensity = light.intensity,
                       .range = light.range,
                       .innerAngle = Math::toRadians(light.innerAngle),
                       .outerAngle = Math::toRadians(light.outerAngle),
                       .castShadows = light.castShadows,
                       .size = light.size,
                       .fogStrength = light.fogStrength,
                       .key = static_cast<std::uint64_t>(entt::to_integral(entity)) + 1}; // 0 means no name
        if (desc.spot)
        {
            // The entity's +Z in the world: the matrix's third row, without its scale. Scaled to nothing: no light.
            const XMVECTOR axis = XMVectorSet(matrix._31, matrix._32, matrix._33, 0.0F);
            if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-12F)
            {
                continue;
            }
            XMStoreFloat3(&desc.direction, XMVector3Normalize(axis));
        }
        out.push_back(desc);
    }
}

std::optional<Math::Aabb> gatherInstances(Scene::Scene& scene, const RenderMeshes& meshes,
                                          std::vector<InstanceDesc>& out, std::vector<entt::entity>* entities,
                                          const MaterialLookup& materialOf, const PoseLookup& poseOf)
{
    using namespace DirectX;
    out.clear();
    if (entities != nullptr)
    {
        entities->clear();
    }
    bool any = false;
    XMVECTOR low = XMVectorReplicate(0.0F);
    XMVECTOR high = XMVectorReplicate(0.0F);
    // One storage walked, the other looked up: a two-type EnTT view needs a default-constructible allocator for its
    // placeholder storage, which the scene's ResourceAllocator isn't.
    Scene::Scene::Registry& registry = scene.registry();
    for (const auto [entity, renderer] : registry.view<MeshRenderer>().each())
    {
        const Scene::WorldTransform* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr)
        {
            continue;
        }
        // Movable things are drawn into the sun's shadow every frame; the rest into its cache (until M14 infers it,
        // Auto counts as static).
        const auto* local = registry.try_get<Scene::LocalTransform>(entity);
        const bool movable = local != nullptr && local->mobility == Scene::Mobility::Movable;
        const XMMATRIX matrix = XMLoadFloat4x4(&world->matrix);
        for (const GpuSubmesh& part : meshes.find(renderer.mesh))
        {
            // A material override for the part's slot, when the entity has one and it's loaded.
            std::uint32_t material = part.material;
            if (materialOf && part.slot < renderer.materials.size() && renderer.materials[part.slot].isValid())
            {
                material = materialOf(renderer.materials[part.slot]).value_or(part.material);
            }
            const std::optional<PosedPart> posed = poseOf ? poseOf(entity, part.mesh) : std::nullopt;
            out.push_back({.world = posed ? posed->pose.world : world->matrix,
                           .mesh = posed ? posed->mesh : part.mesh,
                           .material = material,
                           .movable = movable || posed,
                           .pose = posed ? posed->pose.version : 0U});
            if (entities != nullptr)
            {
                entities->push_back(entity);
            }

            // A posed part fills the cube its transform places.
            const Math::MinMax box =
                Math::toMinMax(posed ? Math::transformAabb({.center = {}, .extents = {1.0F, 1.0F, 1.0F}},
                                                           Math::load(posed->pose.world))
                                     : Math::transformAabb(part.bounds, matrix));
            const XMVECTOR boxLow = XMLoadFloat3(&box.min);
            const XMVECTOR boxHigh = XMLoadFloat3(&box.max);
            low = any ? XMVectorMin(low, boxLow) : boxLow;
            high = any ? XMVectorMax(high, boxHigh) : boxHigh;
            any = true;
        }
    }
    if (!any)
    {
        return std::nullopt;
    }
    Math::Vec3 lowCorner;
    Math::Vec3 highCorner;
    XMStoreFloat3(&lowCorner, low);
    XMStoreFloat3(&highCorner, high);
    return Math::aabbFromMinMax(lowCorner, highCorner);
}

void registerRenderComponents(Scene::ComponentRegistry& registry)
{
    Scene::ComponentDesc meshRenderer = Scene::component<MeshRenderer>(
        "MeshRenderer", 3,
        {Scene::withAssetKind(Scene::field<MeshRenderer>("mesh", [](MeshRenderer& c) -> auto& { return c.mesh; }),
                              "mesh"),
         Scene::withAssetKind(
             Scene::field<MeshRenderer>("materials", [](MeshRenderer& c) -> auto& { return c.materials; }),
             "material")});
    // Version 3 added `materials` (overrides by slot): an older file has none, and an older build drops them.
    meshRenderer.migrations.push_back(
        {.from = 2,
         .up = [](Scene::FieldTable& table) { table.emplace("materials", std::vector<std::string>{}); },
         .down =
             [](Scene::FieldTable& table)
         {
             table.erase("materials");
         }});
    // Version 2 dropped `movable`: whether something moves is the transform's `mobility`, one field for every
    // system. A flag in an older file isn't carried over (a migration sees one component only); Meow2Renderer marks
    // animated nodes again each time it loads them.
    meshRenderer.migrations.push_back({.from = 1,
                                       .up = [](Scene::FieldTable& table) { table.erase("movable"); },
                                       .down =
                                           [](Scene::FieldTable& table)
                                       {
                                           table.emplace("movable", false);
                                       }});
    registry.add(std::move(meshRenderer));
    registerSpriteComponents(registry);
}

Result<std::vector<AssetId>> animationIds(Assets::AssetManager& assets, AssetId modelId,
                                          const Assets::ImportedModel& model)
{
    std::vector<std::string> names;
    names.reserve(model.animations.size());
    for (const Assets::ImportedAnimation& animation : model.animations)
    {
        names.push_back(animation.name);
    }
    return assets.animationIds(modelId, names);
}

SceneModels importSceneModels(Scene::Scene& scene, Assets::AssetManager& assets, const RenderMeshes& meshes,
                              Log::Logger& log, Jobs::JobSystem* jobs, std::span<const AssetId> animations)
{
    return readSceneModels(planSceneModels(scene, assets, meshes, animations), assets, log, jobs);
}

SceneModelPlan planSceneModels(Scene::Scene& scene, const Assets::AssetManager& assets, const RenderMeshes& meshes,
                               std::span<const AssetId> animations)
{
    SceneModelPlan report;
    // Which models: every mesh a MeshRenderer names that isn't on the GPU yet, grouped by its model, so a model used
    // by many entities is imported once.
    std::vector<AssetId>& models = report.models;
    std::unordered_set<AssetId> missing;
    for (const auto [entity, renderer] : scene.registry().view<MeshRenderer>().each())
    {
        if (!renderer.mesh.isValid() || !meshes.find(renderer.mesh).empty() || missing.contains(renderer.mesh))
        {
            continue;
        }
        const std::optional<Assets::SubAssetRecord> sub = assets.findSubAsset(renderer.mesh);
        if (!sub)
        {
            missing.insert(renderer.mesh);
            report.warnings.push_back(
                std::format("mesh {} isn't in any model's .meta; it isn't drawn", renderer.mesh.uuid().toString()));
            continue;
        }
        if (std::ranges::find(models, sub->owner) == models.end())
        {
            models.push_back(sub->owner);
        }
    }
    for (const AssetId animation : animations)
    {
        const std::optional<Assets::SubAssetRecord> sub = assets.findSubAsset(animation);
        if (!sub || sub->kind != Assets::SubAssetKind::Animation)
        {
            report.warnings.push_back(
                std::format("animation {} isn't in any model's .meta; it isn't played", animation.uuid().toString()));
        }
        else if (std::ranges::find(models, sub->owner) == models.end())
        {
            models.push_back(sub->owner);
        }
    }
    return report;
}

SceneModels readSceneModels(const SceneModelPlan& plan, Assets::AssetManager& assets, Log::Logger& log,
                            Jobs::JobSystem* jobs, const std::function<bool(double done)>& progress)
{
    SceneModels report{.models = {}, .warnings = plan.warnings};
    for (std::size_t i = 0; i < plan.models.size(); ++i)
    {
        if (progress && !progress(static_cast<double>(i) / static_cast<double>(plan.models.size())))
        {
            return report;
        }
        const AssetId modelId = plan.models[i];
        const std::optional<Assets::AssetRecord> record = assets.find(modelId);
        if (!record)
        {
            report.warnings.push_back(std::format("model {} isn't registered", modelId.uuid().toString()));
            continue;
        }
        Result<Assets::ImportedModel> model = Assets::importGltf(assets.files(), record->sourcePath, log, jobs);
        if (!model)
        {
            report.warnings.push_back(std::format("{}: {}", record->sourcePath, model.error().message));
            continue;
        }
        Result<std::vector<AssetId>> meshIds = assets.meshIds(modelId, model->meshes.size());
        if (!meshIds)
        {
            report.warnings.push_back(std::format("{}: {}", record->sourcePath, meshIds.error().message));
            continue;
        }
        Result<std::vector<AssetId>> clipIds = animationIds(assets, modelId, *model);
        if (!clipIds)
        {
            report.warnings.push_back(std::format("{}: {}", record->sourcePath, clipIds.error().message));
        }
        report.models.push_back({.model = modelId,
                                 .data = std::move(*model),
                                 .meshIds = std::move(*meshIds),
                                 .animationIds = clipIds ? std::move(*clipIds) : std::vector<AssetId>{}});
    }
    if (progress)
    {
        static_cast<void>(progress(1.0));
    }
    return report;
}

std::uint32_t sceneInstanceCount(Scene::Scene& scene, const SceneModels& models, const RenderMeshes& meshes)
{
    std::unordered_map<AssetId, std::uint32_t> parts;
    for (const SceneModelImport& model : models.models)
    {
        for (std::size_t i = 0; i < model.meshIds.size(); ++i)
        {
            parts[model.meshIds[i]] = static_cast<std::uint32_t>(model.data.meshes[i].primitives.size());
        }
    }
    std::uint32_t count = 0;
    for (const auto [entity, renderer] : scene.registry().view<MeshRenderer>().each())
    {
        const auto known = parts.find(renderer.mesh);
        count += known != parts.end() ? known->second : static_cast<std::uint32_t>(meshes.find(renderer.mesh).size());
    }
    return count;
}

Result<void> uploadSceneModels(GpuScene& gpu, const SceneModels& models, RenderMeshes& meshes, UuidGenerator& ids,
                               Log::Logger& log, const TextureCooking& cooking)
{
    for (const SceneModelImport& model : models.models)
    {
        Result<std::vector<AssetId>> uploaded = uploadModel(gpu, model.data, ids, meshes, log, cooking, model.meshIds);
        if (!uploaded)
        {
            return Unexpected<Error>{uploaded.error()};
        }
    }
    return {};
}

Result<SceneModelsReport> loadSceneModels(GpuScene& gpu, Scene::Scene& scene, Assets::AssetManager& assets,
                                          RenderMeshes& meshes, UuidGenerator& ids, Log::Logger& log,
                                          const TextureCooking& cooking)
{
    SceneModels models = importSceneModels(scene, assets, meshes, log, cooking.jobs);
    if (Result<void> uploaded = uploadSceneModels(gpu, models, meshes, ids, log, cooking); !uploaded)
    {
        return Unexpected<Error>{uploaded.error()};
    }
    return SceneModelsReport{
        .models = models.models.size(), .meshes = meshes.size(), .warnings = std::move(models.warnings)};
}
} // namespace Meow2::Renderer
