/// @file
/// @brief GpuScene: the culling and drawing passes.

#include "Meow2/Graphics/Renderer/GpuScene.h"

#include "Meow2/Core/Assert.h"
#include "Meow2/Graphics/Renderer/MeshProcessing.h"
#include "Meow2/Math/Packing.h"

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_maxMaterials = 4096;
constexpr std::uint32_t c_cullGroupSize = 64; // [numthreads] in GpuDriven.hlsl
constexpr std::uint32_t c_lightGroupSize = 8; // csCullLights: 8 x 8 tiles a group

/// @brief The box around two boxes.
Math::Aabb mergeBoxes(const Math::Aabb& a, const Math::Aabb& b)
{
    const Math::Vec3 low{std::min(a.center.x - a.extents.x, b.center.x - b.extents.x),
                         std::min(a.center.y - a.extents.y, b.center.y - b.extents.y),
                         std::min(a.center.z - a.extents.z, b.center.z - b.extents.z)};
    const Math::Vec3 high{std::max(a.center.x + a.extents.x, b.center.x + b.extents.x),
                          std::max(a.center.y + a.extents.y, b.center.y + b.extents.y),
                          std::max(a.center.z + a.extents.z, b.center.z + b.extents.z)};
    return Math::aabbFromMinMax(low, high);
}

// The G-buffer, in the order GpuDriven.hlsl's GBufferOutput writes it: albedo (8-bit sRGB is enough for a colour),
// normal (16-bit float: 8 bits per axis would band smooth highlights), material (metallic, roughness, occlusion: 8 bits
// each), emissive (16-bit float: emitted light goes above 1).
constexpr std::array<Rhi::RhiFormat, 5> c_gBufferFormats{Rhi::RhiFormat::Rgba8Srgb, Rhi::RhiFormat::Rgba16Float,
                                                         Rhi::RhiFormat::Rgba8Unorm, Rhi::RhiFormat::Rgba16Float,
                                                         Rhi::RhiFormat::Rg16Float};
constexpr std::array<const char*, 5> c_gBufferNames{"G-buffer albedo", "G-buffer normal", "G-buffer material",
                                                    "G-buffer emissive", "G-buffer motion"};
/// @brief Bytes of one draw list's mesh dispatch arguments: x, y, z and a pad (csTaskArgs).
constexpr std::uint32_t c_taskArgBytes = 16;

/// @brief A view's lists: a set for each phase of occlusion culling.
constexpr std::uint32_t c_viewLists = MEOW2_DRAW_LIST_SLOTS * MEOW2_DRAW_PHASES;
/// @brief The most TaskItems a list can use: one task group each, and a dispatch has at most 2^22 groups.
constexpr std::uint32_t c_maxTaskItems = MEOW2_TASK_GROUPS_X * 128;

/// @brief The draw lists' cull modes and names, the same for both paths (see MEOW2_DRAW_LIST_*).
constexpr std::array<std::pair<Rhi::CullMode, const char*>, MEOW2_DRAW_LIST_COUNT> c_lists{
    std::pair{Rhi::CullMode::Back, "instances"}, std::pair{Rhi::CullMode::Front, "mirrored instances"},
    std::pair{Rhi::CullMode::None, "double-sided instances"}};

/// @brief The draw lists of a frame without a coated pass, of one with it, and the ones that pass draws.
constexpr DrawListRange c_plainLists{.first = 0, .count = MEOW2_DRAW_LIST_COUNT};
constexpr DrawListRange c_allLists{.first = 0, .count = MEOW2_DRAW_LIST_SLOTS};
constexpr DrawListRange c_coatedLists{.first = MEOW2_DRAW_LIST_COATED, .count = MEOW2_DRAW_LIST_COUNT};

/// @brief Whether a colour gives no light.
bool isBlack(const Math::Color& color)
{
    return color.r <= 0.0F && color.g <= 0.0F && color.b <= 0.0F;
}

/// @brief Whether a material has a MaterialGlow.
bool hasGlow(const MaterialDesc& material)
{
    return !isBlack(material.edgeColor) || !isBlack(material.gridColor);
}

/// @brief Whether a material has a MaterialCoating: anything that isn't what every plain material has.
bool isCoated(const MaterialDesc& material)
{
    const auto white = [](const Math::Color& color)
    {
        return color.r == 1.0F && color.g == 1.0F && color.b == 1.0F;
    };
    const bool plainReflections = material.specular == 1.0F && material.specularTexture.texture < 0 &&
                                  white(material.specularColor) && material.specularColorTexture.texture < 0 &&
                                  material.ior == 1.5F;
    return material.clearCoat > 0.0F || !isBlack(material.sheenColor) || !plainReflections;
}

/// @brief Whether light passes through a material: glass, liquids.
bool isGlass(const MaterialDesc& material)
{
    return material.transmission > 0.0F;
}

/// @brief Whether a material is drawn after everything opaque.
bool drawsBlended(const MaterialDesc& material)
{
    return material.blend || isGlass(material);
}

/// @brief Where a frustum's side planes meet: the camera of a perspective frustum, the origin of the meshlets' cone
///        test. It's taken from the frustum rather than the camera, so frozen culling freezes this point too.
/// @param frustum The frustum.
/// @return The point; empty for an orthographic frustum, whose sides are parallel.
std::optional<Math::Vec3> frustumApex(const Math::Frustum& frustum)
{
    using namespace DirectX;
    // The left, right and bottom planes: n · p + d = 0 for each, solved with Cramer's rule.
    const XMVECTOR n0 = XMVectorSet(frustum.planes[0].x, frustum.planes[0].y, frustum.planes[0].z, 0.0F);
    const XMVECTOR n1 = XMVectorSet(frustum.planes[1].x, frustum.planes[1].y, frustum.planes[1].z, 0.0F);
    const XMVECTOR n2 = XMVectorSet(frustum.planes[2].x, frustum.planes[2].y, frustum.planes[2].z, 0.0F);
    const XMVECTOR n1n2 = XMVector3Cross(n1, n2);
    const float determinant = XMVectorGetX(XMVector3Dot(n0, n1n2));
    if (std::abs(determinant) < 1e-5F)
    {
        return std::nullopt;
    }
    const XMVECTOR sum = XMVectorAdd(XMVectorAdd(XMVectorScale(n1n2, -frustum.planes[0].w),
                                                 XMVectorScale(XMVector3Cross(n2, n0), -frustum.planes[1].w)),
                                     XMVectorScale(XMVector3Cross(n0, n1), -frustum.planes[2].w));
    Math::Vec3 apex;
    XMStoreFloat3(&apex, XMVectorScale(sum, 1.0F / determinant));
    return apex;
}

/// @brief The RHI format of a cooked texture.
Rhi::RhiFormat rhiFormat(Assets::CookedFormat format)
{
    switch (format)
    {
        case Assets::CookedFormat::Rgba8Unorm:
            return Rhi::RhiFormat::Rgba8Unorm;
        case Assets::CookedFormat::Rgba8Srgb:
            return Rhi::RhiFormat::Rgba8Srgb;
        case Assets::CookedFormat::Bc7Unorm:
            return Rhi::RhiFormat::Bc7Unorm;
        case Assets::CookedFormat::Bc7Srgb:
            return Rhi::RhiFormat::Bc7Srgb;
        case Assets::CookedFormat::Bc5Unorm:
            return Rhi::RhiFormat::Bc5Unorm;
    }
    return Rhi::RhiFormat::Rgba8Unorm;
}
} // namespace

Shader::PackedVertex packVertex(const VertexAttributes& vertex, const Math::Aabb& bounds)
{
    const Math::QuantizedPosition quantized = Math::quantizePosition(vertex.position, bounds);
    Shader::PackedVertex packed{};
    packed.xy = std::uint32_t{quantized.components[0]} | (std::uint32_t{quantized.components[1]} << 16U);
    // The bitangent's sign fits in z's unused high half.
    packed.z = quantized.components[2] | (vertex.tangent.w < 0.0F ? 0x80000000U : 0U);
    packed.normal = Math::packOctahedral(vertex.normal);
    packed.tangent = Math::packOctahedral(Math::Vec3{vertex.tangent.x, vertex.tangent.y, vertex.tangent.z});
    packed.uv = std::uint32_t{Math::toHalf(vertex.uv.x)} | (std::uint32_t{Math::toHalf(vertex.uv.y)} << 16U);
    packed.color = std::uint32_t{Math::packUnorm8(vertex.color.r)} |
                   (std::uint32_t{Math::packUnorm8(vertex.color.g)} << 8U) |
                   (std::uint32_t{Math::packUnorm8(vertex.color.b)} << 16U) |
                   (std::uint32_t{Math::packUnorm8(vertex.color.a)} << 24U);
    return packed;
}

MeshData makeMesh(const MeshArrays& arrays, const Math::Aabb& bounds)
{
    const std::size_t count = arrays.positions.size();
    MEOW2_ASSERT(arrays.normals.size() == count && arrays.uvs.size() == count &&
                     (arrays.tangents.empty() || arrays.tangents.size() == count) &&
                     (arrays.colors.empty() || arrays.colors.size() == count),
                 "Every vertex array needs one element per position");
    MeshData mesh;
    mesh.bounds = bounds;
    mesh.vertices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        VertexAttributes vertex;
        vertex.position = arrays.positions[i];
        vertex.normal = arrays.normals[i];
        vertex.uv = arrays.uvs[i];
        if (!arrays.tangents.empty())
        {
            vertex.tangent = arrays.tangents[i];
        }
        if (!arrays.colors.empty())
        {
            vertex.color = arrays.colors[i];
        }
        mesh.vertices.push_back(packVertex(vertex, bounds));
    }
    mesh.indices.assign(arrays.indices.begin(), arrays.indices.end());
    return mesh;
}

