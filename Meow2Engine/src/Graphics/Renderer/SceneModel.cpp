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
#include <atomic>
#include <format>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr float c_anisotropy = 8.0F; // clamped to what the GPU supports by the RHI

/// @brief The ERROR sign's letters, top row first: a solid cell per '#'.
constexpr std::array<std::string_view, 5> c_errorLetters{
    "### ### ### ### ###", "#   # # # # # # # #", "##  ##  ##  # # ## ", "#   # # # # # # # #", "### # # # # ### # #"};
constexpr float c_errorCell = 0.08F;                            // the side of a cell, in world units
constexpr float c_errorLift = 0.75F;                            // how far the sign floats above the entity's position
constexpr Math::Color c_errorPlateGlow{0.5F, 0.5F, 0.5F, 1.0F}; // so the black squares show in the dark too
constexpr std::uint32_t c_errorParts = 2;                       // the letters and the plate behind them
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

MeshData makeErrorSign()
{
    constexpr int c_columns = static_cast<int>(c_errorLetters.front().size());
    constexpr int c_rows = static_cast<int>(c_errorLetters.size());
    // Two layers of cells back to back: layer 0 reads right from -Z, layer 1, mirrored, from +Z.
    const auto solid = [](int x, int y, int z)
    {
        if (x < 0 || x >= c_columns || y < 0 || y >= c_rows || z < 0 || z > 1)
        {
            return false;
        }
        const int column = z == 0 ? x : c_columns - 1 - x;
        return c_errorLetters[static_cast<std::size_t>(c_rows - 1 - y)][static_cast<std::size_t>(column)] == '#';
    };
    // Each face's direction, and the axes to its right and up as seen by someone looking at it.
    struct Face
    {
        std::array<int, 3> out;
        Math::Vec3 right;
        Math::Vec3 up;
    };
    constexpr std::array<Face, 6> c_faces{
        Face{{0, 0, -1}, {1, 0, 0}, {0, 1, 0}}, Face{{0, 0, 1}, {-1, 0, 0}, {0, 1, 0}},
        Face{{1, 0, 0}, {0, 0, 1}, {0, 1, 0}},  Face{{-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        Face{{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},  Face{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}};
    std::vector<Math::Vec3> positions;
    std::vector<Math::Vec3> normals;
    std::vector<std::uint32_t> indices;
    for (int z = 0; z < 2; ++z)
    {
        for (int y = 0; y < c_rows; ++y)
        {
            for (int x = 0; x < c_columns; ++x)
            {
                for (const Face& face : c_faces)
                {
                    // A face against another solid cell can't be seen.
                    if (!solid(x, y, z) || solid(x + face.out[0], y + face.out[1], z + face.out[2]))
                    {
                        continue;
                    }
                    const Math::Vec3 normal{static_cast<float>(face.out[0]), static_cast<float>(face.out[1]),
                                            static_cast<float>(face.out[2])};
                    const Math::Vec3 center{static_cast<float>(x) + 0.5F - static_cast<float>(c_columns) * 0.5F,
                                            static_cast<float>(y) + 0.5F - static_cast<float>(c_rows) * 0.5F,
                                            static_cast<float>(z) - 0.5F};
                    const auto base = static_cast<std::uint32_t>(positions.size());
                    // Clockwise seen from outside.
                    for (const auto& [a, b] : {std::pair{-0.5F, -0.5F}, std::pair{-0.5F, 0.5F}, std::pair{0.5F, 0.5F},
                                               std::pair{0.5F, -0.5F}})
                    {
                        positions.push_back(
                            {(center.x + normal.x * 0.5F + face.right.x * a + face.up.x * b) * c_errorCell,
                             (center.y + normal.y * 0.5F + face.right.y * a + face.up.y * b) * c_errorCell,
                             (center.z + normal.z * 0.5F + face.right.z * a + face.up.z * b) * c_errorCell});
                        normals.push_back(normal);
                    }
                    for (const std::uint32_t index : {0U, 1U, 2U, 0U, 2U, 3U})
                    {
                        indices.push_back(base + index);
                    }
                }
            }
        }
    }
    const std::vector<Math::Vec2> uvs(positions.size());
    return makeMesh({.positions = positions, .normals = normals, .uvs = uvs, .indices = indices},
                    {.center = {},
                     .extents = {static_cast<float>(c_columns) * 0.5F * c_errorCell,
                                 static_cast<float>(c_rows) * 0.5F * c_errorCell, c_errorCell}});
}

Result<void> addMissingMesh(Scene::Scene& scene, GpuScene& gpu, RenderMeshes& meshes)
{
    if (!meshes.missing().empty())
    {
        return {};
    }
    bool needed = false;
    for (const auto [entity, renderer] : scene.registry().view<MeshRenderer>().each())
    {
        needed = needed || (renderer.mesh.isValid() && !meshes.contains(renderer.mesh));
    }
    if (!needed)
    {
        return {};
    }
    MeshData sign = makeErrorSign();
    const Math::Aabb bounds = sign.bounds;
    const Result<std::uint32_t> mesh = gpu.addMesh(std::move(sign));
    if (!mesh)
    {
        return Unexpected<Error>{mesh.error()};
    }
    const Result<std::uint32_t> material = gpu.addMaterial(missingTextureMaterial(false)); // the same glowing squares
    if (!material)
    {
        return Unexpected<Error>{material.error()};
    }
    // A white plate between the front's letters and the back's: without it each side's gaps show the other's, mirrored.
    // Positions are stored as fractions of the mesh's box, so another box makes the cube a plate.
    MeshData plate = makeCube();
    plate.bounds.extents = {bounds.extents.x + c_errorCell, bounds.extents.y + c_errorCell, c_errorCell * 0.4F};
    const Math::Aabb plateBounds = plate.bounds;
    const Result<std::uint32_t> plateMesh = gpu.addMesh(std::move(plate));
    if (!plateMesh)
    {
        return Unexpected<Error>{plateMesh.error()};
    }
    const Result<std::uint32_t> plateMaterial =
        gpu.addMaterial({.metallic = 0.0F, .roughness = 1.0F, .emissiveFactor = c_errorPlateGlow});
    if (!plateMaterial)
    {
        return Unexpected<Error>{plateMaterial.error()};
    }
    meshes.setMissing({{.mesh = *mesh, .material = *material, .bounds = bounds},
                       {.mesh = *plateMesh, .material = *plateMaterial, .bounds = plateBounds}});
    MEOW2_ASSERT(meshes.missing().size() == c_errorParts, "sceneInstanceCount() counts on it");
    return {};
}

PlacedParts placedParts(const RenderMeshes& meshes, const MeshRenderer& renderer, const Math::Mat4& world)
{
    if (!renderer.mesh.isValid() || meshes.contains(renderer.mesh) || meshes.missing().empty())
    {
        return {.parts = meshes.find(renderer.mesh), .world = world};
    }
    Math::Mat4 place;
    DirectX::XMStoreFloat4x4(&place, DirectX::XMMatrixTranslation(world._41, world._42 + c_errorLift, world._43));
    return {.parts = meshes.missing(), .world = place, .missing = true};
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
    // Progress by steps: one per texture and one per mesh part.
    std::size_t steps = 0;
    std::atomic<std::size_t> stepsDone = 0;
    std::atomic<bool> stopped = false;
    const auto stepDone = [&]
    {
        const std::size_t done = ++stepsDone;
        if (cooking.progress &&
            !cooking.progress(std::min(static_cast<double>(done) / static_cast<double>(steps), 1.0)))
        {
            stopped = true;
        }
    };
    /// One primitive of one mesh.
    struct Part
    {
        const Assets::ImportedPrimitive* primitive = nullptr;
        MeshData packed;
    };
    std::vector<Part> parts;
    for (const Assets::ImportedMesh& mesh : model.meshes)
    {
        for (const Assets::ImportedPrimitive& primitive : mesh.primitives)
        {
            parts.push_back({.primitive = &primitive, .packed = {}});
        }
    }
    steps = parts.size();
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
        steps += wanted.size();
        const Jobs::Job cookAll = cooking.jobs->parallelFor(
            static_cast<std::uint32_t>(wanted.size()), 1,
            [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
            {
                for (std::uint32_t i = begin; i < end && !stopped; ++i)
                {
                    const auto [image, kind] = wanted[i];
                    const Assets::Image& source = model.images[static_cast<std::size_t>(image)];
                    precooked[cookIndex(image, kind)] =
                        cooking.cache != nullptr ? cooking.cache->cook(source, kind, cooking.compress, cooking.jobs)
                                                 : Assets::cookTexture(source, kind, cooking.compress, cooking.jobs);
                    stepDone();
                }
            });
        cooking.jobs->wait(cookAll);
    }
    // The meshes likewise: each part is prepared on its own, then added in the model's order.
    const auto preparePart = [&](Part& part)
    {
        const Assets::ImportedPrimitive& primitive = *part.primitive;
        part.packed = makeMesh({.positions = primitive.positions,
                                .normals = primitive.normals,
                                .tangents = primitive.tangents,
                                .uvs = primitive.uvs,
                                .colors = primitive.colors,
                                .indices = primitive.indices},
                               primitive.bounds);
        addDeformation(part.packed, primitive);
        // Ordered for the GPU's caches and split into meshlets once, here, rather than on every backend switch.
        optimizeMesh(part.packed);
        buildLevels(part.packed);
        buildMeshlets(part.packed);
        stepDone();
    };
    if (cooking.jobs != nullptr && !stopped)
    {
        const Jobs::Job prepareAll =
            cooking.jobs->parallelFor(static_cast<std::uint32_t>(parts.size()), 1,
                                      [&](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
                                      {
                                          for (std::uint32_t i = begin; i < end && !stopped; ++i)
                                          {
                                              preparePart(parts[i]);
                                          }
                                      });
        cooking.jobs->wait(prepareAll);
    }
    if (stopped)
    {
        return fail(ErrorCode::Cancelled, "uploading the model was stopped");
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
    std::size_t next = 0;
    for (const Assets::ImportedMesh& mesh : model.meshes)
    {
        std::vector<GpuSubmesh> submeshes;
        for (const Assets::ImportedPrimitive& primitive : mesh.primitives)
        {
            Part& part = parts[next++];
            if (cooking.jobs == nullptr)
            {
                preparePart(part);
            }
            const MeshData packed = std::exchange(part.packed, {}); // freed as soon as it's on the GPU
            Result<std::uint32_t> uploaded = scene.addMesh(packed);
            if (!uploaded)
            {
                return Unexpected<Error>{uploaded.error()};
            }
            const bool named =
                primitive.material >= 0 && static_cast<std::size_t>(primitive.material) < materialOf.size();
            submeshes.push_back(
                {.mesh = *uploaded,
                 .material = named ? materialOf[static_cast<std::size_t>(primitive.material)] : *fallback,
                 .slot = materialSlotOf(primitive.material, materialOf.size()),
                 .bounds = primitive.bounds});
        }
        const AssetId id = givenIds.empty() ? ids.next<AssetId::c_kind>() : givenIds[meshIds.size()];
        meshes.add(id, std::move(submeshes));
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
        const PlacedParts placed = placedParts(meshes, renderer, world->matrix);
        const XMMATRIX matrix = XMLoadFloat4x4(&placed.world);
        for (const GpuSubmesh& part : placed.parts)
        {
            // A material override for the part's slot, when the entity has one and it's loaded.
            std::uint32_t material = part.material;
            if (materialOf && part.slot < renderer.materials.size() && renderer.materials[part.slot].isValid())
            {
                material = materialOf(renderer.materials[part.slot]).value_or(part.material);
            }
            const std::optional<PosedPart> posed = poseOf && !placed.missing ? poseOf(entity, part.mesh) : std::nullopt;
            out.push_back({.world = posed ? posed->pose.world : placed.world,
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
            report.warnings.push_back(std::format("mesh {} isn't in any model's .meta; ERROR is drawn instead",
                                                  renderer.mesh.uuid().toString()));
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
        if (known != parts.end())
        {
            count += known->second;
        }
        else if (meshes.contains(renderer.mesh))
        {
            count += static_cast<std::uint32_t>(meshes.find(renderer.mesh).size());
        }
        else
        {
            count += renderer.mesh.isValid() ? c_errorParts : 0U; // the ERROR sign
        }
    }
    return count;
}

Result<void> uploadSceneModels(GpuScene& gpu, const SceneModels& models, RenderMeshes& meshes, UuidGenerator& ids,
                               Log::Logger& log, const TextureCooking& cooking)
{
    TextureCooking each = cooking;
    for (std::size_t i = 0; i < models.models.size(); ++i)
    {
        const SceneModelImport& model = models.models[i];
        if (cooking.progress)
        {
            // Each model's own progress is its share of the whole.
            each.progress = [&cooking, i, count = models.models.size()](double done)
            {
                return cooking.progress((static_cast<double>(i) + done) / static_cast<double>(count));
            };
        }
        Result<std::vector<AssetId>> uploaded = uploadModel(gpu, model.data, ids, meshes, log, each, model.meshIds);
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
    if (Result<void> sign = addMissingMesh(scene, gpu, meshes); !sign)
    {
        return Unexpected<Error>{sign.error()};
    }
    return SceneModelsReport{
        .models = models.models.size(), .meshes = meshes.size(), .warnings = std::move(models.warnings)};
}
} // namespace Meow2::Renderer