MeshData makeCube()
{
    MeshData mesh;
    mesh.bounds = {.center = {0.0F, 0.0F, 0.0F}, .extents = {0.5F, 0.5F, 0.5F}};
    // Each face: its normal, and two axes across it, chosen so the corners below run clockwise seen from outside.
    struct Face
    {
        Math::Vec3 normal;
        Math::Vec3 u;
        Math::Vec3 v;
    };
    constexpr float c_half = 0.5F;
    const std::array<Face, 6> faces{Face{{1, 0, 0}, {0, 0, 1}, {0, 1, 0}},  Face{{-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
                                    Face{{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},  Face{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
                                    Face{{0, 0, 1}, {-1, 0, 0}, {0, 1, 0}}, Face{{0, 0, -1}, {1, 0, 0}, {0, 1, 0}}};
    for (const Face& face : faces)
    {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const auto& [a, b] :
             {std::pair{-1.0F, -1.0F}, std::pair{-1.0F, 1.0F}, std::pair{1.0F, 1.0F}, std::pair{1.0F, -1.0F}})
        {
            const Math::Vec3 position{(face.normal.x + face.u.x * a + face.v.x * b) * c_half,
                                      (face.normal.y + face.u.y * a + face.v.y * b) * c_half,
                                      (face.normal.z + face.u.z * a + face.v.z * b) * c_half};
            // U runs along face.u and V against face.v, so the bitangent (towards decreasing V) is face.v.
            VertexAttributes vertex;
            vertex.position = position;
            vertex.normal = face.normal;
            vertex.uv = Math::Vec2{(a + 1.0F) * 0.5F, (1.0F - b) * 0.5F};
            const DirectX::XMVECTOR crossed = DirectX::XMVector3Cross(Math::load(face.normal), Math::load(face.u));
            const float sign =
                DirectX::XMVectorGetX(DirectX::XMVector3Dot(crossed, Math::load(face.v))) < 0.0F ? -1.0F : 1.0F;
            vertex.tangent = Math::Vec4{face.u.x, face.u.y, face.u.z, sign};
            mesh.vertices.push_back(packVertex(vertex, mesh.bounds));
        }
        for (const std::uint32_t index : {0U, 1U, 2U, 0U, 2U, 3U})
        {
            mesh.indices.push_back(base + index);
        }
    }
    return mesh;
}

GpuScene::GpuScene(RenderDevice& device, PipelineLibrary& pipelines, const GpuSceneDesc& desc)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_desc(desc)
{
}

Result<std::unique_ptr<GpuScene>> GpuScene::create(RenderDevice& device, PipelineLibrary& pipelines,
                                                   const GpuSceneDesc& desc)
{
    MEOW2_ASSERT(desc.instanceCapacity > 0, "A scene needs room for instances");
    auto scene = std::make_unique<GpuScene>(device, pipelines, desc);
    if (Result<void> made = scene->createBuffers(device.device()); !made)
    {
        return Unexpected<Error>{made.error()};
    }
    if (Result<ViewId> main = scene->addView(); !main)
    {
        return Unexpected<Error>{main.error()};
    }

    Result<PipelineId> cull =
        pipelines.add(ComputePipelineRequest{.shader = desc.shader, .entry = "csCull", .name = "Cull"});
    if (!cull)
    {
        return Unexpected<Error>{cull.error()};
    }
    scene->m_cullPipeline = *cull;
    Result<PipelineId> deform =
        pipelines.add(ComputePipelineRequest{.shader = desc.shader, .entry = "csDeform", .name = "Deform meshes"});
    if (!deform)
    {
        return Unexpected<Error>{deform.error()};
    }
    scene->m_deformPipeline = *deform;
    Result<PipelineId> scatter =
        pipelines.add(ComputePipelineRequest{.shader = desc.shader, .entry = "csScatter", .name = "Update instances"});
    if (!scatter)
    {
        return Unexpected<Error>{scatter.error()};
    }
    scene->m_scatterPipeline = *scatter;
    Result<PipelineId> swarm =
        pipelines.add(ComputePipelineRequest{.shader = desc.shader, .entry = "csPlaceSwarm", .name = "Place swarms"});
    if (!swarm)
    {
        return Unexpected<Error>{swarm.error()};
    }
    scene->m_swarmPipeline = *swarm;
    Result<PipelineId> cullLights =
        pipelines.add(ComputePipelineRequest{.shader = desc.shader, .entry = "csCullLights", .name = "Cull lights"});
    if (!cullLights)
    {
        return Unexpected<Error>{cullLights.error()};
    }
    scene->m_cullLightsPipeline = *cullLights;
    if (desc.occlusionShader.isValid())
    {
        Result<PipelineId> pyramid = pipelines.add(
            ComputePipelineRequest{.shader = desc.occlusionShader, .entry = "csBuild", .name = "Depth pyramid"});
        if (!pyramid)
        {
            return Unexpected<Error>{pyramid.error()};
        }
        scene->m_pyramidPipeline = *pyramid;
    }
    // One pipeline per draw list: they differ only in which side is culled (see MEOW2_DRAW_LIST_*).
    for (std::uint32_t list = 0; list < MEOW2_DRAW_LIST_COUNT; ++list)
    {
        Result<PipelineId> draw =
            pipelines.add(GraphicsPipelineRequest{.shader = desc.shader,
                                                  .colorFormat = desc.colorFormat,
                                                  .depthFormat = Rhi::RhiFormat::D32Float,
                                                  .cull = c_lists[list].first,
                                                  .multisampled = true,
                                                  .name = std::format("Draw {}", c_lists[list].second)});
        if (!draw)
        {
            return Unexpected<Error>{draw.error()};
        }
        scene->m_drawPipelines[list] = *draw;
    }
    // The meshlet path: the same lists through task and mesh shaders, and the pass that sizes their dispatches.
    if (device.device().adapter().meshShaders)
    {
        Result<PipelineId> taskArgs = pipelines.add(
            ComputePipelineRequest{.shader = desc.shader, .entry = "csTaskArgs", .name = "Task arguments"});
        if (!taskArgs)
        {
            return Unexpected<Error>{taskArgs.error()};
        }
        scene->m_taskArgsPipeline = *taskArgs;
        for (std::uint32_t list = 0; list < MEOW2_DRAW_LIST_COUNT; ++list)
        {
            Result<PipelineId> draw =
                pipelines.add(GraphicsPipelineRequest{.shader = desc.shader,
                                                      .taskEntry = "asMain",
                                                      .meshEntry = "msMain",
                                                      .colorFormat = desc.colorFormat,
                                                      .depthFormat = Rhi::RhiFormat::D32Float,
                                                      .cull = c_lists[list].first,
                                                      .multisampled = true,
                                                      .name = std::format("Draw {} (meshlets)", c_lists[list].second)});
            if (!draw)
            {
                return Unexpected<Error>{draw.error()};
            }
            scene->m_meshPipelines[list] = *draw;
        }
    }
    // Blended surfaces test depth but don't write it, so what's behind them stays visible through later ones. Both
    // sides are drawn: a sorted transparent surface rarely gains from culling, and it keeps mirrored ones right.
    Result<PipelineId> blend = pipelines.add(GraphicsPipelineRequest{.shader = desc.shader,
                                                                     .vertexEntry = "vsBlend",
                                                                     .colorFormat = desc.colorFormat,
                                                                     .depthFormat = Rhi::RhiFormat::D32Float,
                                                                     .depthWrite = false,
                                                                     .cull = Rhi::CullMode::None,
                                                                     .blend = Rhi::BlendMode::Alpha,
                                                                     .multisampled = true,
                                                                     .name = "Draw blended instances"});
    if (!blend)
    {
        return Unexpected<Error>{blend.error()};
    }
    scene->m_blendPipeline = *blend;

    // The deferred path: the same draw lists writing the G-buffer (GBUFFER = 1), and the pass that lights it.
    if (desc.deferredShader.isValid())
    {
        Result<DrawPipelines> gBuffer = scene->makeDrawPipelines(
            {.options = {{"GBUFFER", "1"}},
             .colorFormat = c_gBufferFormats[0],
             .extraColorFormats = {c_gBufferFormats[1], c_gBufferFormats[2], c_gBufferFormats[3], c_gBufferFormats[4]},
             .blended = false,
             .name = "G-buffer"});
        if (!gBuffer)
        {
            return Unexpected<Error>{gBuffer.error()};
        }
        scene->m_gBufferPipelines = *gBuffer;
        // Coated materials are shaded again after the lighting pass, only where they're what the G-buffer pass left in
        // front: the depth test passes at the same depth, and nothing is written to it.
        Result<DrawPipelines> coated =
            scene->makeDrawPipelines({.depthWrite = false, .blended = false, .name = "Coated"});
        if (!coated)
        {
            return Unexpected<Error>{coated.error()};
        }
        scene->m_coatedPipelines = *coated;
        Result<PipelineId> lighting = pipelines.add(GraphicsPipelineRequest{.shader = desc.deferredShader,
                                                                            .vertexEntry = "vsFullscreen",
                                                                            .pixelEntry = "psLighting",
                                                                            .colorFormat = desc.colorFormat,
                                                                            .depthFormat = Rhi::RhiFormat::Unknown,
                                                                            .depthWrite = false,
                                                                            .name = "Deferred lighting"});
        if (!lighting)
        {
            return Unexpected<Error>{lighting.error()};
        }
        scene->m_lightingPipeline = *lighting;
    }

    // The sun's shadow: the same draw lists, depth only (no colour target), cutting out alpha-masked materials; the
    // indirect path only. And the pass that copies a cascade's cached static map into its map each frame.
    if (desc.shadowShader.isValid())
    {
        Result<DrawPipelines> shadows = scene->makeDrawPipelines({.meshlets = false,
                                                                  .colorFormat = Rhi::RhiFormat::Unknown,
                                                                  .blended = false,
                                                                  .pixelEntry = "psShadow",
                                                                  .name = "Shadow casters"});
        if (!shadows)
        {
            return Unexpected<Error>{shadows.error()};
        }
        scene->m_shadowPipelines = *shadows;
        Result<PipelineId> copy = pipelines.add(GraphicsPipelineRequest{.shader = desc.shadowShader,
                                                                        .vertexEntry = "vsFullscreen",
                                                                        .pixelEntry = "psCopyDepth",
                                                                        .colorFormat = Rhi::RhiFormat::Unknown,
                                                                        .depthFormat = Rhi::RhiFormat::D32Float,
                                                                        .depthTest = false,
                                                                        .name = "Shadow map copy"});
        if (!copy)
        {
            return Unexpected<Error>{copy.error()};
        }
        scene->m_copyDepthPipeline = *copy;
    }

    if (Result<void> made = scene->createRayPipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }

    if (Result<void> made = scene->createScreenSpacePipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }

    if (Result<void> made = scene->createResolvePipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }
    if (Result<void> made = scene->createFogPipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }

    if (Result<void> made = scene->createGlassPipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }

    if (Result<void> made = scene->createProbePipelines(); !made)
    {
        return Unexpected<Error>{made.error()};
    }

    // Registered after the pipeline library, so its pipelines are back before the scene restores.
    GpuScene* const self = scene.get();
    scene->m_deviceUser = device.addUser(
        "GpuScene", [self](Rhi::IRhiDevice& old) { self->destroyBuffers(old); },
        [self](Rhi::IRhiDevice& fresh) -> Result<void>
        {
            if (Result<void> made = self->restoreBuffers(fresh); !made)
            {
                self->destroyBuffers(fresh); // a failed restore isn't released
                return made;
            }
            return {};
        });
    return scene;
}

GpuScene::~GpuScene()
{
    if (m_device.hasDevice())
    {
        destroyBuffers(m_device.device());
    }
}

namespace
{
/// @brief Makes a buffer, or returns the error.
Result<void> makeBuffer(Rhi::IRhiDevice& device, Rhi::BufferHandle& out, std::uint64_t size, Rhi::RhiMemory memory,
                        const char* name)
{
    Result<Rhi::BufferHandle> buffer =
        device.createBuffer({.size = size, .memory = memory, .tag = Memory::MemTag::Renderer, .name = name});
    if (!buffer)
    {
        return Unexpected<Error>{buffer.error()};
    }
    out = *buffer;
    return {};
}
} // namespace

Result<void> GpuScene::createBuffers(Rhi::IRhiDevice& device)
{
    const std::uint64_t capacity = m_desc.instanceCapacity;
    for (Result<void> made :
         {makeBuffer(device, m_transformBuffer, capacity * sizeof(Shader::InstanceTransform), Rhi::RhiMemory::GpuOnly,
                     "Instance transforms"),
          makeBuffer(device, m_infoBuffer, capacity * sizeof(Shader::InstanceInfo), Rhi::RhiMemory::GpuOnly,
                     "Instance infos"),
          makeBuffer(device, m_meshBuffer, std::uint64_t{c_maxMeshes} * sizeof(Shader::MeshDraw),
                     Rhi::RhiMemory::Upload, "Meshes"),
          makeBuffer(device, m_materialBuffer,
                     std::uint64_t{c_maxMaterials} * (sizeof(Shader::MaterialData) + sizeof(Shader::MaterialCoating) +
                                                      sizeof(Shader::MaterialGlass) + sizeof(Shader::MaterialGlow)),
                     Rhi::RhiMemory::Upload, "Materials")})
    {
        if (!made)
        {
            return made;
        }
    }
    m_transformState = Rhi::ResourceState::Undefined;
    m_infoState = Rhi::ResourceState::Undefined;
    // Depths can't be blended, so the shadow maps are gathered four texels at a time and compared in the shader.
    Result<Rhi::SamplerHandle> sampler = device.createSampler({.filter = Rhi::SamplerFilter::Nearest,
                                                               .addressU = Rhi::SamplerAddress::Clamp,
                                                               .addressV = Rhi::SamplerAddress::Clamp,
                                                               .name = "Shadow maps"});
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_shadowSampler = *sampler;
    return {};
}

Result<void> GpuScene::createViewBuffers(Rhi::IRhiDevice& device, View& view)
{
    const std::uint64_t capacity = m_desc.instanceCapacity;
    view.taskCapacity = m_taskItemsNeeded;
    for (Result<void> made :
         {// Every list has room for every instance: an instance lands in exactly one, but which isn't known up front.
          makeBuffer(device, view.drawBuffer, capacity * c_viewLists * sizeof(Shader::IndirectDraw),
                     Rhi::RhiMemory::GpuOnly, "Draws"),
          makeBuffer(device, view.countBuffer, c_viewLists * sizeof(std::uint32_t), Rhi::RhiMemory::GpuOnly,
                     "Draw counts"),
          // The sun's shadow passes cull into their own lists, reused cascade after cascade.
          makeBuffer(device, view.shadowDrawBuffer, capacity * MEOW2_DRAW_LIST_COUNT * sizeof(Shader::IndirectDraw),
                     Rhi::RhiMemory::GpuOnly, "Shadow draws"),
          makeBuffer(device, view.shadowCountBuffer, MEOW2_DRAW_LIST_COUNT * sizeof(std::uint32_t),
                     Rhi::RhiMemory::GpuOnly, "Shadow draw counts"),
          // The meshlet path's: made on every GPU (they're small), used only with mesh shaders.
          makeBuffer(device, view.taskBuffer, std::uint64_t{view.taskCapacity} * c_viewLists * sizeof(Shader::TaskItem),
                     Rhi::RhiMemory::GpuOnly, "Task items"),
          makeBuffer(device, view.taskCountBuffer, MEOW2_TASK_COUNT_SIZE * sizeof(std::uint32_t),
                     Rhi::RhiMemory::GpuOnly, "Meshlet counts"),
          makeBuffer(device, view.taskArgsBuffer, std::uint64_t{c_viewLists} * c_taskArgBytes, Rhi::RhiMemory::GpuOnly,
                     "Task arguments")})
    {
        if (!made)
        {
            return made;
        }
    }
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        for (Result<void> made :
             {makeBuffer(device, view.frameBuffers[slot], sizeof(Shader::FrameConstants), Rhi::RhiMemory::Upload,
                         "Frame constants"),
              makeBuffer(device, view.cullBuffers[slot], MEOW2_CULL_RECORD_COUNT * sizeof(Shader::CullConstants),
                         Rhi::RhiMemory::Upload, "Cull constants"),
              makeBuffer(device, view.countReadback[slot], MEOW2_TASK_COUNT_SIZE * sizeof(std::uint32_t),
                         Rhi::RhiMemory::Readback, "Meshlet counts readback"),
              makeBuffer(device, view.deferredInputs[slot], sizeof(Shader::DeferredInputs), Rhi::RhiMemory::Upload,
                         "Deferred inputs"),
              // The sun's shadow: its constants, a cull record per cascade and caster set.
              makeBuffer(device, view.shadowConstantBuffers[slot], sizeof(Shader::ShadowConstants),
                         Rhi::RhiMemory::Upload, "Shadow constants"),
              makeBuffer(device, view.lightBuffers[slot], MEOW2_LIGHT_FOG_OFFSET + MEOW2_MAX_LIGHTS * sizeof(float),
                         Rhi::RhiMemory::Upload, "Lights"),
              makeBuffer(device, view.shadowCullBuffers[slot], sizeof(Shader::CullConstants) * 2 * c_maxShadowCascades,
                         Rhi::RhiMemory::Upload, "Shadow cull constants")})
        {
            if (!made)
            {
                return made;
            }
        }
        // The casters' frame constants, per cascade.
        for (Rhi::BufferHandle& buffer : view.shadowFrameBuffers[slot])
        {
            if (Result<void> made = makeBuffer(device, buffer, sizeof(Shader::FrameConstants), Rhi::RhiMemory::Upload,
                                               "Shadow frame constants");
                !made)
            {
                return made;
            }
        }
    }
    return {};
}

void GpuScene::destroyViewBuffers(Rhi::IRhiDevice& device, View& view)
{
    // Unset handles are ignored, so this also cleans up after a creation that stopped halfway. The device keeps
    // everything until the GPU is done with it (deferred destruction).
    for (Rhi::BufferHandle* buffer :
         {&view.drawBuffer, &view.countBuffer, &view.taskBuffer, &view.taskCountBuffer, &view.taskArgsBuffer,
          &view.shadowDrawBuffer, &view.shadowCountBuffer, &view.lightTileBuffer})
    {
        device.destroy(*buffer);
        *buffer = {};
    }
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        for (Rhi::BufferHandle* buffer :
             {&view.frameBuffers[slot], &view.cullBuffers[slot], &view.countReadback[slot], &view.deferredInputs[slot],
              &view.shadowConstantBuffers[slot], &view.shadowCullBuffers[slot], &view.lightBuffers[slot]})
        {
            device.destroy(*buffer);
            *buffer = {};
        }
        for (Rhi::BufferHandle& buffer : view.shadowFrameBuffers[slot])
        {
            device.destroy(buffer);
            buffer = {};
        }
        view.slotReadsBack[slot] = false;
        view.slotOccluded[slot] = false;
    }
    // The G-buffer is made again at the next deferred frame, at the targets' size.
    for (Rhi::TextureHandle& texture : view.gBuffer)
    {
        device.destroy(texture);
        texture = {};
    }
    view.gBufferWidth = 0;
    view.gBufferHeight = 0;
    view.gBufferStates.fill(Rhi::ResourceState::Undefined);
    // The shadow maps are made again at the next frame with shadows, and every cache drawn again.
    for (std::size_t i = 0; i < c_maxShadowCascades; ++i)
    {
        device.destroy(view.staticMaps[i]);
        device.destroy(view.shadowMaps[i]);
        view.staticMaps[i] = {};
        view.shadowMaps[i] = {};
        view.staticStates[i] = Rhi::ResourceState::Undefined;
        view.shadowStates[i] = Rhi::ResourceState::Undefined;
    }
    view.shadowMapResolution = 0;
    view.shadowMapCount = 0;
    view.staticShadowDirty = ~0U;
    view.frameShadows = false;
    view.lightTileBytes = 0;
    view.frameLights = false;
    destroyLightShadows(device, view.lightShadows); // made again when a light needs them
    destroyRayShadows(device, view.rays);           // likewise
    destroyScreenSpace(device, view.screen);        // likewise
    destroySamples(device, view.multisampled);      // likewise
    destroyGlass(device, view.glass);               // likewise
    destroyFog(device, view.fog);                   // likewise
    destroyProbes(device, view.probes);             // made again, and filled again, when bounced light is on
    destroyOcclusion(device, view.occlusion);
    // The new buffers and the next depth target start with no contents.
    for (Rhi::ResourceState* state :
         {&view.drawState, &view.countState, &view.depthState, &view.taskState, &view.taskCountState,
          &view.taskArgsState, &view.shadowDrawState, &view.shadowCountState, &view.lightTileState})
    {
        *state = Rhi::ResourceState::Undefined;
    }
    view.lastDepth = {};
    view.taskCapacity = 0;
}

Result<ViewId> GpuScene::addView()
{
    auto view = std::make_unique<View>();
    if (Result<void> made = createViewBuffers(m_device.device(), *view); !made)
    {
        destroyViewBuffers(m_device.device(), *view);
        return Unexpected<Error>{made.error()};
    }
    // A removed view's id is reused, so ids stay small.
    for (ViewId id = 1; id < m_views.size(); ++id)
    {
        if (!m_views[id])
        {
            m_views[id] = std::move(view);
            return id;
        }
    }
    m_views.push_back(std::move(view));
    return static_cast<ViewId>(m_views.size() - 1);
}

void GpuScene::removeView(ViewId id)
{
    MEOW2_ASSERT(id != c_mainView, "The main view stays as long as the scene");
    if (id < m_views.size() && m_views[id])
    {
        destroyViewBuffers(m_device.device(), *m_views[id]);
        m_views[id].reset();
    }
}

std::uint32_t GpuScene::viewCount() const
{
    return static_cast<std::uint32_t>(std::ranges::count_if(m_views, [](const auto& view) { return view != nullptr; }));
}

GpuScene::View& GpuScene::view(ViewId id)
{
    MEOW2_ASSERT(id < m_views.size() && m_views[id], "No such view");
    return *m_views[id];
}

const GpuScene::View& GpuScene::view(ViewId id) const
{
    MEOW2_ASSERT(id < m_views.size() && m_views[id], "No such view");
    return *m_views[id];
}

bool GpuScene::ensureTaskBuffer(Rhi::IRhiDevice& device, View& view)
{
    if (view.taskCapacity >= m_taskItemsNeeded && view.taskBuffer.isSet())
    {
        return true;
    }
    device.destroy(view.taskBuffer); // deferred until the GPU is done with it
    view.taskBuffer = {};
    view.taskCapacity = 0;
    Result<Rhi::BufferHandle> buffer =
        device.createBuffer({.size = std::uint64_t{m_taskItemsNeeded} * c_viewLists * sizeof(Shader::TaskItem),
                             .memory = Rhi::RhiMemory::GpuOnly,
                             .tag = Memory::MemTag::Renderer,
                             .name = "Task items"});
    if (!buffer)
    {
        return false;
    }
    view.taskBuffer = *buffer;
    view.taskCapacity = m_taskItemsNeeded;
    view.taskState = Rhi::ResourceState::Undefined;
    return true;
}

void GpuScene::destroyBuffers(Rhi::IRhiDevice& device)
{
    m_samplesError.clear(); // another device may manage
    // Unset handles are ignored, so this also cleans up after a creation that stopped halfway.
    for (Rhi::BufferHandle* buffer : {&m_transformBuffer, &m_infoBuffer, &m_meshBuffer, &m_materialBuffer})
    {
        device.destroy(*buffer);
        *buffer = {};
    }
    device.destroy(m_shadowSampler);
    m_shadowSampler = {};
    destroyRayScene(device);
    device.destroy(m_screenSampler);
    m_screenSampler = {};
    device.destroy(m_probeSampler);
    m_probeSampler = {};
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        device.destroy(m_swarmBuffers[slot]);
        m_swarmBuffers[slot] = {};
        device.destroy(m_updateBuffers[slot]);
        m_updateBuffers[slot] = {};
        m_updateCapacity[slot] = 0;
    }
    for (const std::unique_ptr<View>& view : m_views)
    {
        if (view)
        {
            destroyViewBuffers(device, *view);
        }
    }
    for (const Rhi::BufferHandle buffer : m_meshResources)
    {
        device.destroy(buffer);
    }
    m_meshResources.clear();
    m_indexBuffers.clear();
    for (auto& [mesh, deformed] : m_deformed)
    {
        device.destroy(deformed.vertices);
        deformed.vertices = {};
    }
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        device.destroy(m_deformInputs[slot]);
        m_deformInputs[slot] = {};
        m_deformCapacity[slot] = 0;
    }
    for (TextureRecord& record : m_textures)
    {
        device.destroy(record.texture);
        device.destroy(record.staging);
        record.texture = {};
        record.staging = {};
    }
    m_pendingTextures.clear();
    for (const Rhi::BufferHandle buffer : m_spentStaging)
    {
        device.destroy(buffer);
    }
    m_spentStaging.clear();
    for (SamplerRecord& record : m_samplers)
    {
        device.destroy(record.sampler);
        record.sampler = {};
    }
    m_transformState = Rhi::ResourceState::Undefined;
    m_infoState = Rhi::ResourceState::Undefined;
    m_swarmsMoved = true; // the next device's buffers hold nothing yet
}

Result<void> GpuScene::restoreBuffers(Rhi::IRhiDevice& device)
{
    if (Result<void> made = createBuffers(device); !made)
    {
        return made;
    }
    for (const std::unique_ptr<View>& view : m_views)
    {
        if (view)
        {
            if (Result<void> made = createViewBuffers(device, *view); !made)
            {
                return made;
            }
        }
    }
    // Mesh records hold heap indices, which are different on the new device: upload every mesh again.
    // A deformed copy comes after its source, whose record it starts from.
    for (std::uint32_t mesh = 0; mesh < m_meshes.size(); ++mesh)
    {
        const auto deformed = m_deformed.find(mesh);
        if (Result<void> uploaded = deformed != m_deformed.end() ? uploadDeformed(device, mesh, deformed->second)
                                                                 : uploadMesh(device, m_meshes[mesh], mesh);
            !uploaded)
        {
            return uploaded;
        }
    }
    // The new instance buffers start empty: every slot, free ones too, is uploaded by the next frame. The GPU's
    // "previous" transform starts equal to the current one, as for a new instance.
    m_dirty.clear();
    for (std::uint32_t slot = 0; slot < m_instances.size(); ++slot)
    {
        m_instances[slot].dirty = true;
        m_instances[slot].settling = false;
        m_instances[slot].previous = m_instances[slot].desc.world;
        m_dirty.push_back(slot);
    }
    for (SamplerRecord& record : m_samplers)
    {
        Result<Rhi::SamplerHandle> sampler = device.createSampler(record.desc);
        if (!sampler)
        {
            return Unexpected<Error>{sampler.error()};
        }
        record.sampler = *sampler;
    }
    // Textures are copied again by the next frame; material records name their new heap indices.
    for (std::uint32_t texture = 0; texture < m_textures.size(); ++texture)
    {
        if (Result<void> made = createTexture(device, texture); !made)
        {
            return made;
        }
    }
    for (std::uint32_t material = 0; material < m_materials.size(); ++material)
    {
        writeMaterial(device, material);
    }
    return {};
}

namespace
{
/// @brief How many meshlets the full mesh has; its simpler levels' follow them.
std::uint32_t fullMeshlets(const MeshData& mesh)
{
    return mesh.levels.empty() ? static_cast<std::uint32_t>(mesh.meshlets.size()) : mesh.levels.front().firstMeshlet;
}
} // namespace

Result<void> GpuScene::uploadMesh(Rhi::IRhiDevice& device, const MeshData& mesh, std::uint32_t index)
{
    // One upload buffer per array, copied in and named in the mesh's record. An empty array gets no buffer (heap index
    // 0): a mesh without triangles has no meshlets, so nothing reads it.
    Rhi::BufferHandle made;
    const auto upload = [&](std::span<const std::byte> bytes, const char* name) -> Result<std::uint32_t>
    {
        made = {};
        if (bytes.empty())
        {
            return Rhi::c_invalidBindlessIndex;
        }
        Result<Rhi::BufferHandle> buffer = device.createBuffer(
            {.size = bytes.size(), .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = name});
        if (!buffer)
        {
            return Unexpected<Error>{buffer.error()};
        }
        m_meshResources.push_back(*buffer);
        made = *buffer;
        std::memcpy(device.mappedMemory(*buffer).data(), bytes.data(), bytes.size());
        return device.bindlessIndex(*buffer);
    };
    Shader::MeshDraw draw{};
    // The levels' indices follow the full mesh's.
    std::vector<std::uint32_t> indices = mesh.indices;
    const std::array<Shader::uint4*, MEOW2_MESH_LEVELS> levels{&draw.level0, &draw.level1, &draw.level2};
    const std::array<float*, MEOW2_MESH_LEVELS> errors{&draw.levelErrors.x, &draw.levelErrors.y, &draw.levelErrors.z};
    draw.levelCount = static_cast<std::uint32_t>(std::min(mesh.levels.size(), levels.size()));
    for (std::size_t i = 0; i < draw.levelCount; ++i)
    {
        const MeshLevel& level = mesh.levels[i];
        *levels[i] = {static_cast<std::uint32_t>(indices.size()), static_cast<std::uint32_t>(level.indices.size()),
                      level.firstMeshlet, level.meshletCount};
        *errors[i] = level.error;
        indices.insert(indices.end(), level.indices.begin(), level.indices.end());
    }
    const std::array<std::tuple<std::span<const std::byte>, const char*, std::uint32_t*>, 5> arrays{
        std::tuple{std::as_bytes(std::span{mesh.vertices}), "Mesh vertices", &draw.vertexBuffer},
        std::tuple{std::as_bytes(std::span{indices}), "Mesh indices", &draw.indexBuffer},
        std::tuple{std::as_bytes(std::span{mesh.meshlets}), "Meshlets", &draw.meshletBuffer},
        std::tuple{std::as_bytes(std::span{mesh.meshletVertices}), "Meshlet vertices", &draw.meshletVertexBuffer},
        std::tuple{std::as_bytes(std::span{mesh.meshletTriangles}), "Meshlet triangles", &draw.meshletTriangleBuffer}};
    for (const auto& [bytes, name, heapIndex] : arrays)
    {
        Result<std::uint32_t> uploaded = upload(bytes, name);
        if (!uploaded)
        {
            return Unexpected<Error>{uploaded.error()};
        }
        *heapIndex = *uploaded;
        if (heapIndex == &draw.indexBuffer)
        {
            m_indexBuffers.resize(std::max<std::size_t>(m_indexBuffers.size(), std::size_t{index} + 1));
            m_indexBuffers[index] = made; // ray tracing builds from it
        }
    }
    if (const auto source = m_deformSources.find(index); source != m_deformSources.end())
    {
        std::vector<Shader::MorphDelta> morphs; // one target after another
        for (const std::vector<Shader::MorphDelta>& target : mesh.morphs)
        {
            morphs.insert(morphs.end(), target.begin(), target.end());
        }
        Result<std::uint32_t> influences = upload(std::as_bytes(std::span{mesh.influences}), "Mesh influences");
        Result<std::uint32_t> deltas = influences ? upload(std::as_bytes(std::span{morphs}), "Mesh morph targets")
                                                  : Result<std::uint32_t>{Unexpected<Error>{influences.error()}};
        if (!deltas)
        {
            return Unexpected<Error>{deltas.error()};
        }
        source->second.influences = *influences;
        source->second.morphs = *deltas;
    }

    const Math::Vec3& extents = mesh.bounds.extents;
    draw.meshletCount = fullMeshlets(mesh);
    draw.firstIndex = 0;
    draw.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    draw.boundsCenter = {mesh.bounds.center.x, mesh.bounds.center.y, mesh.bounds.center.z,
                         std::sqrt(extents.x * extents.x + extents.y * extents.y + extents.z * extents.z)};
    draw.boundsExtents = {extents.x, extents.y, extents.z, 0.0F};
    writeMeshDraw(device, index, draw);
    return {};
}

void GpuScene::writeMeshDraw(Rhi::IRhiDevice& device, std::uint32_t mesh, const Shader::MeshDraw& draw)
{
    m_meshDraws.resize(std::max<std::size_t>(m_meshDraws.size(), std::size_t{mesh} + 1));
    m_meshDraws[mesh] = draw;
    std::memcpy(device.mappedMemory(m_meshBuffer).data() + std::size_t{mesh} * sizeof(draw), &draw, sizeof(draw));
}

Result<void> GpuScene::createTexture(Rhi::IRhiDevice& device, std::uint32_t index)
{
    TextureRecord& record = m_textures[index];
    const Assets::CookedMip& top = record.cooked.mips.front();
    Result<Rhi::TextureHandle> texture =
        device.createTexture({.width = top.width,
                              .height = top.height,
                              .format = rhiFormat(record.cooked.format),
                              .mipLevels = static_cast<std::uint32_t>(record.cooked.mips.size()),
                              .tag = Memory::MemTag::Renderer,
                              .name = record.name});
    if (!texture)
    {
        return Unexpected<Error>{texture.error()};
    }
    record.texture = *texture;
    // Every level goes into one staging buffer, one after another; the upload pass copies each from its offset.
    // Each level's size is a multiple of 16 bytes for block formats (whole blocks), the offset alignment Vulkan asks
    // for; D3D12 copies at any offset with the unrestricted copy pitch the requirements check asks for.
    std::uint64_t bytes = 0;
    for (const Assets::CookedMip& level : record.cooked.mips)
    {
        bytes += level.bytes.size();
    }
    Result<Rhi::BufferHandle> staging = device.createBuffer(
        {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "Texture upload"});
    if (!staging)
    {
        return Unexpected<Error>{staging.error()};
    }
    record.staging = *staging;
    std::byte* const mapped = device.mappedMemory(*staging).data();
    std::uint64_t offset = 0;
    for (const Assets::CookedMip& level : record.cooked.mips)
    {
        std::memcpy(mapped + offset, level.bytes.data(), level.bytes.size());
        offset += level.bytes.size();
    }
    m_pendingTextures.push_back(index);
    return {};
}

Result<std::uint32_t> GpuScene::addTexture(const Assets::Image& image, bool srgb, std::string name)
{
    if (image.width == 0 || image.height == 0 || image.pixels.size() != std::size_t{image.width} * image.height * 4)
    {
        return fail(ErrorCode::InvalidArgument, std::format("Texture '{}' has no pixels", name));
    }
    Result<Assets::CookedTexture> cooked =
        Assets::cookTexture(image, srgb ? Assets::TextureKind::Color : Assets::TextureKind::Data, false);
    if (!cooked)
    {
        return Unexpected<Error>{cooked.error()};
    }
    return addTexture(std::move(*cooked), std::move(name));
}

Result<std::uint32_t> GpuScene::addTexture(Assets::CookedTexture texture, std::string name)
{
    if (texture.mips.empty() || texture.mips.front().width == 0 || texture.mips.front().height == 0)
    {
        return fail(ErrorCode::InvalidArgument, std::format("Texture '{}' has no levels", name));
    }
    const auto index = static_cast<std::uint32_t>(m_textures.size());
    // The levels are kept: a backend switch uploads them again without cooking again.
    m_textures.push_back({.cooked = std::move(texture), .name = std::move(name)});
    if (Result<void> made = createTexture(m_device.device(), index); !made)
    {
        m_device.device().destroy(m_textures.back().texture);
        m_textures.pop_back();
        return Unexpected<Error>{made.error()};
    }
    return index;
}

std::uint32_t GpuScene::textureHeapIndex(std::uint32_t index) const
{
    if (index >= m_textures.size() || !m_device.hasDevice())
    {
        return Rhi::c_invalidBindlessIndex;
    }
    return m_device.device().bindlessIndex(m_textures[index].texture);
}

MaterialDesc missingTextureMaterial(bool doubleSided)
{
    MaterialDesc material;
    material.metallic = 0.0F;
    material.doubleSided = doubleSided;
    material.missingTexture = true;
    return material;
}

void GpuScene::writeMaterial(Rhi::IRhiDevice& device, std::uint32_t index)
{
    const MaterialDesc& material = m_materials[index];
    // Heap indices of a slot's texture and sampler; an index out of range means none (0 = white or a flat normal).
    const auto slot = [&](const MaterialTexture& texture, std::uint32_t& textureIndex, std::uint32_t& samplerIndex)
    {
        const bool hasTexture = texture.texture >= 0 && static_cast<std::size_t>(texture.texture) < m_textures.size();
        textureIndex = hasTexture ? device.bindlessIndex(m_textures[static_cast<std::size_t>(texture.texture)].texture)
                                  : Rhi::c_invalidBindlessIndex;
        const bool hasSampler = texture.sampler >= 0 && static_cast<std::size_t>(texture.sampler) < m_samplers.size();
        samplerIndex = hasSampler ? device.bindlessIndex(m_samplers[static_cast<std::size_t>(texture.sampler)].sampler)
                                  : Rhi::c_defaultSamplerIndex;
    };
    // KHR_texture_transform as two rows of translation × rotation × scale. The rotation's sign is the one Khronos'
    // TextureTransformTest sample checks (its arrows point at the green markers): rows (cos, sin) and (-sin, cos).
    const auto uvRows = [](const MaterialTexture& texture, Shader::float4& row0, Shader::float4& row1)
    {
        const float c = std::cos(texture.uvRotation);
        const float s = std::sin(texture.uvRotation);
        row0 = {c * texture.uvScale.x, s * texture.uvScale.y, texture.uvOffset.x, 0.0F};
        row1 = {-s * texture.uvScale.x, c * texture.uvScale.y, texture.uvOffset.y, 0.0F};
    };
    Shader::MaterialData data{};
    data.baseColorFactor = {material.baseColorFactor.r, material.baseColorFactor.g, material.baseColorFactor.b,
                            material.baseColorFactor.a};
    data.emissiveFactor = {material.emissiveFactor.r, material.emissiveFactor.g, material.emissiveFactor.b,
                           material.occlusionStrength};
    data.parameters = {material.alphaCutoff, material.metallic, material.roughness, material.normalScale};
    slot(material.baseColor, data.baseColorTexture, data.baseColorSampler);
    slot(material.metallicRoughness, data.metallicRoughnessTexture, data.metallicRoughnessSampler);
    slot(material.normal, data.normalTexture, data.normalSampler);
    slot(material.occlusion, data.occlusionTexture, data.occlusionSampler);
    slot(material.emissive, data.emissiveTexture, data.emissiveSampler);
    uvRows(material.baseColor, data.baseColorUv0, data.baseColorUv1);
    uvRows(material.metallicRoughness, data.metallicRoughnessUv0, data.metallicRoughnessUv1);
    uvRows(material.normal, data.normalUv0, data.normalUv1);
    uvRows(material.occlusion, data.occlusionUv0, data.occlusionUv1);
    uvRows(material.emissive, data.emissiveUv0, data.emissiveUv1);
    data.flags = (material.alphaMask ? MEOW2_MATERIAL_ALPHA_MASK : 0U) |
                 (material.doubleSided ? MEOW2_MATERIAL_DOUBLE_SIDED : 0U) |
                 (drawsBlended(material) ? MEOW2_MATERIAL_BLEND : 0U) |
                 (isGlass(material) && !material.blend ? MEOW2_MATERIAL_IGNORE_ALPHA : 0U) |
                 (material.missingTexture ? MEOW2_MATERIAL_MISSING_TEXTURE : 0U);
    std::byte* const mapped = device.mappedMemory(m_materialBuffer).data();
    if (isCoated(material))
    {
        Shader::MaterialCoating coating{};
        coating.sheen = {material.sheenColor.r, material.sheenColor.g, material.sheenColor.b, material.sheenRoughness};
        // What a surface reflects head on follows from how much it bends light (Fresnel's equations, from air).
        const float ratio = (material.ior - 1.0F) / (material.ior + 1.0F);
        const float headOn = ratio * ratio;
        coating.specular = {headOn * material.specularColor.r, headOn * material.specularColor.g,
                            headOn * material.specularColor.b, material.specular};
        coating.coat = {material.clearCoat, material.clearCoatRoughness, material.clearCoatNormalScale, 0.0F};
        slot(material.clearCoatTexture, coating.coatTexture, coating.coatSampler);
        slot(material.clearCoatRoughnessTexture, coating.coatRoughnessTexture, coating.coatRoughnessSampler);
        slot(material.clearCoatNormal, coating.coatNormalTexture, coating.coatNormalSampler);
        slot(material.sheenColorTexture, coating.sheenColorTexture, coating.sheenColorSampler);
        slot(material.sheenRoughnessTexture, coating.sheenRoughnessTexture, coating.sheenRoughnessSampler);
        slot(material.specularTexture, coating.specularTexture, coating.specularSampler);
        slot(material.specularColorTexture, coating.specularColorTexture, coating.specularColorSampler);
        uvRows(material.clearCoatTexture, coating.coatUv0, coating.coatUv1);
        uvRows(material.clearCoatRoughnessTexture, coating.coatRoughnessUv0, coating.coatRoughnessUv1);
        uvRows(material.clearCoatNormal, coating.coatNormalUv0, coating.coatNormalUv1);
        uvRows(material.sheenColorTexture, coating.sheenColorUv0, coating.sheenColorUv1);
        uvRows(material.sheenRoughnessTexture, coating.sheenRoughnessUv0, coating.sheenRoughnessUv1);
        uvRows(material.specularTexture, coating.specularUv0, coating.specularUv1);
        uvRows(material.specularColorTexture, coating.specularColorUv0, coating.specularColorUv1);
        data.coating = c_maxMaterials * static_cast<std::uint32_t>(sizeof(data)) +
                       index * static_cast<std::uint32_t>(sizeof(coating));
        std::memcpy(mapped + data.coating, &coating, sizeof(coating));
    }
    if (isGlass(material))
    {
        Shader::MaterialGlass glass{};
        glass.attenuation = {material.attenuationColor.r, material.attenuationColor.g, material.attenuationColor.b,
                             std::max(material.attenuationDistance, 0.0F)};
        glass.transmission = material.transmission;
        glass.thickness = std::max(material.thickness, 0.0F);
        glass.ior = std::max(material.ior, 1.0F);
        slot(material.transmissionTexture, glass.transmissionTexture, glass.transmissionSampler);
        slot(material.thicknessTexture, glass.thicknessTexture, glass.thicknessSampler);
        uvRows(material.transmissionTexture, glass.transmissionUv0, glass.transmissionUv1);
        uvRows(material.thicknessTexture, glass.thicknessUv0, glass.thicknessUv1);
        data.glass = c_maxMaterials * static_cast<std::uint32_t>(sizeof(data) + sizeof(Shader::MaterialCoating)) +
                     index * static_cast<std::uint32_t>(sizeof(glass));
        std::memcpy(mapped + data.glass, &glass, sizeof(glass));
    }
    if (hasGlow(material))
    {
        Shader::MaterialGlow glow{};
        // The light falls off from the outline as a power of how squarely the surface faces the camera.
        glow.edge = {material.edgeColor.r, material.edgeColor.g, material.edgeColor.b,
                     1.0F / std::clamp(material.edgeWidth, 0.02F, 1.0F)};
        const float size = std::max(material.gridSize, 1e-3F);
        glow.grid = {material.gridColor.r, material.gridColor.g, material.gridColor.b, size};
        glow.gridWidth = std::clamp(material.gridWidth, 0.0F, size);
        const float dark = 1.0F - glow.gridWidth / size;
        glow.gridShare = 1.0F - dark * dark; // two sets of lines cross on a flat side
        data.glow = c_maxMaterials * static_cast<std::uint32_t>(sizeof(data) + sizeof(Shader::MaterialCoating) +
                                                                sizeof(Shader::MaterialGlass)) +
                    index * static_cast<std::uint32_t>(sizeof(glow));
        std::memcpy(mapped + data.glow, &glow, sizeof(glow));
    }
    std::memcpy(mapped + std::size_t{index} * sizeof(data), &data, sizeof(data));
}

Result<std::uint32_t> GpuScene::addSampler(const Rhi::SamplerDesc& desc)
{
    for (std::uint32_t i = 0; i < m_samplers.size(); ++i)
    {
        const Rhi::SamplerDesc& known = m_samplers[i].desc;
        if (known.filter == desc.filter && known.addressU == desc.addressU && known.addressV == desc.addressV &&
            known.maxAnisotropy == desc.maxAnisotropy)
        {
            return i; // glTF files repeat the same few samplers; one heap slot each is enough
        }
    }
    Result<Rhi::SamplerHandle> sampler = m_device.device().createSampler(desc);
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_samplers.push_back({.desc = desc, .sampler = *sampler});
    return static_cast<std::uint32_t>(m_samplers.size() - 1);
}

Result<std::uint32_t> GpuScene::addMaterial(const MaterialDesc& material)
{
    if (m_materials.size() == c_maxMaterials)
    {
        return fail(ErrorCode::OutOfMemory, "Too many materials");
    }
    const auto index = static_cast<std::uint32_t>(m_materials.size());
    m_materials.push_back(material);
    writeMaterial(m_device.device(), index);
    return index;
}

Result<void> GpuScene::setMaterial(std::uint32_t index, const MaterialDesc& material)
{
    if (index >= m_materials.size())
    {
        return fail(ErrorCode::InvalidArgument, std::format("no material {}", index));
    }
    m_materials[index] = material;
    writeMaterial(m_device.device(), index);
    ++m_materialRevision;
    m_derivedStale = true; // blending decides which pass an instance is drawn in
    return {};
}

Result<std::uint32_t> GpuScene::addMesh(const MeshData& mesh)
{
    if (m_meshes.size() == c_maxMeshes)
    {
        return fail(ErrorCode::OutOfMemory, "Too many meshes");
    }
    const auto index = static_cast<std::uint32_t>(m_meshes.size());
    MeshData stored = mesh; // kept for the next device, after a backend switch
    if (stored.meshlets.empty())
    {
        buildMeshlets(stored);
    }
    if (!stored.influences.empty() || !stored.morphs.empty())
    {
        m_deformSources.insert_or_assign(index, makeDeformSource(stored));
    }
    if (Result<void> uploaded = uploadMesh(m_device.device(), stored, index); !uploaded)
    {
        m_deformSources.erase(index);
        return Unexpected<Error>{uploaded.error()};
    }
    m_meshes.push_back(std::move(stored));
    m_derivedStale = true; // instances may already use it: their meshlet needs and bounds change
    return index;
}

namespace
{
/// @brief Whether two descriptions draw the same thing in the same place (the editor's selection aside).
bool sameInstance(const InstanceDesc& a, const InstanceDesc& b)
{
    return a.mesh == b.mesh && a.material == b.material && a.movable == b.movable && a.pose == b.pose &&
           std::memcmp(&a.world, &b.world, sizeof(Math::Mat4)) == 0;
}

/// @brief The 3 × 4 form of a row-vector Mat4 (InstanceTransform's): its columns, the last row's translation in w.
void storeRows(const Math::Mat4& m, Shader::float4& row0, Shader::float4& row1, Shader::float4& row2)
{
    row0 = {m.m[0][0], m.m[1][0], m.m[2][0], m.m[3][0]};
    row1 = {m.m[0][1], m.m[1][1], m.m[2][1], m.m[3][1]};
    row2 = {m.m[0][2], m.m[1][2], m.m[2][2], m.m[3][2]};
}
} // namespace

void GpuScene::storeInstance(std::uint32_t slot, const InstanceDesc& desc)
{
    InstanceRecord& record = m_instances[slot];
    const bool wasFree = (record.flags & MEOW2_INSTANCE_FREE) != 0;
    const bool sameDrawing = !wasFree && sameInstance(record.desc, desc);
    if (sameDrawing && record.desc.selected == desc.selected)
    {
        return; // nothing to upload
    }
    if (wasFree)
    {
        record.previous = desc.world; // a new instance hasn't moved
        ++m_liveInstances;
    }
    if (!sameDrawing)
    {
        // The light around where it was and where it is changes: the probes there start over.
        if (!wasFree)
        {
            noteInstanceChange(record.desc);
        }
        noteInstanceChange(desc);
    }
    // A negative determinant mirrors the mesh, which reverses its triangles' winding on screen.
    const DirectX::XMMATRIX world = DirectX::XMLoadFloat4x4(&desc.world);
    const bool mirrored = DirectX::XMVectorGetX(DirectX::XMMatrixDeterminant(world)) < 0.0F;
    record.desc = desc;
    record.flags = (mirrored ? MEOW2_INSTANCE_MIRRORED : 0U) | (desc.movable ? MEOW2_INSTANCE_MOVABLE : 0U) |
                   (desc.selected ? MEOW2_INSTANCE_SELECTED : 0U);
    if (!record.dirty)
    {
        record.dirty = true;
        m_dirty.push_back(slot);
    }
    if (!sameDrawing)
    {
        m_derivedStale = true; // a selection change alone uploads the flag, nothing derived (cached shadows) goes stale
    }
}

void GpuScene::setInstances(std::span<const InstanceDesc> instances)
{
    MEOW2_ASSERT(instances.size() <= m_desc.instanceCapacity, "More instances than GpuSceneDesc::instanceCapacity");
    const auto count = static_cast<std::uint32_t>(instances.size());
    // Slots past the end go: they're no longer read (culling stops at the last slot), so they need no upload.
    for (std::uint32_t slot = count; slot < m_instances.size(); ++slot)
    {
        if ((m_instances[slot].flags & MEOW2_INSTANCE_FREE) == 0)
        {
            --m_liveInstances;
            noteInstanceChange(m_instances[slot].desc);
        }
    }
    if (count < m_instances.size())
    {
        m_derivedStale = true;
        m_raySceneStale = true; // nothing is uploaded for the slots dropped, yet the ray scene must lose them
    }
    m_instances.resize(count); // new slots start free, so storeInstance() uploads them
    m_freeSlots = {};          // every slot below `count` is in use now
    for (std::uint32_t slot = 0; slot < count; ++slot)
    {
        storeInstance(slot, instances[slot]);
    }
}

Result<std::uint32_t> GpuScene::addInstance(const InstanceDesc& instance)
{
    // The lowest free slot, from a min-heap; entries can be stale (the slot was dropped from the end, or reused by
    // setInstances()), so they're checked as they come out.
    auto slot = static_cast<std::uint32_t>(m_instances.size());
    while (!m_freeSlots.empty())
    {
        const std::uint32_t candidate = m_freeSlots.top();
        m_freeSlots.pop();
        if (candidate < m_instances.size() && (m_instances[candidate].flags & MEOW2_INSTANCE_FREE) != 0)
        {
            slot = candidate;
            break;
        }
    }
    if (slot == m_instances.size())
    {
        if (slot >= m_desc.instanceCapacity)
        {
            return fail(ErrorCode::OutOfMemory,
                        std::format("The scene is full: {} instances (GpuSceneDesc::instanceCapacity)", slot));
        }
        m_instances.emplace_back();
    }
    storeInstance(slot, instance);
    return slot;
}

void GpuScene::updateInstance(std::uint32_t slot, const InstanceDesc& instance)
{
    MEOW2_ASSERT(slot < m_instances.size() && (m_instances[slot].flags & MEOW2_INSTANCE_FREE) == 0,
                 "updateInstance() of a slot that isn't in use");
    storeInstance(slot, instance);
}

void GpuScene::removeInstance(std::uint32_t slot)
{
    if (slot >= m_instances.size() || (m_instances[slot].flags & MEOW2_INSTANCE_FREE) != 0)
    {
        return;
    }
    InstanceRecord& record = m_instances[slot];
    noteInstanceChange(record.desc);
    record.flags = MEOW2_INSTANCE_FREE;
    --m_liveInstances;
    m_freeSlots.push(slot);
    m_derivedStale = true;
    m_raySceneStale = true; // a slot dropped from the end below uploads nothing, yet the ray scene must lose it
    if (!record.dirty)
    {
        record.dirty = true;
        m_dirty.push_back(slot);
    }
    // Free slots at the end are dropped: culling stops at the last one in use.
    while (!m_instances.empty() && (m_instances.back().flags & MEOW2_INSTANCE_FREE) != 0)
    {
        m_instances.pop_back();
    }
}

void GpuScene::refreshDerived()
{
    if (!m_derivedStale)
    {
        return;
    }
    m_derivedStale = false;
    m_blended.clear();
    // For the sun's shadow: a box around every caster, whether any moves, and a fingerprint of the static ones (FNV-1a
    // over their slot, placement, mesh and material), so their cached shadow maps are drawn again only when they
    // change. And the meshlet path's room: each opaque instance writes one TaskItem per 32 meshlets, all into one list.
    std::optional<Math::Aabb> bounds;
    std::uint64_t staticHash = 14695981039346656037ULL;
    const auto hash = [&staticHash](const void* data, std::size_t size)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t b = 0; b < size; ++b)
        {
            staticHash = (staticHash ^ bytes[b]) * 1099511628211ULL;
        }
    };
    // A material edited in place (setMaterial()) can change how static casters cut out of the shadow (alpha masks).
    hash(&m_materialRevision, sizeof(m_materialRevision));
    m_hasMovable = false;
    m_hasCoated = false;
    m_hasGlass = false;
    m_movableHash = 0;
    m_staticCasters.clear();
    m_movableCasters.clear();
    std::uint64_t items = 0;
    m_meshletTotals = {};
    for (std::uint32_t slot = 0; slot < m_instances.size(); ++slot)
    {
        const InstanceRecord& record = m_instances[slot];
        if ((record.flags & MEOW2_INSTANCE_FREE) != 0)
        {
            continue;
        }
        const InstanceDesc& instance = record.desc;
        m_hasMovable = m_hasMovable || instance.movable;
        if (instance.mesh < m_meshes.size())
        {
            const Math::Aabb box =
                Math::transformAabb(m_meshes[instance.mesh].bounds, DirectX::XMLoadFloat4x4(&instance.world));
            bounds = bounds ? mergeBoxes(*bounds, box) : box;
        }
        if (!instance.movable)
        {
            hash(&slot, sizeof(slot));
            hash(&instance.world, sizeof(instance.world));
            hash(&instance.mesh, sizeof(instance.mesh));
            hash(&instance.material, sizeof(instance.material));
            hash(&instance.pose, sizeof(instance.pose));
        }
        const bool blended = instance.material < m_materials.size() && drawsBlended(m_materials[instance.material]);
        if (blended)
        {
            m_hasGlass = m_hasGlass || isGlass(m_materials[instance.material]);
            m_blended.push_back(slot);
        }
        else if (instance.mesh < m_meshes.size())
        {
            m_hasCoated =
                m_hasCoated || (instance.material < m_materials.size() && isCoated(m_materials[instance.material]));
            if (m_lightsCast)
            {
                addShadowCaster(slot, instance);
            }
            const MeshData& mesh = drawnMesh(instance.mesh);
            items += (fullMeshlets(mesh) + MEOW2_TASK_MESHLETS - 1) / MEOW2_TASK_MESHLETS; // simpler levels need fewer
            m_meshletTotals.meshlets += fullMeshlets(mesh);
            m_meshletTotals.triangles += static_cast<std::uint32_t>(mesh.indices.size() / 3);
        }
    }
    addDerivedSwarms(bounds, items);
    m_taskItemsNeeded = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(items, 1, c_maxTaskItems));
    if (bounds)
    {
        const float radius = std::sqrt(bounds->extents.x * bounds->extents.x + bounds->extents.y * bounds->extents.y +
                                       bounds->extents.z * bounds->extents.z);
        m_casters = Math::Sphere{.center = bounds->center, .radius = std::max(radius, 1e-3F)};
    }
    if (staticHash != m_staticHash)
    {
        m_staticHash = staticHash;
        // A static caster appeared, went or moved: every view's cached maps are stale.
        for (const std::unique_ptr<View>& view : m_views)
        {
            if (view)
            {
                view->staticShadowDirty = ~0U;
            }
        }
    }
}

void GpuScene::addDerivedSwarms(std::optional<Math::Aabb>& bounds, std::uint64_t& taskItems)
{
    for (const Swarm& swarm : m_swarms)
    {
        if (swarm.desc.material < m_materials.size() && drawsBlended(m_materials[swarm.desc.material]))
        {
            continue; // culling leaves see-through materials to the CPU's sorted draws, which don't know where these
                      // are
        }
        m_hasMovable = true;
        m_hasCoated =
            m_hasCoated || (swarm.desc.material < m_materials.size() && isCoated(m_materials[swarm.desc.material]));
        const float radius = swarm.desc.bounds.radius;
        const Math::Aabb box{.center = swarm.desc.bounds.center, .extents = {radius, radius, radius}};
        bounds = bounds ? mergeBoxes(*bounds, box) : box;
        // Nobody on the CPU knows whether they moved, so their shadows are always drawn again.
        const std::uint64_t hash = (m_swarmFrame ^ swarm.first) * 1099511628211ULL;
        m_movableHash = (m_movableHash ^ hash) * 1099511628211ULL;
        if (m_lightsCast)
        {
            m_movableCasters.push_back({.bounds = swarm.desc.bounds, .hash = hash});
        }
        const MeshData& mesh = drawnMesh(swarm.desc.mesh);
        const std::uint64_t meshlets = fullMeshlets(mesh);
        taskItems += (meshlets + MEOW2_TASK_MESHLETS - 1) / MEOW2_TASK_MESHLETS * swarm.desc.count;
        m_meshletTotals.meshlets += static_cast<std::uint32_t>(meshlets * swarm.desc.count);
        m_meshletTotals.triangles += static_cast<std::uint32_t>(mesh.indices.size() / 3 * swarm.desc.count);
    }
}

void GpuScene::addShadowCaster(std::uint32_t slot, const InstanceDesc& instance)
{
    const Math::Aabb box =
        Math::transformAabb(m_meshes[instance.mesh].bounds, DirectX::XMLoadFloat4x4(&instance.world));
    ShadowCaster caster{
        .bounds = {.center = box.center, .radius = std::hypot(box.extents.x, box.extents.y, box.extents.z)},
        .hash = 14695981039346656037ULL};
    const auto hash = [&caster](const void* data, std::size_t size)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t b = 0; b < size; ++b)
        {
            caster.hash = (caster.hash ^ bytes[b]) * 1099511628211ULL;
        }
    };
    hash(&m_materialRevision, sizeof(m_materialRevision));
    hash(&slot, sizeof(slot));
    hash(&instance.world, sizeof(instance.world));
    hash(&instance.mesh, sizeof(instance.mesh));
    hash(&instance.material, sizeof(instance.material));
    hash(&instance.pose, sizeof(instance.pose));
    if (instance.movable)
    {
        m_movableHash = (m_movableHash ^ caster.hash) * 1099511628211ULL;
    }
    (instance.movable ? m_movableCasters : m_staticCasters).push_back(caster);
}

bool GpuScene::meshletsAvailable() const
{
    return m_device.device().adapter().meshShaders && m_taskArgsPipeline.has_value() &&
           std::ranges::all_of(m_meshPipelines, [](const std::optional<PipelineId>& id) { return id.has_value(); });
}

bool GpuScene::usesMeshlets() const
{
    return m_meshletsWanted && meshletsAvailable() && (!m_override || m_override->hasMeshLists);
}

void GpuScene::readMeshletStats(Rhi::IRhiDevice& device, View& view, std::uint32_t frameSlot)
{
    view.meshletStats.meshlets = m_meshletTotals.meshlets;
    view.meshletStats.triangles = m_meshletTotals.triangles;
    if (!view.slotReadsBack[frameSlot] && !view.slotOccluded[frameSlot])
    {
        return;
    }
    std::array<std::uint32_t, MEOW2_TASK_COUNT_SIZE> counts{};
    std::memcpy(counts.data(), device.mappedMemory(view.countReadback[frameSlot]).data(), sizeof(counts));
    if (view.slotOccluded[frameSlot])
    {
        view.occlusion.stats = {.instances = counts[MEOW2_TASK_COUNT_INSTANCES],
                                .instancesHidden = counts[MEOW2_TASK_COUNT_HIDDEN],
                                .instancesSimpler = counts[MEOW2_TASK_COUNT_SIMPLER],
                                .meshletsHidden = counts[MEOW2_TASK_COUNT_MESHLETS_HIDDEN],
                                .valid = true};
    }
    if (!view.slotReadsBack[frameSlot])
    {
        return;
    }
    view.meshletStats.meshletsDrawn = counts[MEOW2_TASK_COUNT_MESHLETS];
    view.meshletStats.trianglesDrawn = counts[MEOW2_TASK_COUNT_TRIANGLES];
    view.meshletStats.valid = true;
}

void GpuScene::setView(std::uint32_t frameSlot, const Shader::FrameConstants& frame, const Math::Frustum& frustum,
                       ViewId viewId)
{
    using namespace DirectX;
    Rhi::IRhiDevice& device = m_device.device();
    refreshDerived();
    View& view = this->view(viewId);
    readMeshletStats(device, view, frameSlot); // this slot's last frame is done
    // Out of GPU memory for the lists leaves them unset: this view draws through the indirect path.
    [[maybe_unused]] const bool taskRoom = ensureTaskBuffer(device, view);
    Shader::FrameConstants constants = frame;
    constants.materialBuffer = device.bindlessIndex(m_materialBuffer);
    constants.materialCount = static_cast<std::uint32_t>(m_materials.size());
    // Writable: the first phase's task shaders add to the second's lists.
    constants.taskBuffer = device.bindlessStorageIndex(view.taskBuffer);
    constants.taskCounts = device.bindlessStorageIndex(view.taskCountBuffer);
    constants.taskCapacity = view.taskCapacity;
    constants.cullBuffer = device.bindlessIndex(view.cullBuffers[frameSlot]);
    constants.instanceInfoBuffer = device.bindlessIndex(m_infoBuffer);
    // The camera is subtracted on the GPU (world - camera, then this), so moving the camera changes no instance and
    // a far position keeps its precision through the projection: translate back by the camera, then project.
    const XMMATRIX steady = XMLoadFloat4x4(&frame.viewProjection);
    const XMMATRIX toCamera =
        XMMatrixTranslation(frame.cameraPosition.x, frame.cameraPosition.y, frame.cameraPosition.z);
    XMStoreFloat4x4(&view.relative, XMMatrixMultiply(toCamera, steady));
    // The shift moves the finished picture: clip.xy += jitter * clip.w. Drawing and reading positions back from depth
    // use it; motion vectors don't, or a still scene would seem to shake.
    const XMMATRIX viewProjection = XMMatrixMultiply(steady, XMMatrixTranslation(frame.jitter.x, frame.jitter.y, 0.0F));
    XMStoreFloat4x4(&constants.viewProjection, viewProjection);
    XMStoreFloat4x4(&constants.viewProjectionRelative, XMMatrixMultiply(toCamera, viewProjection));
    // Deferred lighting rebuilds each pixel's position from its depth with this.
    XMStoreFloat4x4(&constants.inverseViewProjection, XMMatrixInverse(nullptr, viewProjection));
    Math::Vec3 sun;
    XMStoreFloat3(&sun, XMVector3Normalize(Math::load(m_lighting.sunDirection)));
    chooseSuns({.direction = sun,
                .color = m_lighting.sunColor,
                .intensity = m_lighting.sunIntensity,
                .angle = m_lighting.sunAngle},
               m_sky != nullptr ? m_sky->stars() : std::span<const StarDesc>{},
               {frame.cameraPosition.x, frame.cameraPosition.y, frame.cameraPosition.z}, view.suns);
    const SunLight& main = view.suns.main;
    sun = main.direction;
    constants.sunDirection = {sun.x, sun.y, sun.z, main.intensity};
    constants.sunColor = {main.color.r, main.color.g, main.color.b, m_lighting.exposure};
    if (!view.suns.lamps.empty())
    {
        view.lights = view.suns.lamps;
        view.lights.insert(view.lights.end(), m_lights.begin(), m_lights.end());
    }
    constants.skyColor = {m_lighting.skyColor.r, m_lighting.skyColor.g, m_lighting.skyColor.b, 0.0F};
    constants.groundColor = {m_lighting.groundColor.r, m_lighting.groundColor.g, m_lighting.groundColor.b, 0.0F};
    if (m_sky != nullptr)
    {
        const SkyShadingInputs inputs = m_sky->shadingInputs();
        constants.environmentMap = inputs.environmentMap;
        constants.environmentLevels = inputs.environmentLevels;
        constants.irradianceBuffer = inputs.irradianceBuffer;
        constants.transmittanceLut = inputs.transmittanceLut;
        constants.environmentSampler = inputs.environmentSampler;
        constants.groundColor.w = m_sky->settings().cameraAltitudeKm;
    }
    // Motion vectors compare with the last frame drawn; on the first there's none, so nothing has moved.
    view.drawnRelative = constants.viewProjectionRelative;
    view.projection = frame.projection;
    view.jittered = frame.jitter.x != 0.0F || frame.jitter.y != 0.0F;
    view.camera = frame.cameraPosition;
    view.fog.view = frame.view;
    constants.cameraPosition.w = 0.0F; // no fog, until addPasses() draws some
    constants.previousViewProjectionRelative = view.hasPrevious ? view.previousRelative : view.relative;
    constants.previousCameraPosition = view.hasPrevious ? view.previousCamera : view.camera;
    writeShadows(view, frameSlot, sun, constants);    // the cascades, and where lighting finds them
    writeLights(view, frameSlot, frustum, constants); // and their shadow maps
    writeProbes(view, frameSlot, constants);          // and the light that bounces
    view.showProbes = constants.probes != 0 && constants.debugView == MEOW2_DEBUG_VIEW_PROBES;
    std::memcpy(device.mappedMemory(view.frameBuffers[frameSlot]).data(), &constants, sizeof(constants));

    // Blended instances are drawn farthest first, so each mixes with what's behind it, by the distance from the
    // camera to the box centre. Sorting whole instances is the usual compromise: overlapping
    // surfaces of one mesh can still come out in the wrong order.
    std::vector<std::pair<float, std::uint32_t>> distances;
    distances.reserve(m_blended.size());
    const XMVECTOR camera = XMVectorSet(frame.cameraPosition.x, frame.cameraPosition.y, frame.cameraPosition.z, 0.0F);
    for (const std::uint32_t slot : m_blended)
    {
        const InstanceDesc& instance = m_instances[slot].desc;
        const Math::Vec3 local = instance.mesh < m_meshes.size() ? m_meshes[instance.mesh].bounds.center : Math::Vec3{};
        const XMVECTOR center = XMVector3Transform(Math::load(local), XMLoadFloat4x4(&instance.world));
        distances.emplace_back(XMVectorGetX(XMVector3LengthSq(XMVectorSubtract(center, camera))), slot);
    }
    std::sort(distances.begin(), distances.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    view.blendOrder.clear();
    view.glass.visible = false;
    for (const auto& [distance, slot] : distances)
    {
        view.blendOrder.push_back(slot);
        const InstanceDesc& instance = m_instances[slot].desc;
        if (!view.glass.visible && isGlass(m_materials[instance.material]) && instance.mesh < m_meshes.size())
        {
            const Math::Aabb box = Math::transformAabb(m_meshes[instance.mesh].bounds, XMLoadFloat4x4(&instance.world));
            view.glass.visible = Math::test(frustum, box) != Math::Containment::Outside;
        }
    }

    Shader::CullConstants& cull = view.cull; // addPasses() writes it to the GPU, once it knows the path
    cull = {};
    cull.plane0 = frustum.planes[0];
    cull.plane1 = frustum.planes[1];
    cull.plane2 = frustum.planes[2];
    cull.plane3 = frustum.planes[3];
    cull.plane4 = frustum.planes[4];
    cull.plane5 = frustum.planes[5];
    cull.instanceBuffer = device.bindlessIndex(m_transformBuffer);
    cull.instanceInfoBuffer = device.bindlessIndex(m_infoBuffer);
    cull.meshBuffer = device.bindlessIndex(m_meshBuffer);
    cull.drawBuffer = device.bindlessStorageIndex(view.drawBuffer);
    cull.countBuffer = device.bindlessStorageIndex(view.countBuffer);
    cull.instanceCount = slotCount();
    cull.materialBuffer = constants.materialBuffer;
    cull.materialCount = constants.materialCount;
    cull.drawCapacity = m_desc.instanceCapacity;
    const std::optional<Math::Vec3> apex = frustumApex(frustum);
    cull.origin = apex ? Shader::float4{apex->x, apex->y, apex->z, 1.0F} : Shader::float4{0.0F, 0.0F, 0.0F, 0.0F};
    cull.meshlets = 0; // addPasses() decides
    cull.taskBuffer = device.bindlessStorageIndex(view.taskBuffer);
    cull.taskCounts = device.bindlessStorageIndex(view.taskCountBuffer);
    cull.taskCapacity = view.taskCapacity;
    cull.taskArguments = device.bindlessStorageIndex(view.taskArgsBuffer);
    allowLevels(cull, view.relative, {frame.cameraPosition.x, frame.cameraPosition.y, frame.cameraPosition.z},
                frame.viewport.y, view.levelError);
}

void GpuScene::setLevelError(float pixels, ViewId viewId)
{
    View& changed = view(viewId);
    const float wanted = std::max(pixels, 0.0F);
    if (wanted != changed.levelError)
    {
        changed.levelError = wanted;
        changed.staticShadowDirty = ~0U; // the cached maps hold other levels
    }
}

void GpuScene::writeLights(View& view, std::uint32_t frameSlot, const Math::Frustum& frustum,
                           Shader::FrameConstants& constants)
{
    Rhi::IRhiDevice& device = m_device.device();
    constants.lightCount = 0;
    constants.lightShadows = 0;
    view.frameLights = false;
    view.lightShadows.frame = false;
    view.lightShadows.stats = {};
    buildLightGrid(lightsOf(view), constants.view, frustum, view.lightGrid);
    const auto count = static_cast<std::uint32_t>(view.lightGrid.lights.size());
    if (count == 0)
    {
        chooseRayLights(view, constants); // the sun may still be
        return;
    }
    const std::uint32_t wide =
        (static_cast<std::uint32_t>(constants.viewport.x) + MEOW2_LIGHT_TILE_SIZE - 1) / MEOW2_LIGHT_TILE_SIZE;
    const std::uint32_t high =
        (static_cast<std::uint32_t>(constants.viewport.y) + MEOW2_LIGHT_TILE_SIZE - 1) / MEOW2_LIGHT_TILE_SIZE;
    const std::uint32_t words = (count + 31) / 32;
    const std::uint64_t bytes = std::uint64_t{wide} * high * words * sizeof(std::uint32_t);
    if (bytes == 0)
    {
        return; // no viewport size: nothing to light
    }
    if (bytes > view.lightTileBytes)
    {
        // Grows only, with room to spare, so a light or a few pixels more don't make a new one each frame.
        const std::uint64_t size = bytes + bytes / 2;
        Rhi::BufferHandle grown;
        if (!makeBuffer(device, grown, size, Rhi::RhiMemory::GpuOnly, "Light tiles"))
        {
            return; // out of GPU memory: this view goes without its lights
        }
        device.destroy(view.lightTileBuffer);
        view.lightTileBuffer = grown;
        view.lightTileBytes = size;
        view.lightTileState = Rhi::ResourceState::Undefined;
    }
    writeLightShadows(view, frameSlot, constants); // notes in each light where its maps are
    chooseRayLights(view, constants);              // and which ones are ray traced instead
    std::byte* const mapped = device.mappedMemory(view.lightBuffers[frameSlot]).data();
    std::memcpy(mapped, view.lightGrid.lights.data(), count * sizeof(Shader::LightData));
    std::memcpy(mapped + MEOW2_LIGHT_BIN_OFFSET, view.lightGrid.bins.data(), sizeof(view.lightGrid.bins));
    std::memcpy(mapped + MEOW2_LIGHT_FOG_OFFSET, view.lightGrid.fogStrengths.data(), count * sizeof(float));
    constants.lightBuffer = device.bindlessIndex(view.lightBuffers[frameSlot]);
    constants.lightCount = count;
    constants.lightTiles = device.bindlessIndex(view.lightTileBuffer);
    constants.lightTilesWide = wide;
    constants.lightTileWords = words;
    constants.lightBinScale = view.lightGrid.binScale;
    view.lightGroupsX = (wide + c_lightGroupSize - 1) / c_lightGroupSize;
    view.lightGroupsY = (high + c_lightGroupSize - 1) / c_lightGroupSize;
    view.frameLights = true;
}

void GpuScene::addLightCullingPass(View& view, RenderGraph& graph, std::uint32_t frameSlot)
{
    view.lightTileResource = graph.import(view.lightTileBuffer, view.lightTileState, "Light tiles");
    Shader::PushConstants push{};
    push.frameBuffer = m_device.device().bindlessIndex(view.frameBuffers[frameSlot]);
    push.userData = m_device.device().bindlessStorageIndex(view.lightTileBuffer);
    graph.addPass({.name = "Cull lights",
                   .accesses = {{view.lightTileResource, Rhi::ResourceState::ShaderWrite}},
                   .record =
                       [this, push, x = view.lightGroupsX, y = view.lightGroupsY](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_cullLightsPipeline));
                       list.setPushConstants(push);
                       list.dispatch(x, y);
                   },
                   .small = true});
}

std::uint32_t GpuScene::lightsInView(ViewId viewId) const
{
    return static_cast<std::uint32_t>(view(viewId).lightGrid.lights.size());
}

std::uint32_t GpuScene::lightsDropped(ViewId viewId) const
{
    return view(viewId).lightGrid.dropped;
}

bool GpuScene::ensureUpdateBuffer(Rhi::IRhiDevice& device, std::uint32_t frameSlot, std::uint32_t records)
{
    if (m_updateCapacity[frameSlot] >= records && m_updateBuffers[frameSlot].isSet())
    {
        return true;
    }
    // Grown by doubling, so a scene that keeps growing doesn't make a new buffer every frame.
    const std::uint32_t capacity = std::max({records, m_updateCapacity[frameSlot] * 2, 256U});
    device.destroy(m_updateBuffers[frameSlot]); // deferred until the GPU is done with it
    m_updateBuffers[frameSlot] = {};
    m_updateCapacity[frameSlot] = 0;
    Result<Rhi::BufferHandle> buffer =
        device.createBuffer({.size = std::uint64_t{capacity} * sizeof(Shader::InstanceUpdate),
                             .memory = Rhi::RhiMemory::Upload,
                             .tag = Memory::MemTag::Renderer,
                             .name = "Instance updates"});
    if (!buffer)
    {
        return false;
    }
    m_updateBuffers[frameSlot] = *buffer;
    m_updateCapacity[frameSlot] = capacity;
    return true;
}

std::vector<GraphAccess> GpuScene::instanceReads() const
{
    return {{m_transformResource, Rhi::ResourceState::ShaderRead}, {m_infoResource, Rhi::ResourceState::ShaderRead}};
}

std::uint64_t GpuScene::pendingTextureBytes() const
{
    std::uint64_t bytes = 0;
    for (const std::uint32_t texture : m_pendingTextures)
    {
        for (const Assets::CookedMip& level : m_textures[texture].cooked.mips)
        {
            bytes += level.bytes.size();
        }
    }
    return bytes;
}

void GpuScene::addTextureCopies(RenderGraph& graph, std::uint64_t bytes)
{
    using Rhi::ResourceState;
    if (m_pendingTextures.empty())
    {
        return;
    }
    /// One texture's copy: where each level starts in its staging buffer.
    struct Upload
    {
        Rhi::BufferHandle staging;
        Rhi::TextureHandle texture;
        std::vector<std::uint64_t> offsets;
    };
    std::vector<Upload> uploads;
    std::uint64_t copied = 0;
    for (const std::uint32_t texture : m_pendingTextures)
    {
        if (copied >= bytes && !uploads.empty())
        {
            break;
        }
        TextureRecord& record = m_textures[texture];
        Upload upload{.staging = record.staging, .texture = record.texture, .offsets = {}};
        std::uint64_t offset = 0;
        for (const Assets::CookedMip& level : record.cooked.mips)
        {
            upload.offsets.push_back(offset);
            offset += level.bytes.size();
        }
        copied += offset;
        uploads.push_back(std::move(upload));
        m_spentStaging.push_back(std::exchange(record.staging, {}));
    }
    m_pendingTextures.erase(m_pendingTextures.begin(),
                            m_pendingTextures.begin() + static_cast<std::ptrdiff_t>(uploads.size()));
    graph.addPass({.name = "Upload textures",
                   .accesses = {},
                   .record =
                       [uploads = std::move(uploads)](Rhi::IRhiCommandList& list)
                   {
                       for (const Upload& upload : uploads)
                       {
                           list.barrier(upload.texture, ResourceState::Undefined, ResourceState::CopyTarget);
                           for (std::uint32_t level = 0; level < upload.offsets.size(); ++level)
                           {
                               list.copyBufferToTexture(upload.staging, upload.texture, level, upload.offsets[level]);
                           }
                           list.barrier(upload.texture, ResourceState::CopyTarget, ResourceState::ShaderRead);
                       }
                   },
                   .small = true});
}

void GpuScene::endTextureCopies()
{
    // Their copies are recorded; the device keeps them until the GPU has run them (deferred destruction).
    for (const Rhi::BufferHandle buffer : m_spentStaging)
    {
        m_device.device().destroy(buffer);
    }
    m_spentStaging.clear();
}

void GpuScene::addSharedPasses(RenderGraph& graph, std::uint32_t frameSlot)
{
    using Rhi::ResourceState;
    m_sharedPassesAdded = true;
    Rhi::IRhiDevice& device = m_device.device();
    m_transformResource = graph.import(m_transformBuffer, m_transformState, "Instance transforms");
    m_infoResource = graph.import(m_infoBuffer, m_infoState, "Instance infos");

    // New textures are copied first. The copies run before every later pass, which see them as shader inputs.
    addTextureCopies(graph, std::numeric_limits<std::uint64_t>::max());

    // The changed instances: written into this frame slot's upload buffer (the GPU finished with it when the slot was
    // last used), then copied into place by csScatter. A slot that moved is sent once more next frame with its
    // previous transform equal to its current one, so "previous" means last frame's for every slot.
    std::vector<std::uint32_t> settling;
    std::uint32_t uploads = 0;
    std::erase_if(m_dirty, [this](std::uint32_t slot) { return slot >= m_instances.size(); }); // dropped meanwhile
    const auto pending = static_cast<std::uint32_t>(m_dirty.size());
    if (pending > 0 && ensureUpdateBuffer(device, frameSlot, pending))
    {
        std::byte* const mapped = device.mappedMemory(m_updateBuffers[frameSlot]).data();
        for (const std::uint32_t slot : m_dirty)
        {
            InstanceRecord& record = m_instances[slot];
            Shader::InstanceUpdate update{};
            update.slot = slot;
            update.material = record.desc.material;
            update.mesh = record.desc.mesh;
            update.flags = record.flags;
            storeRows(record.desc.world, update.world0, update.world1, update.world2);
            storeRows(record.previous, update.previous0, update.previous1, update.previous2);
            std::memcpy(mapped + std::size_t{uploads} * sizeof(update), &update, sizeof(update));
            ++uploads;
            record.dirty = false;
            const bool moved = std::memcmp(&record.previous, &record.desc.world, sizeof(Math::Mat4)) != 0;
            record.previous = record.desc.world;
            record.settling = moved && (record.flags & MEOW2_INSTANCE_FREE) == 0;
            if (record.settling)
            {
                settling.push_back(slot);
            }
        }
        m_dirty = std::move(settling);
        for (const std::uint32_t slot : m_dirty)
        {
            m_instances[slot].dirty = true; // sent again next frame, previous = current
        }
    }
    // Always in the graph, skipped when nothing changed, so the graph has the same shape every frame (a pass that comes
    // and goes makes the Render graph window flicker).
    const std::uint32_t updateIndex = uploads > 0 ? device.bindlessIndex(m_updateBuffers[frameSlot]) : 0U;
    const std::uint32_t transforms = device.bindlessStorageIndex(m_transformBuffer);
    const std::uint32_t infos = device.bindlessStorageIndex(m_infoBuffer);
    {
        graph.addPass({.name = "Update instances",
                       .accesses = {{m_transformResource, ResourceState::ShaderWrite},
                                    {m_infoResource, ResourceState::ShaderWrite}},
                       .record =
                           [this, updateIndex, transforms, infos, uploads](Rhi::IRhiCommandList& list)
                       {
                           Shader::PushConstants push{};
                           push.userData = updateIndex;
                           push.instance = uploads;
                           push.instanceBuffer = transforms;
                           push.frameBuffer = infos;
                           list.setPipeline(m_pipelines.get(*m_scatterPipeline));
                           list.setPushConstants(push);
                           list.dispatch((uploads + c_cullGroupSize - 1) / c_cullGroupSize);
                       },
                       .small = true,
                       .skipped = uploads == 0});
    }
    m_lastUploads = uploads;
    addDeformPass(graph, frameSlot);
    addSwarmPass(graph, frameSlot);
    addRayScenePasses(graph, frameSlot, uploads > 0);
}

GraphResource GpuScene::addPasses(RenderGraph& graph, std::uint32_t frameSlot, Rhi::IRhiSwapchain* swapchain,
                                  Rhi::TextureHandle color, Rhi::TextureHandle depth, const Math::Color& clear,
                                  ViewId viewId)
{
    using Rhi::ResourceState;
    if (!m_sharedPassesAdded)
    {
        addSharedPasses(graph, frameSlot); // once per frame, before any view culls
    }
    View& view = this->view(viewId);
    View* const v = &view; // for the passes' lambdas: views live behind unique_ptrs, so the address is stable
    view.drawn = true;
    if (depth != view.lastDepth) // a new target, e.g. after a resize
    {
        view.lastDepth = depth;
        view.depthState = ResourceState::Undefined;
    }
    view.drawResource = graph.import(view.drawBuffer, view.drawState, "Draw commands");
    view.countResource = graph.import(view.countBuffer, view.countState, "Draw counts");
    view.depthResource = graph.import(depth, view.depthState, "Depth");
    // The path is fixed for the frame here: culling writes one kind of list, and the draws read it.
    const bool meshlets = usesMeshlets() && view.taskBuffer.isSet() && view.taskCapacity >= m_taskItemsNeeded;
    view.frameUsesMeshlets = meshlets;
    view.slotReadsBack[frameSlot] = meshlets;
    view.cull.meshlets = meshlets ? 1U : 0U;
    beginSamples(m_device.device(), view, color, swapchain == nullptr);
    Multisampled& samples = view.multisampled;
    const bool multisampled = samples.frame > 1;
    view.frameDeferred =
        drawsDeferred() && swapchain == nullptr && !multisampled && ensureGBuffer(m_device.device(), view, color);
    // Deferred lighting knows nothing of coatings (the G-buffer has no room for them), so a pass of its own shades
    // those surfaces again; culling then sorts them into lists of their own. Forward shading does them where they're
    // drawn.
    const bool coated = view.frameDeferred && m_hasCoated;
    view.frameLists = coated ? c_allLists : c_plainLists;
    view.cull.flags = coated ? MEOW2_CULL_COATED : 0U;
    beginOcclusion(view, graph, frameSlot, depth); // writes the cull records
    const bool occluding = view.occlusion.frame;
    view.slotOccluded[frameSlot] = occluding;
    if (meshlets || occluding)
    {
        view.taskCountResource = graph.import(view.taskCountBuffer, view.taskCountState, "Meshlet counts");
    }
    if (meshlets)
    {
        view.taskResource = graph.import(view.taskBuffer, view.taskState, "Task items");
        view.taskArgsResource = graph.import(view.taskArgsBuffer, view.taskArgsState, "Task arguments");
    }

    addCullPasses(view, graph, frameSlot, MEOW2_CULL_RECORD_FIRST, false);

    // Three passes, so debugging tools can show each step's output: everything opaque (clearing the targets), the
    // sky behind it (where depth is still far), then what's blended over both. Each keeps what the one before drew.
    GraphResource colorResource{};
    if (swapchain == nullptr)
    {
        colorResource = graph.import(color, ResourceState::Undefined, "Scene colour");
    }
    // What surfaces draw into: the view's own targets, or ones with several samples per pixel, averaged at the end.
    Rhi::TextureHandle drawnColor = color;
    Rhi::TextureHandle drawnDepth = depth;
    GraphResource drawnColorResource = colorResource;
    GraphResource drawnDepthResource = view.depthResource;
    if (multisampled)
    {
        samples.colorResource = graph.import(samples.color, ResourceState::Undefined, "Scene colour (samples)");
        samples.depthResource = graph.import(samples.depth, ResourceState::Undefined, "Depth (samples)");
        drawnColor = samples.color;
        drawnDepth = samples.depth;
        drawnColorResource = samples.colorResource;
        drawnDepthResource = samples.depthResource;
    }
    // What lighting anything needs: shadow maps, the lights of each tile, the probes.
    const auto shadingReads = [&]
    {
        std::vector<GraphAccess> accesses;
        if (view.frameShadows)
        {
            for (std::uint32_t i = 0; i < view.cascades.settings().count; ++i)
            {
                accesses.push_back({view.shadowResources[i], ResourceState::ShaderRead});
            }
        }
        if (view.frameLights)
        {
            accesses.push_back({view.lightTileResource, ResourceState::ShaderRead});
        }
        if (view.lightShadows.frame)
        {
            accesses.push_back({view.lightShadows.shadowResource, ResourceState::ShaderRead});
        }
        addProbeReads(view, accesses);
        return accesses;
    };
    const auto targets = [&](bool lists, bool withColor = true)
    {
        std::vector<GraphAccess> accesses = instanceReads();
        accesses.push_back({drawnDepthResource, ResourceState::DepthTarget});
        if (lists && meshlets)
        {
            accesses.push_back({view.taskArgsResource, ResourceState::IndirectArgs});
            // The task shader counts survivors, and adds what it finds hidden to the second phase's lists.
            accesses.push_back({view.taskResource, ResourceState::ShaderWrite});
            accesses.push_back({view.taskCountResource, ResourceState::ShaderWrite});
            if (occluding)
            {
                accesses.push_back({view.occlusion.pyramidResource, ResourceState::ShaderRead});
            }
        }
        else if (lists)
        {
            accesses.push_back({view.countResource, ResourceState::IndirectArgs});
            accesses.push_back({view.drawResource, ResourceState::IndirectArgs});
        }
        if (swapchain == nullptr && withColor)
        {
            accesses.push_back({drawnColorResource, ResourceState::ColorTarget});
        }
        // Everything that shades reads the shadow maps (harmless for the G-buffer pass, which doesn't).
        const std::vector<GraphAccess> reads = shadingReads();
        accesses.insert(accesses.end(), reads.begin(), reads.end());
        return accesses;
    };
    // Starts drawing into the targets: cleared for the first pass, kept for the others.
    const auto begin = [swapchain, color = drawnColor, depth = drawnDepth](Rhi::IRhiCommandList& list,
                                                                           std::optional<Math::Color> clearColor,
                                                                           std::optional<float> clearDepth)
    {
        if (swapchain != nullptr)
        {
            if (!clearColor)
            {
                list.barrier(*swapchain); // an earlier pass, maybe in another list, drew to this image
            }
            list.beginRendering(*swapchain, clearColor, depth, clearDepth);
        }
        else
        {
            list.beginRendering(
                Rhi::RenderTargets{.color = color, .clearColor = clearColor, .depth = depth, .clearDepth = clearDepth});
        }
    };
    Rhi::IRhiDevice& device = m_device.device();
    Shader::PushConstants push{};
    push.frameBuffer = device.bindlessIndex(view.frameBuffers[frameSlot]);
    push.instanceBuffer = device.bindlessIndex(m_transformBuffer);
    push.userData = device.bindlessIndex(m_meshBuffer);
    if (view.frameShadows || view.lightShadows.frame)
    {
        // Every shadow map's casters are culled into the same lists, one after another.
        view.shadowDrawResource = graph.import(view.shadowDrawBuffer, view.shadowDrawState, "Shadow draws");
        view.shadowCountResource = graph.import(view.shadowCountBuffer, view.shadowCountState, "Shadow draw counts");
    }
    if (view.frameShadows)
    {
        addShadowPasses(view, graph, frameSlot, push); // before anything that shades
    }
    if (view.lightShadows.frame)
    {
        addLightShadowPasses(view, graph, frameSlot, push);
    }
    if (view.frameLights)
    {
        addLightCullingPass(view, graph, frameSlot);
    }
    addProbePasses(view, graph, frameSlot);

    // This frame's pipelines for each list, on its path.
    DrawPipelines current{};
    for (std::uint32_t drawList = 0; drawList < MEOW2_DRAW_LIST_COUNT; ++drawList)
    {
        current.lists[drawList] = m_override ? m_override->lists[drawList] : *m_drawPipelines[drawList];
        if (meshlets)
        {
            current.meshLists[drawList] = m_override ? m_override->meshLists[drawList] : *m_meshPipelines[drawList];
        }
    }
    current.hasMeshLists = meshlets;
    if (multisampled)
    {
        for (std::uint32_t drawList = 0; drawList < MEOW2_DRAW_LIST_COUNT; ++drawList)
        {
            current.lists[drawList] = m_pipelines.variant(current.lists[drawList], samples.frame);
            if (meshlets)
            {
                current.meshLists[drawList] = m_pipelines.variant(current.meshLists[drawList], samples.frame);
            }
        }
    }
    if (view.frameDeferred)
    {
        // Deferred: the draw lists write each surface's properties into the G-buffer (and depth), then one full-screen
        // pass lights every pixel from them. Same lists, same culling, same pipelines per list, other outputs.
        DrawPipelines gBuffer{};
        for (std::uint32_t drawList = 0; drawList < MEOW2_DRAW_LIST_COUNT; ++drawList)
        {
            gBuffer.lists[drawList] = m_gBufferPipelines->lists[drawList];
            gBuffer.meshLists[drawList] = m_gBufferPipelines->meshLists[drawList];
        }
        gBuffer.hasMeshLists = meshlets && m_gBufferPipelines->hasMeshLists;
        for (std::size_t i = 0; i < view.gBuffer.size(); ++i)
        {
            view.gBufferResources[i] = graph.import(view.gBuffer[i], view.gBufferStates[i], c_gBufferNames[i]);
        }
        const auto gBufferTargets = [&]
        {
            std::vector<GraphAccess> accesses = targets(true, false);
            for (const GraphResource resource : view.gBufferResources)
            {
                accesses.push_back({resource, ResourceState::ColorTarget});
            }
            return accesses;
        };
        graph.addPass({.name = "G-buffer",
                       .accesses = gBufferTargets(),
                       .record = [this, v, depth, push, gBuffer](Rhi::IRhiCommandList& list)
                       {
                           // Cleared to zero: a pixel nothing covers stays empty (its depth too, for the sky).
                           list.beginRendering(Rhi::RenderTargets{
                               .color = v->gBuffer[0],
                               .extraColors = {v->gBuffer[1], v->gBuffer[2], v->gBuffer[3], v->gBuffer[4]},
                               .clearColor = Math::Color{.a = 0.0F},
                               .depth = depth,
                               .clearDepth = 0.0F});
                           recordLists(*v, list, gBuffer, push, v->drawBuffer, v->countBuffer, v->frameLists);
                           list.endRendering();
                       }});
        if (view.occlusion.second)
        {
            addPyramidPass(view, graph, depth);
            addCullPasses(view, graph, frameSlot, MEOW2_CULL_RECORD_SECOND, false);
            graph.addPass({.name = "G-buffer: uncovered",
                           .accesses = gBufferTargets(),
                           .record = [this, v, depth, push, gBuffer](Rhi::IRhiCommandList& list)
                           {
                               list.beginRendering(Rhi::RenderTargets{
                                   .color = v->gBuffer[0],
                                   .extraColors = {v->gBuffer[1], v->gBuffer[2], v->gBuffer[3], v->gBuffer[4]},
                                   .depth = depth});
                               recordLists(*v, list, gBuffer, push, v->drawBuffer, v->countBuffer, v->frameLists,
                                           MEOW2_CULL_RECORD_SECOND);
                               list.endRendering();
                           }});
        }

        std::vector<GraphAccess> passResults;
        const std::uint32_t rayShadows = addRayShadowPasses(view, graph, frameSlot, push, depth, passResults);

        // The lighting pass reads the G-buffer and depth through heap indices, from this record.
        Shader::DeferredInputs inputs{.albedo = device.bindlessIndex(view.gBuffer[0]),
                                      .normal = device.bindlessIndex(view.gBuffer[1]),
                                      .material = device.bindlessIndex(view.gBuffer[2]),
                                      .emissive = device.bindlessIndex(view.gBuffer[3]),
                                      .depth = device.bindlessIndex(depth),
                                      .width = view.gBufferWidth,
                                      .height = view.gBufferHeight,
                                      .rayShadows = rayShadows,
                                      .occlusion = 0,
                                      .reflections = 0,
                                      .padding0 = 0,
                                      .padding1 = 0};
        addScreenSpacePasses(view, graph, frameSlot, inputs, passResults);
        std::memcpy(device.mappedMemory(view.deferredInputs[frameSlot]).data(), &inputs, sizeof(inputs));
        Shader::PushConstants lightingPush = push;
        lightingPush.userData = device.bindlessIndex(view.deferredInputs[frameSlot]);
        std::vector<GraphAccess> lightingAccesses{{view.depthResource, ResourceState::ShaderRead},
                                                  {colorResource, ResourceState::ColorTarget}};
        const std::vector<GraphAccess> reads = shadingReads();
        lightingAccesses.insert(lightingAccesses.end(), reads.begin(), reads.end());
        for (const GraphResource resource : view.gBufferResources)
        {
            lightingAccesses.push_back({resource, ResourceState::ShaderRead});
        }
        lightingAccesses.insert(lightingAccesses.end(), passResults.begin(), passResults.end());
        graph.addPass({.name = "Lighting",
                       .accesses = std::move(lightingAccesses),
                       .record =
                           [this, color, clear, lightingPush](Rhi::IRhiCommandList& list)
                       {
                           // Clears the scene colour, then shades every pixel the G-buffer covers; the rest is the
                           // clear colour until the sky pass.
                           list.beginRendering(Rhi::RenderTargets{.color = color, .clearColor = clear});
                           list.setPipeline(m_pipelines.get(*m_lightingPipeline));
                           list.setPushConstants(lightingPush);
                           list.draw(3);
                           list.endRendering();
                       },
                       .small = true});
        if (coated)
        {
            // Where the pass finds the shadows, occlusion and reflections of these pixels (a heap index, exact as a
            // float).
            const auto traced = static_cast<float>(lightingPush.userData);
            std::memcpy(device.mappedMemory(view.frameBuffers[frameSlot]).data() +
                            offsetof(Shader::FrameConstants, jitter) + offsetof(Shader::float4, w),
                        &traced, sizeof(traced));
            DrawPipelines coatedPipelines = *m_coatedPipelines;
            coatedPipelines.hasMeshLists = meshlets && m_coatedPipelines->hasMeshLists;
            std::vector<GraphAccess> accesses = targets(true);
            accesses.insert(accesses.end(), passResults.begin(), passResults.end());
            graph.addPass({.name = "Coated",
                           .accesses = std::move(accesses),
                           .record = [this, v, begin, push, coatedPipelines,
                                      second = view.occlusion.second](Rhi::IRhiCommandList& list)
                           {
                               Shader::PushConstants coatedPush = push;
                               coatedPush.frameBuffer |= MEOW2_COATED_PASS;
                               begin(list, std::nullopt, std::nullopt);
                               recordLists(*v, list, coatedPipelines, coatedPush, v->drawBuffer, v->countBuffer,
                                           c_coatedLists);
                               if (second)
                               {
                                   recordLists(*v, list, coatedPipelines, coatedPush, v->drawBuffer, v->countBuffer,
                                               c_coatedLists, MEOW2_CULL_RECORD_SECOND);
                               }
                               list.endRendering();
                           }});
        }
    }
    else
    {
        graph.addPass({.name = "Opaque",
                       .accesses = targets(true),
                       .record = [this, v, begin, clear, push, current](Rhi::IRhiCommandList& list)
                       {
                           begin(list, clear, 0.0F);
                           recordLists(*v, list, current, push, v->drawBuffer, v->countBuffer, v->frameLists);
                           list.endRendering();
                       }});
        if (multisampled)
        {
            addDepthResolvePass(view, graph, depth);
        }
        if (view.occlusion.second)
        {
            addPyramidPass(view, graph, depth);
            addCullPasses(view, graph, frameSlot, MEOW2_CULL_RECORD_SECOND, false);
            graph.addPass({.name = "Opaque: uncovered",
                           .accesses = targets(true),
                           .record = [this, v, begin, push, current](Rhi::IRhiCommandList& list)
                           {
                               begin(list, std::nullopt, std::nullopt);
                               recordLists(*v, list, current, push, v->drawBuffer, v->countBuffer, v->frameLists,
                                           MEOW2_CULL_RECORD_SECOND);
                               list.endRendering();
                           }});
            if (multisampled)
            {
                addDepthResolvePass(view, graph, depth);
            }
        }
    }
    if (meshlets || occluding)
    {
        // The counts come back to the CPU a few frames later, without waiting (meshletStats()).
        graph.addPass({.name = "Read meshlet counts",
                       .accesses = {{view.taskCountResource, ResourceState::CopySource}},
                       .record =
                           [v, frameSlot](Rhi::IRhiCommandList& list)
                       {
                           // The CPU last read this buffer before the slot's fence: no barrier needed before the copy.
                           list.copyBuffer(v->taskCountBuffer, v->countReadback[frameSlot],
                                           MEOW2_TASK_COUNT_SIZE * sizeof(std::uint32_t));
                           list.barrier(v->countReadback[frameSlot], ResourceState::CopyTarget,
                                        ResourceState::HostRead);
                       },
                       .small = true});
    }

    if (m_sky != nullptr && m_skyPass)
    {
        graph.addPass(
            {.name = "Sky",
             .accesses = targets(false),
             .record =
                 [begin, frameSlot, push, sky = m_sky, count = samples.frame,
                  camera = Math::Vec3{view.camera.x, view.camera.y, view.camera.z}](Rhi::IRhiCommandList& list)
             {
                 // Behind everything opaque: it only fills pixels whose depth is still far.
                 begin(list, std::nullopt, std::nullopt);
                 sky->drawSky(list, frameSlot, push.frameBuffer, camera, count);
                 list.endRendering();
             },
             .small = true});
    }

    if (view.frameDeferred)
    {
        addKeepPicturePass(view, graph, frameSlot, color, colorResource);
    }

    if (swapchain == nullptr && m_nebulas != nullptr && !m_override) // a debug view shows surfaces only
    {
        const std::uint32_t nebulas = m_nebulas->addPasses(
            graph, {.view = viewId,
                    .frameSlot = frameSlot,
                    .frameConstants = push.frameBuffer,
                    .viewMatrix = view.fog.view,
                    .projection = view.projection,
                    .camera = {view.camera.x, view.camera.y, view.camera.z},
                    .previous = view.hasPrevious ? std::optional{view.previousRelative} : std::nullopt,
                    .previousCamera = {view.previousCamera.x, view.previousCamera.y, view.previousCamera.z},
                    .lights = lightsOf(view),
                    .sun = view.suns.main,
                    .color = drawnColorResource,
                    .colorTexture = drawnColor,
                    .depth = view.depthResource,
                    .depthTexture = depth,
                    .samples = samples.frame,
                    .sampleDepth = samples.depthResource,
                    .sampleDepthTexture = samples.depth});
        // Tells the blended surfaces where to find them.
        std::memcpy(device.mappedMemory(view.frameBuffers[frameSlot]).data() +
                        offsetof(Shader::FrameConstants, nebulas),
                    &nebulas, sizeof(nebulas));
    }

    // Over the picture and its reflections' copy, under what's blended: that fogs itself, being nearer.
    if (swapchain == nullptr)
    {
        addFogPasses(view, graph, frameSlot, drawnColor, drawnColorResource, depth, push, shadingReads());
    }

    // Blended draws are recorded directly, one per instance, in this frame's order.
    std::vector<BlendDraw> blended = blendDraws(view);
    view.blendDraws.clear(); // for overlay passes this frame
    for (const BlendDraw& draw : blended)
    {
        view.blendDraws.emplace_back(draw.slot, draw.indexCount);
    }
    const auto addBlendedPass = [&](const char* name, std::vector<BlendDraw> draws)
    {
        std::vector<GraphAccess> accesses = targets(false);
        const bool motion = std::ranges::any_of(draws, &BlendDraw::motion);
        if (motion)
        {
            accesses.push_back({view.gBufferResources[4], ResourceState::ColorTarget});
        }
        if (view.glass.frame)
        {
            accesses.push_back({view.glass.picture.resource, ResourceState::ShaderRead});
        }
        addFogReads(view, accesses);
        if (const std::optional<GraphResource> nebulas = nebulaDepths(viewId))
        {
            accesses.push_back({*nebulas, ResourceState::ShaderRead});
        }
        graph.addPass(
            {.name = name,
             .accesses = std::move(accesses),
             .record =
                 [this, begin, push, color = drawnColor, depth = drawnDepth,
                  motionTarget = motion ? view.gBuffer[4] : Rhi::TextureHandle{},
                  draws = std::move(draws)](Rhi::IRhiCommandList& list)
             {
                 // After everything opaque, so they mix with it; vsBlend reads the instance from g_push. Over
                 // deferred lighting there's a second target, for their motion, which the debug views don't draw.
                 std::optional<bool> open;
                 for (const BlendDraw& draw : draws)
                 {
                     if (!open || *open != draw.motion)
                     {
                         if (open)
                         {
                             list.endRendering();
                             list.barrier(color, ResourceState::ColorTarget, ResourceState::ColorTarget);
                             list.barrier(depth, ResourceState::DepthTarget, ResourceState::DepthTarget);
                             list.barrier(motionTarget, ResourceState::ColorTarget, ResourceState::ColorTarget);
                         }
                         if (draw.motion)
                         {
                             list.beginRendering(
                                 Rhi::RenderTargets{.color = color, .extraColors = {motionTarget}, .depth = depth});
                         }
                         else
                         {
                             begin(list, std::nullopt, std::nullopt);
                         }
                         open = draw.motion;
                     }
                     list.setPipeline(m_pipelines.get(draw.pipeline));
                     Shader::PushConstants own = push;
                     own.instance = draw.slot;
                     list.setPushConstants(own);
                     list.draw(draw.indexCount);
                 }
                 list.endRendering();
             },
             .small = true});
    };
    view.glass.frame = false;
    const auto firstGlass = std::ranges::find_if(blended, &BlendDraw::glass);
    if (swapchain == nullptr && view.glass.visible && firstGlass != blended.end())
    {
        // Glass shows the picture as it is before the farthest glass: blended surfaces behind that are in it.
        if (firstGlass != blended.begin())
        {
            addBlendedPass("Blended behind glass", {blended.begin(), firstGlass});
            blended.erase(blended.begin(), firstGlass);
        }
        if (multisampled)
        {
            addColorResolvePass(view, graph, color, colorResource); // what the glass shows; averaged again at the end
        }
        addPictureBehindPass(view, graph, frameSlot, color, colorResource, depth);
    }
    if (!m_hasGlass)
    {
        destroyGlass(device, view.glass); // tens of megabytes at 4K
    }
    if (!blended.empty())
    {
        addBlendedPass("Blended", std::move(blended));
    }
    if (multisampled)
    {
        addColorResolvePass(view, graph, color, colorResource);
        if (view.glass.visible)
        {
            addDepthResolvePass(view, graph, depth); // glass writes depth
        }
    }
    if (view.showProbes && view.probes.frame)
    {
        Shader::PushConstants probePush = push;
        probePush.userData = device.bindlessIndex(view.probes.constants[frameSlot]);
        graph.addPass({.name = "Show probes",
                       .accesses = targets(false),
                       .record =
                           [this, begin, probePush](Rhi::IRhiCommandList& list)
                       {
                           begin(list, std::nullopt, std::nullopt);
                           list.setPipeline(m_pipelines.get(m_probePipelines->show));
                           list.setPushConstants(probePush);
                           list.draw(MEOW2_PROBES_PER_CASCADE * MEOW2_PROBE_CASCADES * 6); // a square each
                           list.endRendering();
                       },
                       .small = true,
                       .debug = true});
    }
    return colorResource;
}

Result<DrawPipelines> GpuScene::makeDrawPipelines(const DrawPipelineOptions& options)
{
    // The same lists as the scene's own pipelines (see create()), with the variant and states asked for.
    DrawPipelines out;
    for (std::uint32_t list = 0; list < MEOW2_DRAW_LIST_COUNT; ++list)
    {
        Result<PipelineId> draw =
            m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.shader,
                                                    .options = options.options,
                                                    .pixelEntry = options.pixelEntry,
                                                    .colorFormat = options.colorFormat.value_or(m_desc.colorFormat),
                                                    .extraColorFormats = options.extraColorFormats,
                                                    .depthFormat = Rhi::RhiFormat::D32Float,
                                                    .depthTest = options.depthTest,
                                                    .depthWrite = options.depthWrite,
                                                    .cull = c_lists[list].first,
                                                    .blend = options.blend,
                                                    .fill = options.fill,
                                                    .name = std::format("{}: {}", options.name, c_lists[list].second)});
        if (!draw)
        {
            return Unexpected<Error>{draw.error()};
        }
        out.lists[list] = *draw;
    }
    if (!options.blended)
    {
        out.blend = out.lists[0]; // not used: the caller draws no blended surfaces with these
    }
    else if (Result<PipelineId> blend = m_pipelines.add(GraphicsPipelineRequest{
                 .shader = m_desc.shader,
                 .options = options.options,
                 .vertexEntry = "vsBlend",
                 .pixelEntry = options.pixelEntry,
                 .colorFormat = options.colorFormat.value_or(m_desc.colorFormat),
                 .extraColorFormats = options.extraColorFormats,
                 .depthFormat = Rhi::RhiFormat::D32Float,
                 .depthTest = options.depthTest,
                 .depthWrite = false,
                 .cull = Rhi::CullMode::None,
                 .blend = options.blend == Rhi::BlendMode::Additive ? Rhi::BlendMode::Additive : Rhi::BlendMode::Alpha,
                 .fill = options.fill,
                 .name = std::format("{}: blended instances", options.name)});
             !blend)
    {
        return Unexpected<Error>{blend.error()};
    }
    else
    {
        out.blend = *blend;
    }
    if (options.meshlets && m_device.device().adapter().meshShaders)
    {
        if (Result<void> made = addMeshPipelines(options, out); !made)
        {
            return Unexpected<Error>{made.error()};
        }
    }
    return out;
}

Result<void> GpuScene::addMeshPipelines(const DrawPipelineOptions& options, DrawPipelines& out)
{
    for (std::uint32_t list = 0; list < MEOW2_DRAW_LIST_COUNT; ++list)
    {
        Result<PipelineId> draw = m_pipelines.add(
            GraphicsPipelineRequest{.shader = m_desc.shader,
                                    .options = options.options,
                                    .taskEntry = "asMain",
                                    .meshEntry = "msMain",
                                    .pixelEntry = options.pixelEntry,
                                    .colorFormat = options.colorFormat.value_or(m_desc.colorFormat),
                                    .extraColorFormats = options.extraColorFormats,
                                    .depthFormat = Rhi::RhiFormat::D32Float,
                                    .depthTest = options.depthTest,
                                    .depthWrite = options.depthWrite,
                                    .cull = c_lists[list].first,
                                    .blend = options.blend,
                                    .fill = options.fill,
                                    .name = std::format("{}: {} (meshlets)", options.name, c_lists[list].second)});
        if (!draw)
        {
            return Unexpected<Error>{draw.error()};
        }
        out.meshLists[list] = *draw;
    }
    out.hasMeshLists = true;
    return {};
}

void GpuScene::recordLists(const View& view, Rhi::IRhiCommandList& list, const DrawPipelines& pipelines,
                           const Shader::PushConstants& push, Rhi::BufferHandle draws, Rhi::BufferHandle counts,
                           DrawListRange lists, std::uint32_t record) const
{
    const std::uint32_t base = record == MEOW2_CULL_RECORD_SECOND ? MEOW2_DRAW_LIST_SLOTS : 0;
    const std::uint32_t end = lists.first + lists.count;
    if (pipelines.hasMeshLists)
    {
        // One mesh dispatch per list, sized by csTaskArgs; the task shader learns its list from g_push.instance.
        for (std::uint32_t drawList = lists.first; drawList < end; ++drawList)
        {
            Shader::PushConstants listPush = push;
            listPush.instance = drawList | (record << 8U);
            list.setPipeline(m_pipelines.get(pipelines.meshLists[drawList % MEOW2_DRAW_LIST_COUNT]));
            list.setPushConstants(listPush);
            list.dispatchMeshIndirect(view.taskArgsBuffer, std::uint64_t{base + drawList} * c_taskArgBytes);
        }
        return;
    }
    const std::uint64_t listBytes = std::uint64_t{m_desc.instanceCapacity} * sizeof(Shader::IndirectDraw);
    for (std::uint32_t drawList = lists.first; drawList < end; ++drawList)
    {
        list.setPipeline(m_pipelines.get(pipelines.lists[drawList % MEOW2_DRAW_LIST_COUNT]));
        list.setPushConstants(push);
        list.drawIndirectCount(draws, counts, m_desc.instanceCapacity, (base + drawList) * listBytes,
                               (base + drawList) * sizeof(std::uint32_t));
    }
}

void GpuScene::addOverlayPass(RenderGraph& graph, std::string name, const DrawPipelines& pipelines, GraphResource color,
                              Rhi::TextureHandle colorTexture, Rhi::TextureHandle depth, std::uint32_t frameSlot,
                              bool debug, ViewId viewId, std::span<const GraphAccess> extra)
{
    Rhi::IRhiDevice& device = m_device.device();
    View& view = this->view(viewId);
    const View* const v = &view;
    if (view.occlusion.frame && !view.occlusion.listsForAll)
    {
        // An overlay may show what's hidden (picking and the selection outline do), so the lists are filled again with
        // everything in the frustum. The scene is drawn, so nothing needs them as they were.
        addCullPasses(view, graph, frameSlot, MEOW2_CULL_RECORD_ALL, true);
        view.occlusion.listsForAll = true;
    }
    const std::uint32_t record = view.occlusion.frame ? MEOW2_CULL_RECORD_ALL : MEOW2_CULL_RECORD_FIRST;
    Shader::PushConstants push{};
    push.frameBuffer = device.bindlessIndex(view.frameBuffers[frameSlot]);
    push.instanceBuffer = device.bindlessIndex(m_transformBuffer);
    push.userData = device.bindlessIndex(m_meshBuffer);
    // The lists culling filled this frame: TaskItems on the meshlet path, indirect draws on the other. Overlay
    // pipelines without meshlet pipelines can't draw TaskItems, so on a meshlet frame they redraw only blended
    // surfaces.
    const bool lists = !view.frameUsesMeshlets || pipelines.hasMeshLists;
    DrawPipelines used = pipelines;
    used.hasMeshLists = view.frameUsesMeshlets;
    std::vector<GraphAccess> accesses = instanceReads();
    accesses.push_back({view.depthResource, Rhi::ResourceState::DepthTarget});
    accesses.push_back({color, Rhi::ResourceState::ColorTarget});
    accesses.insert(accesses.end(), extra.begin(), extra.end());
    if (view.frameLights)
    {
        accesses.push_back({view.lightTileResource, Rhi::ResourceState::ShaderRead}); // the lighting debug views
    }
    if (view.lightShadows.frame)
    {
        accesses.push_back({view.lightShadows.shadowResource, Rhi::ResourceState::ShaderRead});
    }
    addProbeReads(view, accesses);
    if (lists && view.frameUsesMeshlets)
    {
        accesses.push_back({view.taskArgsResource, Rhi::ResourceState::IndirectArgs});
        accesses.push_back({view.taskResource, Rhi::ResourceState::ShaderWrite}); // asMain can write it
        accesses.push_back({view.taskCountResource, Rhi::ResourceState::ShaderWrite});
    }
    else if (lists)
    {
        accesses.push_back({view.countResource, Rhi::ResourceState::IndirectArgs});
        accesses.push_back({view.drawResource, Rhi::ResourceState::IndirectArgs});
    }
    graph.addPass({.name = std::move(name),
                   .accesses = std::move(accesses),
                   .record =
                       [this, v, used, lists, push, record, colorTexture, depth,
                        blended = view.blendDraws](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = colorTexture, .depth = depth});
                       if (lists)
                       {
                           recordLists(*v, list, used, push, v->drawBuffer, v->countBuffer, v->frameLists, record);
                       }
                       list.setPipeline(m_pipelines.get(used.blend));
                       for (const auto& [slot, indexCount] : blended)
                       {
                           Shader::PushConstants draw = push;
                           draw.instance = slot;
                           list.setPushConstants(draw);
                           list.draw(indexCount);
                       }
                       list.endRendering();
                   },
                   .debug = debug});
}

bool GpuScene::ensureGBuffer(Rhi::IRhiDevice& device, View& view, Rhi::TextureHandle color)
{
    const Rhi::TextureInfo target = device.textureInfo(color);
    if (view.gBuffer[0].isSet() && view.gBufferWidth == target.width && view.gBufferHeight == target.height)
    {
        return true;
    }
    for (Rhi::TextureHandle& texture : view.gBuffer)
    {
        device.destroy(texture); // deferred until the GPU is done with it
        texture = {};
    }
    for (std::size_t i = 0; i < view.gBuffer.size(); ++i)
    {
        Result<Rhi::TextureHandle> made = device.createTexture({.width = target.width,
                                                                .height = target.height,
                                                                .format = c_gBufferFormats[i],
                                                                .renderTarget = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = c_gBufferNames[i]});
        if (!made)
        {
            return false; // this frame draws forward
        }
        view.gBuffer[i] = *made;
    }
    view.gBufferWidth = target.width;
    view.gBufferHeight = target.height;
    view.gBufferStates.fill(Rhi::ResourceState::Undefined);
    return true;
}

void GpuScene::endFrame(const RenderGraph& graph)
{
    endTextureCopies();
    if (m_nebulas != nullptr)
    {
        m_nebulas->endFrame(graph);
    }
    if (m_sharedPassesAdded)
    {
        m_transformState = graph.finalState(m_transformResource);
        m_infoState = graph.finalState(m_infoResource);
        if (m_raySceneAdded)
        {
            m_raySceneBuffer.state = graph.finalState(m_raySceneBuffer.resource);
            m_rayInstances.state = graph.finalState(m_rayInstances.resource);
            m_raySceneAdded = false;
        }
        m_sharedPassesAdded = false;
    }
    for (const std::unique_ptr<View>& pointer : m_views)
    {
        if (!pointer || !pointer->drawn)
        {
            continue;
        }
        View& view = *pointer;
        view.drawn = false;
        view.drawState = graph.finalState(view.drawResource);
        view.countState = graph.finalState(view.countResource);
        view.depthState = graph.finalState(view.depthResource);
        view.previousRelative = view.relative;
        view.previousCamera = view.camera;
        view.hasPrevious = true;
        endRayShadows(view.rays, graph);
        endScreenSpace(view.screen, graph);
        endFog(view.fog, graph);
        if (view.glass.frame)
        {
            view.glass.picture.state = graph.finalState(view.glass.picture.resource);
            view.glass.frame = false;
        }
        endProbes(view.probes, graph);
        if (view.frameShadows)
        {
            for (std::uint32_t i = 0; i < view.cascades.settings().count; ++i)
            {
                view.staticStates[i] = graph.finalState(view.staticResources[i]);
                view.shadowStates[i] = graph.finalState(view.shadowResources[i]);
            }
        }
        if (view.lightShadows.frame)
        {
            view.lightShadows.staticState = graph.finalState(view.lightShadows.staticResource);
            view.lightShadows.shadowState = graph.finalState(view.lightShadows.shadowResource);
        }
        if (view.frameShadows || view.lightShadows.frame)
        {
            view.shadowDrawState = graph.finalState(view.shadowDrawResource);
            view.shadowCountState = graph.finalState(view.shadowCountResource);
        }
        if (view.frameLights)
        {
            view.lightTileState = graph.finalState(view.lightTileResource);
        }
        if (view.frameDeferred)
        {
            for (std::size_t i = 0; i < view.gBufferStates.size(); ++i)
            {
                view.gBufferStates[i] = graph.finalState(view.gBufferResources[i]);
            }
        }
        if (view.frameUsesMeshlets || view.occlusion.frame)
        {
            view.taskCountState = graph.finalState(view.taskCountResource);
        }
        endOcclusion(view, graph);
        if (view.frameUsesMeshlets)
        {
            view.taskState = graph.finalState(view.taskResource);
            view.taskArgsState = graph.finalState(view.taskArgsResource);
        }
    }
}

MeshletStats GpuScene::meshletStats(ViewId id) const
{
    return view(id).meshletStats;
}

Rhi::BufferHandle GpuScene::meshletCountBuffer(ViewId id) const
{
    return view(id).taskCountBuffer;
}

std::uint32_t GpuScene::staticShadowRedraws(ViewId id) const
{
    return view(id).staticShadowRedraws;
}

std::span<const ShadowCascade> GpuScene::shadowCascades(ViewId id) const
{
    const View& view = this->view(id);
    return view.frameShadows ? view.cascades.cascades() : std::span<const ShadowCascade>{};
}

const std::array<Rhi::TextureHandle, c_maxShadowCascades>& GpuScene::shadowMaps(ViewId id) const
{
    return view(id).shadowMaps;
}

bool GpuScene::drewDeferred(ViewId id) const
{
    return view(id).frameDeferred;
}

bool GpuScene::drawsDeferred() const
{
    return m_deferred && !m_override && m_gBufferPipelines && m_lightingPipeline;
}

GraphResource GpuScene::motionResource(ViewId id) const
{
    MEOW2_ASSERT(view(id).frameDeferred, "Only deferred frames have motion vectors");
    return view(id).gBufferResources[4];
}

Math::Mat4 GpuScene::clipToPrevious(ViewId id) const
{
    return clipToPrevious(view(id));
}

Math::Mat4 GpuScene::clipToPrevious(const View& view)
{
    using namespace DirectX;
    // Back to where the point is around this camera, over to the last one, and through its projection.
    const Math::Mat4& before = view.hasPrevious ? view.previousRelative : view.relative;
    const Math::Vec4& camera = view.hasPrevious ? view.previousCamera : view.camera;
    const XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&view.relative));
    const XMMATRIX moved =
        XMMatrixTranslation(view.camera.x - camera.x, view.camera.y - camera.y, view.camera.z - camera.z);
    Math::Mat4 result;
    XMStoreFloat4x4(&result, XMMatrixMultiply(XMMatrixMultiply(inverse, moved), XMLoadFloat4x4(&before)));
    return result;
}

const std::array<Rhi::TextureHandle, 5>& GpuScene::gBuffer(ViewId id) const
{
    return view(id).gBuffer;
}

GraphResource GpuScene::depthResource(ViewId id) const
{
    return view(id).depthResource;
}

Rhi::BufferHandle GpuScene::lightTileBuffer(ViewId id) const
{
    return view(id).lightTileBuffer;
}

Rhi::BufferHandle GpuScene::countBuffer(ViewId id) const
{
    return view(id).countBuffer;
}
} // namespace Meow2::Renderer
