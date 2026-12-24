/// @file
/// @brief GpuScene's ray-traced shadows (GpuScene.h): the acceleration structures rays are traced against, and the
///        passes that trace and denoise the shadows of the sun and the local lights largest on screen.

#include "LightShadowMath.h"

#include <Meow2/Graphics/Renderer/GpuScene.h>
#include <Meow2/Math/Bounds.h>
#include <Meow2/Math/Packing.h>

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <tuple>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief The fewest instances the scene's structure is made for.
constexpr std::uint32_t c_fewestRayInstances = 64;

/// @brief Instances csInstances handles per group.
constexpr std::uint32_t c_instanceGroupSize = 64;

/// @brief Bytes of a view's constants: the shared ones, then a light per slot.
constexpr std::uint64_t c_constantBytes =
    sizeof(Shader::RayShadowConstants) + std::uint64_t{MEOW2_RAY_SHADOW_SLOTS} * sizeof(Shader::RayShadowLight);

/// @brief Groups of `size` that cover `count`.
constexpr std::uint32_t groupsFor(std::uint32_t count, std::uint32_t size)
{
    return (count + size - 1) / size;
}

/// @brief Makes a buffer under the renderer's tag; unset when out of GPU memory.
Rhi::BufferHandle makeRayBuffer(Rhi::IRhiDevice& device, std::uint64_t size, Rhi::RhiMemory memory, const char* name)
{
    Result<Rhi::BufferHandle> made =
        device.createBuffer({.size = size, .memory = memory, .tag = Memory::MemTag::Renderer, .name = name});
    return made ? *made : Rhi::BufferHandle{};
}

/// @brief Copies a value to the start of a mapped buffer.
template <class T>
void writeBuffer(Rhi::IRhiDevice& device, Rhi::BufferHandle buffer, const T& value)
{
    std::memcpy(device.mappedMemory(buffer).data(), &value, sizeof(value));
}
} // namespace

Result<void> GpuScene::createRayPipelines()
{
    if (!m_desc.rayShadowShader.isValid() || !m_device.device().adapter().rayQueries)
    {
        return {};
    }
    RayPipelines made{};
    for (const auto& [id, entry, name] : {std::tuple{&made.instances, "csInstances", "Write ray instances"},
                                          std::tuple{&made.trace, "csTrace", "Trace shadow rays"},
                                          std::tuple{&made.classify, "csClassify", "Classify shadow tiles"},
                                          std::tuple{&made.filters[0], "csFilter0", "Filter shadows 1"},
                                          std::tuple{&made.filters[1], "csFilter1", "Filter shadows 2"},
                                          std::tuple{&made.filters[2], "csFilter2", "Filter shadows 3"},
                                          std::tuple{&made.keepDepth, "csKeepDepth", "Keep depth"}})
    {
        Result<PipelineId> pipeline =
            m_pipelines.add(ComputePipelineRequest{.shader = m_desc.rayShadowShader, .entry = entry, .name = name});
        if (!pipeline)
        {
            return Unexpected<Error>{pipeline.error()};
        }
        *id = *pipeline;
    }
    m_rayPipelines = made;
    return {};
}

bool GpuScene::rayShadowsSupported() const
{
    // Asked each time: a backend switch can bring a device without ray queries.
    return m_rayPipelines.has_value() && m_device.device().adapter().rayQueries;
}

std::uint32_t GpuScene::rayShadowLights(ViewId viewId) const
{
    return view(viewId).rays.lights;
}

bool GpuScene::raysWanted() const
{
    return m_rayShadowsWanted && m_deferred && !m_override && m_gBufferPipelines && m_lightingPipeline &&
           m_liveInstances > 0 && rayShadowsSupported();
}

bool GpuScene::rayStructuresWanted() const
{
    return raysWanted() || (probesWanted() && !bouncedLightTracesVoxels());
}

// ---- The scene's structures -----------------------------------------------------------------------------------------

std::vector<std::function<void(Rhi::IRhiCommandList&)>> GpuScene::makeRayMeshes(Rhi::IRhiDevice& device)
{
    std::vector<std::function<void(Rhi::IRhiCommandList&)>> builds;
    m_rayMeshes.resize(m_meshes.size());
    for (std::size_t mesh = 0; mesh < m_meshes.size(); ++mesh)
    {
        RayMesh& record = m_rayMeshes[mesh];
        const MeshData& data = m_meshes[mesh];
        if (const auto deformed = m_deformed.find(static_cast<std::uint32_t>(mesh)); deformed != m_deformed.end())
        {
            if (auto build = makeDeformedRayMesh(device, record, deformed->first, deformed->second))
            {
                builds.push_back(std::move(build));
            }
            continue;
        }
        if (record.tried)
        {
            continue;
        }
        record.tried = true;
        if (data.vertices.empty() || data.indices.empty() || mesh >= m_indexBuffers.size())
        {
            continue; // nothing to hit
        }
        // The builders read plain floats. The positions are unpacked exactly as the vertex shader does it, so rays hit
        // the surface that was drawn; the copy goes once the structure is built.
        const Rhi::BufferHandle positions = makeRayBuffer(device, data.vertices.size() * sizeof(Math::Vec3),
                                                          Rhi::RhiMemory::Upload, "Ray mesh positions");
        if (!positions.isSet())
        {
            continue;
        }
        m_spentStaging.push_back(positions);
        std::byte* const mapped = device.mappedMemory(positions).data();
        for (std::size_t v = 0; v < data.vertices.size(); ++v)
        {
            const Shader::PackedVertex& vertex = data.vertices[v];
            const Math::QuantizedPosition packed{{static_cast<std::uint16_t>(vertex.xy & 0xFFFFU),
                                                  static_cast<std::uint16_t>(vertex.xy >> 16U),
                                                  static_cast<std::uint16_t>(vertex.z & 0xFFFFU)}};
            const Math::Vec3 position = Math::dequantizePosition(packed, data.bounds);
            std::memcpy(mapped + v * sizeof(position), &position, sizeof(position));
        }
        Result<Rhi::AccelerationStructureHandle> made =
            device.createAccelerationStructure({.kind = Rhi::AccelerationStructureKind::Mesh,
                                                .vertexCount = static_cast<std::uint32_t>(data.vertices.size()),
                                                .indexCount = static_cast<std::uint32_t>(data.indices.size()),
                                                .tag = Memory::MemTag::Renderer,
                                                .name = std::format("Ray mesh {}", mesh)});
        if (!made)
        {
            continue; // out of GPU memory: this mesh casts no ray-traced shadow
        }
        record.structure = *made;
        builds.emplace_back(
            [structure = *made, buffer = device.accelerationStructureBuffer(*made), positions,
             indices = m_indexBuffers[mesh]](Rhi::IRhiCommandList& list)
            {
                list.buildMeshStructure(structure, positions, indices);
                list.barrier(buffer, Rhi::ResourceState::AccelerationWrite, Rhi::ResourceState::AccelerationRead);
            });
    }
    return builds;
}

std::function<void(Rhi::IRhiCommandList&)> GpuScene::makeDeformedRayMesh(Rhi::IRhiDevice& device, RayMesh& record,
                                                                         std::uint32_t mesh, Deformed& deformed)
{
    // csDeform wrote this pose's positions earlier in the frame. Built again for every new pose the ray scene sees.
    if (!m_raySceneStale || !deformed.used || !deformed.positions.isSet() ||
        deformed.positionsVersion != deformed.pose.version || deformed.rayVersion == deformed.pose.version)
    {
        return {};
    }
    if (!record.tried)
    {
        record.tried = true;
        const MeshData& data = m_meshes[deformed.source];
        Result<Rhi::AccelerationStructureHandle> made =
            device.createAccelerationStructure({.kind = Rhi::AccelerationStructureKind::Mesh,
                                                .vertexCount = static_cast<std::uint32_t>(data.vertices.size()),
                                                .indexCount = static_cast<std::uint32_t>(data.indices.size()),
                                                .dynamic = true,
                                                .tag = Memory::MemTag::Renderer,
                                                .name = std::format("Ray mesh {} (deformed)", mesh)});
        record.structure = made ? *made : Rhi::AccelerationStructureHandle{};
    }
    if (!record.structure.isSet())
    {
        return {}; // out of GPU memory: it casts no ray-traced shadow
    }
    const bool again = deformed.rayVersion != 0;
    deformed.rayVersion = deformed.pose.version;
    return [structure = record.structure, buffer = device.accelerationStructureBuffer(record.structure),
            positions = deformed.positions, indices = m_indexBuffers[mesh], again](Rhi::IRhiCommandList& list)
    {
        if (again) // earlier frames may still trace it
        {
            list.barrier(buffer, Rhi::ResourceState::AccelerationRead, Rhi::ResourceState::AccelerationWrite);
        }
        list.buildMeshStructure(structure, positions, indices);
        list.barrier(buffer, Rhi::ResourceState::AccelerationWrite, Rhi::ResourceState::AccelerationRead);
    };
}

bool GpuScene::ensureRayScene(Rhi::IRhiDevice& device)
{
    const auto needed = static_cast<std::uint32_t>(m_instances.size());
    if (needed <= m_rayCapacity)
    {
        return true;
    }
    const std::uint32_t capacity = std::bit_ceil(std::max(needed, c_fewestRayInstances));
    const Rhi::BufferHandle instances = makeRayBuffer(device, std::uint64_t{capacity} * sizeof(Rhi::RayInstance),
                                                      Rhi::RhiMemory::GpuOnly, "Ray instances");
    if (!instances.isSet())
    {
        return false;
    }
    Result<Rhi::AccelerationStructureHandle> made =
        device.createAccelerationStructure({.kind = Rhi::AccelerationStructureKind::Scene,
                                            .maxInstances = capacity,
                                            .tag = Memory::MemTag::Renderer,
                                            .name = "Ray scene"});
    if (!made)
    {
        device.destroy(instances);
        return false;
    }
    device.destroy(m_rayScene);
    device.destroy(m_rayInstances.buffer);
    m_rayScene = *made;
    m_raySceneBuffer = {.buffer = device.accelerationStructureBuffer(*made)};
    m_rayInstances = {.buffer = instances};
    m_rayCapacity = capacity;
    m_raySceneStale = true;
    return true;
}

void GpuScene::addRayScenePasses(RenderGraph& graph, std::uint32_t frameSlot, bool changed)
{
    using Rhi::ResourceState;
    m_raySceneReady = false;
    // Noted even while nothing is traced, so switching rays on later finds the scene as it is.
    m_raySceneStale = m_raySceneStale || changed || m_rayMaterials != m_materialRevision ||
                      m_rayMaterialCount != m_materials.size() || m_rayMeshes.size() != m_meshes.size();
    if (!rayStructuresWanted())
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    for (const auto& [buffer, size, name] :
         {std::tuple{&m_rayInputs[frameSlot], std::uint64_t{sizeof(Shader::RayInstanceInputs)}, "Ray instance inputs"},
          std::tuple{&m_rayAddresses[frameSlot], std::uint64_t{c_maxMeshes} * sizeof(std::uint64_t),
                     "Ray mesh addresses"}})
    {
        if (!buffer->isSet())
        {
            *buffer = makeRayBuffer(device, size, Rhi::RhiMemory::Upload, name);
        }
        if (!buffer->isSet())
        {
            return;
        }
    }
    if (!ensureRayScene(device))
    {
        return; // out of GPU memory: the shadow maps serve
    }
    std::vector<std::function<void(Rhi::IRhiCommandList&)>> builds = makeRayMeshes(device);
    const bool build = m_raySceneStale;
    const auto count = static_cast<std::uint32_t>(m_instances.size());
    if (build)
    {
        // Into this frame slot's own buffers: an earlier frame may still be reading the other's.
        std::byte* const addresses = device.mappedMemory(m_rayAddresses[frameSlot]).data();
        for (std::size_t mesh = 0; mesh < m_rayMeshes.size(); ++mesh)
        {
            const Rhi::AccelerationStructureHandle structure = m_rayMeshes[mesh].structure;
            const std::uint64_t address = structure.isSet() ? device.accelerationStructureAddress(structure) : 0;
            std::memcpy(addresses + mesh * sizeof(address), &address, sizeof(address));
        }
        writeBuffer(device, m_rayInputs[frameSlot],
                    Shader::RayInstanceInputs{.transformBuffer = device.bindlessIndex(m_transformBuffer),
                                              .infoBuffer = device.bindlessIndex(m_infoBuffer),
                                              .materialBuffer = device.bindlessIndex(m_materialBuffer),
                                              .materialCount = static_cast<std::uint32_t>(m_materials.size()),
                                              .addressBuffer = device.bindlessIndex(m_rayAddresses[frameSlot]),
                                              .meshCount = static_cast<std::uint32_t>(m_rayMeshes.size()),
                                              .output = device.bindlessStorageIndex(m_rayInstances.buffer),
                                              .instanceCount = count});
        m_rayMaterials = m_materialRevision;
        m_rayMaterialCount = m_materials.size();
        m_raySceneStale = false;
    }

    m_rayInstances.resource = graph.import(m_rayInstances.buffer, m_rayInstances.state, "Ray instances");
    m_raySceneBuffer.resource = graph.import(m_raySceneBuffer.buffer, m_raySceneBuffer.state, "Ray scene");
    m_raySceneAdded = true;
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(m_rayInputs[frameSlot]);
    graph.addPass({.name = "Write ray instances",
                   .accesses = {{m_transformResource, ResourceState::ShaderRead},
                                {m_infoResource, ResourceState::ShaderRead},
                                {m_rayInstances.resource, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, count](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(m_rayPipelines->instances));
                       list.setPushConstants(push);
                       list.dispatch(groupsFor(count, c_instanceGroupSize));
                   },
                   .small = true,
                   .skipped = !build});
    graph.addPass({.name = "Build ray scene",
                   .accesses = {{m_rayInstances.resource, ResourceState::AccelerationInput},
                                {m_raySceneBuffer.resource, ResourceState::AccelerationWrite}},
                   .record =
                       [structure = m_rayScene, instances = m_rayInstances.buffer, count,
                        builds = std::move(builds)](Rhi::IRhiCommandList& list)
                   {
                       for (const std::function<void(Rhi::IRhiCommandList&)>& mesh : builds)
                       {
                           mesh(list);
                       }
                       list.buildSceneStructure(structure, instances, count);
                   },
                   .small = true,
                   .skipped = !build});
    m_raySceneReady = true;
}

void GpuScene::destroyRayScene(Rhi::IRhiDevice& device)
{
    for (const RayMesh& mesh : m_rayMeshes)
    {
        device.destroy(mesh.structure);
    }
    m_rayMeshes.clear();
    for (auto& [mesh, deformed] : m_deformed)
    {
        device.destroy(deformed.positions);
        deformed.positions = {};
        deformed.positionsState = Rhi::ResourceState::Undefined;
        deformed.positionsVersion = 0;
        deformed.rayVersion = 0;
    }
    device.destroy(m_rayScene);
    m_rayScene = {};
    m_raySceneBuffer = {};
    device.destroy(m_rayInstances.buffer);
    m_rayInstances = {};
    m_rayCapacity = 0;
    for (std::uint32_t slot = 0; slot < Rhi::c_maxFramesInFlight; ++slot)
    {
        device.destroy(m_rayInputs[slot]);
        device.destroy(m_rayAddresses[slot]);
        m_rayInputs[slot] = {};
        m_rayAddresses[slot] = {};
    }
    device.destroy(m_raySampler);
    m_raySampler = {};
    m_raySceneStale = true;
    m_raySceneReady = false;
    m_raySceneAdded = false;
}

// ---- A view's lights ------------------------------------------------------------------------------------------------

void GpuScene::chooseRayLights(View& view, const Shader::FrameConstants& constants)
{
    RayShadows& rays = view.rays;
    for (RaySlot& slot : rays.tracedLights)
    {
        slot.active = false;
    }
    if (!raysWanted())
    {
        return;
    }
    RaySlot& sun = rays.tracedLights[0];
    sun.active = m_shadowSettings.enabled && constants.sunDirection.w > 0.0F;
    sun.light = {}; // the heap indices are filled in when the passes are added
    sun.light.position = {constants.sunDirection.x, constants.sunDirection.y, constants.sunDirection.z, 0.0F};
    sun.light.size = std::tan(std::clamp(m_lighting.sunAngle, 0.0F, 1.0F) * 0.5F);
    sun.light.kind = MEOW2_RAY_LIGHT_SUN;
    if (!m_lightShadowsWanted)
    {
        return;
    }

    /// A light that could be traced.
    struct Candidate
    {
        std::uint64_t key = 0;   ///< Its name from frame to frame.
        std::size_t index = 0;   ///< Its place in the view's lights.
        float importance = 0.0F; ///< Pixels across.
    };
    LightGrid& grid = view.lightGrid;
    std::vector<Candidate> candidates;
    for (std::size_t i = 0; i < grid.lights.size(); ++i)
    {
        const LightDesc& light = m_lights[grid.sources[i]];
        if (light.castShadows)
        {
            candidates.push_back({.key = lightKeyOf(light, grid.sources[i]),
                                  .index = i,
                                  .importance = pixelsAcross(lightBounds(light), constants)});
        }
    }
    const std::size_t room = rays.tracedLights.size() - 1;
    if (candidates.size() > room)
    {
        std::ranges::partial_sort(
            candidates, candidates.begin() + static_cast<std::ptrdiff_t>(room),
            [](const Candidate& a, const Candidate& b)
            { return a.importance != b.importance ? a.importance > b.importance : a.key < b.key; });
        candidates.resize(room);
    }
    const auto use = [&](std::size_t slot, const Candidate& candidate)
    {
        const LightDesc& light = m_lights[grid.sources[candidate.index]];
        Shader::LightData& data = grid.lights[candidate.index];
        RaySlot& traced = rays.tracedLights[slot];
        traced.active = true;
        traced.light = {};
        traced.light.position = data.position;
        traced.light.direction = data.direction;
        traced.light.size = std::max(light.size, 0.0F);
        traced.light.nearPlane = nearPlaneOf(light);
        traced.light.kind = MEOW2_RAY_LIGHT_LAMP;
        // Bit 0 says cube or cone for the light's map, which forward and blended surfaces still read.
        data.shadow.z += static_cast<float>(slot * 2);
    };
    // Lights that had a slot keep it, and with it the frames their denoiser has gathered; the rest take what's free.
    std::erase_if(candidates,
                  [&](const Candidate& candidate)
                  {
                      const auto kept =
                          std::find_if(rays.tracedLights.begin() + 1, rays.tracedLights.end(),
                                       [&](const RaySlot& slot) { return !slot.active && slot.key == candidate.key; });
                      if (kept == rays.tracedLights.end())
                      {
                          return false;
                      }
                      use(static_cast<std::size_t>(kept - rays.tracedLights.begin()), candidate);
                      return true;
                  });
    for (const Candidate& candidate : candidates)
    {
        const auto free = std::find_if(rays.tracedLights.begin() + 1, rays.tracedLights.end(),
                                       [](const RaySlot& slot) { return !slot.active; });
        free->key = candidate.key;
        free->history = false;
        use(static_cast<std::size_t>(free - rays.tracedLights.begin()), candidate);
    }
}

bool GpuScene::ensureRayShadows(Rhi::IRhiDevice& device, View& view)
{
    RayShadows& rays = view.rays;
    if (rays.width != view.gBufferWidth || rays.height != view.gBufferHeight)
    {
        destroyRayShadows(device, rays);
        rays.width = view.gBufferWidth;
        rays.height = view.gBufferHeight;
    }
    const auto texture = [&](TrackedTexture& out, Rhi::RhiFormat format, const std::string& name)
    {
        if (!out.texture.isSet())
        {
            Result<Rhi::TextureHandle> made = device.createTexture({.width = rays.width,
                                                                    .height = rays.height,
                                                                    .format = format,
                                                                    .storage = true,
                                                                    .tag = Memory::MemTag::Renderer,
                                                                    .name = name});
            out = {.texture = made ? *made : Rhi::TextureHandle{}};
        }
        return out.texture.isSet();
    };
    const auto buffer = [&](TrackedBuffer& out, std::uint64_t size, const std::string& name)
    {
        if (!out.buffer.isSet())
        {
            out = {.buffer = makeRayBuffer(device, size, Rhi::RhiMemory::GpuOnly, name.c_str())};
        }
        return out.buffer.isSet();
    };
    if (!m_raySampler.isSet())
    {
        Result<Rhi::SamplerHandle> made = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                                .addressU = Rhi::SamplerAddress::Clamp,
                                                                .addressV = Rhi::SamplerAddress::Clamp,
                                                                .name = "Shadow history"});
        if (!made)
        {
            return false;
        }
        m_raySampler = *made;
    }
    for (Rhi::BufferHandle& constants : rays.constants)
    {
        if (!constants.isSet())
        {
            constants = makeRayBuffer(device, c_constantBytes, Rhi::RhiMemory::Upload, "Ray shadow constants");
        }
        if (!constants.isSet())
        {
            return false;
        }
    }
    if (!texture(rays.previousDepth, Rhi::RhiFormat::R32Float, "Previous depth"))
    {
        return false;
    }
    const std::uint64_t wide = groupsFor(rays.width, 8);
    for (std::size_t i = 0; i < rays.tracedLights.size(); ++i)
    {
        RaySlot& slot = rays.tracedLights[i];
        if (!slot.active)
        {
            continue;
        }
        const auto named = [i](const char* what)
        {
            return std::format("Ray shadow {} {}", i, what);
        };
        if (!buffer(slot.mask, wide * groupsFor(rays.height, 4) * sizeof(std::uint32_t), named("rays")) ||
            !buffer(slot.tiles, wide * groupsFor(rays.height, 8) * sizeof(std::uint32_t), named("tiles")) ||
            !texture(slot.scratch, Rhi::RhiFormat::Rg16Float, named("scratch")) ||
            !texture(slot.past, Rhi::RhiFormat::Rg16Float, named("history")) ||
            !texture(slot.moments[0], Rhi::RhiFormat::Rg11b10Float, named("moments 0")) ||
            !texture(slot.moments[1], Rhi::RhiFormat::Rg11b10Float, named("moments 1")) ||
            !texture(slot.result, Rhi::RhiFormat::R8Unorm, named("result")))
        {
            return false;
        }
    }
    return true;
}

void GpuScene::destroyRayShadows(Rhi::IRhiDevice& device, RayShadows& rays)
{
    for (RaySlot& slot : rays.tracedLights)
    {
        device.destroy(slot.mask.buffer);
        device.destroy(slot.tiles.buffer);
        for (const TrackedTexture* texture :
             {&slot.scratch, &slot.past, &slot.moments[0], &slot.moments[1], &slot.result})
        {
            device.destroy(texture->texture);
        }
        // Who has the slot stays: chooseRayLights() may already have run for this frame.
        slot = {.key = slot.key, .active = slot.active, .light = slot.light};
    }
    device.destroy(rays.previousDepth.texture);
    rays.previousDepth = {};
    for (Rhi::BufferHandle& constants : rays.constants)
    {
        device.destroy(constants);
        constants = {};
    }
    rays.width = 0;
    rays.height = 0;
}

// ---- The passes -----------------------------------------------------------------------------------------------------

std::uint32_t GpuScene::addRayShadowPasses(View& view, RenderGraph& graph, std::uint32_t frameSlot,
                                           const Shader::PushConstants& push, Rhi::TextureHandle depth,
                                           std::vector<GraphAccess>& results)
{
    using namespace DirectX;
    using Rhi::ResourceState;
    RayShadows& rays = view.rays;
    Rhi::IRhiDevice& device = m_device.device();
    if (!m_raySceneReady || std::ranges::none_of(rays.tracedLights, &RaySlot::active) ||
        !ensureRayShadows(device, view))
    {
        return 0;
    }
    rays.frame = true;

    // This frame's clip space → last frame's: back to where the point is around this camera, over to the last one, and
    // through its projection.
    const XMMATRIX relative = XMLoadFloat4x4(&view.relative);
    const XMMATRIX inverse = XMMatrixInverse(nullptr, relative);
    const Math::Mat4& before = view.hasPrevious ? view.previousRelative : view.relative;
    const Math::Vec4& camera = view.hasPrevious ? view.previousCamera : view.camera;
    const XMMATRIX moved =
        XMMatrixTranslation(view.camera.x - camera.x, view.camera.y - camera.y, view.camera.z - camera.z);
    Shader::RayShadowConstants constants{};
    XMStoreFloat4x4(&constants.reprojection,
                    XMMatrixMultiply(XMMatrixMultiply(inverse, moved), XMLoadFloat4x4(&before)));
    XMStoreFloat4x4(&constants.inverseViewProjection, inverse);
    XMStoreFloat4x4(&constants.inverseProjection, XMMatrixInverse(nullptr, XMLoadFloat4x4(&view.projection)));
    constants.width = rays.width;
    constants.height = rays.height;
    constants.frameNumber = rays.frameNumber;
    constants.scene = device.bindlessIndex(m_rayScene);
    constants.meshBuffer = device.bindlessIndex(m_meshBuffer);
    constants.depth = device.bindlessIndex(depth);
    constants.normal = device.bindlessIndex(view.gBuffer[1]);
    constants.motion = device.bindlessIndex(view.gBuffer[4]);
    constants.previousDepth = device.bindlessIndex(rays.previousDepth.texture);
    constants.previousDepthStorage = device.bindlessStorageIndex(rays.previousDepth.texture, 0);
    constants.linearSampler = device.bindlessIndex(m_raySampler);

    const auto importTexture = [&graph](TrackedTexture& texture, const std::string& name)
    {
        texture.resource = graph.import(texture.texture, texture.state, name);
    };
    importTexture(rays.previousDepth, "Previous depth");
    // The moments swap roles every frame: what was written last frame is read in this one.
    const std::uint32_t current = rays.frameNumber & 1U;
    const std::uint32_t previous = current ^ 1U;
    std::array<Shader::RayShadowLight, MEOW2_RAY_SHADOW_SLOTS> lights{};
    std::array<std::uint32_t, MEOW2_RAY_SHADOW_SLOTS> resultIndices{};
    std::vector<std::uint32_t> active;
    for (std::uint32_t i = 0; i < rays.tracedLights.size(); ++i)
    {
        RaySlot& slot = rays.tracedLights[i];
        if (!slot.active)
        {
            continue;
        }
        active.push_back(i);
        slot.mask.resource = graph.import(slot.mask.buffer, slot.mask.state, std::format("Ray shadow {} rays", i));
        slot.tiles.resource = graph.import(slot.tiles.buffer, slot.tiles.state, std::format("Ray shadow {} tiles", i));
        importTexture(slot.scratch, std::format("Ray shadow {} scratch", i));
        importTexture(slot.past, std::format("Ray shadow {} history", i));
        importTexture(slot.moments[0], std::format("Ray shadow {} moments 0", i));
        importTexture(slot.moments[1], std::format("Ray shadow {} moments 1", i));
        importTexture(slot.result, std::format("Ray shadow {} result", i));
        Shader::RayShadowLight& light = lights[i];
        light = slot.light;
        light.firstFrame = slot.history ? 0U : 1U;
        light.mask = device.bindlessIndex(slot.mask.buffer);
        light.maskStorage = device.bindlessStorageIndex(slot.mask.buffer);
        light.tiles = device.bindlessIndex(slot.tiles.buffer);
        light.tilesStorage = device.bindlessStorageIndex(slot.tiles.buffer);
        light.scratch = device.bindlessIndex(slot.scratch.texture);
        light.scratchStorage = device.bindlessStorageIndex(slot.scratch.texture, 0);
        light.history = device.bindlessIndex(slot.past.texture);
        light.historyStorage = device.bindlessStorageIndex(slot.past.texture, 0);
        light.previousMoments = device.bindlessIndex(slot.moments[previous].texture);
        light.momentsStorage = device.bindlessStorageIndex(slot.moments[current].texture, 0);
        light.resultStorage = device.bindlessStorageIndex(slot.result.texture, 0);
        resultIndices[i] = device.bindlessIndex(slot.result.texture);
        results.push_back({slot.result.resource, ResourceState::ShaderRead});
    }
    constants.result0 = resultIndices[0];
    constants.result1 = resultIndices[1];
    constants.result2 = resultIndices[2];
    constants.result3 = resultIndices[3];
    constants.result4 = resultIndices[4];
    rays.lights = static_cast<std::uint32_t>(active.size());
    writeBuffer(device, rays.constants[frameSlot], constants);
    std::memcpy(device.mappedMemory(rays.constants[frameSlot]).data() + sizeof(constants), lights.data(),
                sizeof(lights));

    Shader::PushConstants rayPush = push;
    rayPush.userData = device.bindlessIndex(rays.constants[frameSlot]);
    // Every pass handles all lights at once, so the graph has the same passes however many there are. What they read
    // and write is each light's own, so their dispatches need no barriers between them.
    const auto addPass = [&](const char* name, PipelineId pipeline, std::uint32_t groupHeight,
                             std::vector<GraphAccess> accesses, const auto& perLight)
    {
        for (const std::uint32_t i : active)
        {
            perLight(rays.tracedLights[i], accesses);
        }
        graph.addPass({.name = name,
                       .accesses = std::move(accesses),
                       .record =
                           [this, pipeline, rayPush, active, x = groupsFor(rays.width, 8),
                            y = groupsFor(rays.height, groupHeight)](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(m_pipelines.get(pipeline));
                           for (const std::uint32_t light : active)
                           {
                               Shader::PushConstants own = rayPush;
                               own.instance = light;
                               list.setPushConstants(own);
                               list.dispatch(x, y);
                           }
                       },
                       .small = true});
    };
    const GraphAccess readDepth{view.depthResource, ResourceState::ShaderRead};
    const GraphAccess readNormals{view.gBufferResources[1], ResourceState::ShaderRead};
    addPass("Trace shadow rays", m_rayPipelines->trace, 4,
            {readDepth,
             readNormals,
             {m_infoResource, ResourceState::ShaderRead},
             {m_raySceneBuffer.resource, ResourceState::AccelerationRead}},
            [](const RaySlot& slot, std::vector<GraphAccess>& accesses)
            { accesses.push_back({slot.mask.resource, ResourceState::ShaderWrite}); });
    addPass("Classify shadow tiles", m_rayPipelines->classify, 8,
            {readDepth,
             readNormals,
             {view.gBufferResources[4], ResourceState::ShaderRead},
             {rays.previousDepth.resource, ResourceState::ShaderRead}},
            [current, previous](const RaySlot& slot, std::vector<GraphAccess>& accesses)
            {
                accesses.push_back({slot.mask.resource, ResourceState::ShaderRead});
                accesses.push_back({slot.past.resource, ResourceState::ShaderRead});
                accesses.push_back({slot.moments[previous].resource, ResourceState::ShaderRead});
                accesses.push_back({slot.moments[current].resource, ResourceState::ShaderWrite});
                accesses.push_back({slot.scratch.resource, ResourceState::ShaderWrite});
                accesses.push_back({slot.tiles.resource, ResourceState::ShaderWrite});
            });
    // Three blurs, each reaching twice as far as the last: scratch → history → scratch → result.
    using Member = TrackedTexture RaySlot::*;
    const std::array<std::tuple<const char*, Member, Member>, 3> filters{
        std::tuple{"Filter shadows 1", &RaySlot::scratch, &RaySlot::past},
        std::tuple{"Filter shadows 2", &RaySlot::past, &RaySlot::scratch},
        std::tuple{"Filter shadows 3", &RaySlot::scratch, &RaySlot::result}};
    for (std::size_t i = 0; i < filters.size(); ++i)
    {
        const auto& [name, from, to] = filters[i];
        addPass(name, m_rayPipelines->filters[i], 8, {readDepth, readNormals},
                [source = from, target = to](const RaySlot& slot, std::vector<GraphAccess>& accesses)
                {
                    accesses.push_back({slot.tiles.resource, ResourceState::ShaderRead});
                    accesses.push_back({(slot.*source).resource, ResourceState::ShaderRead});
                    accesses.push_back({(slot.*target).resource, ResourceState::ShaderWrite});
                });
    }
    graph.addPass(
        {.name = "Keep depth",
         .accesses = {readDepth, {rays.previousDepth.resource, ResourceState::ShaderWrite}},
         .record =
             [this, rayPush, x = groupsFor(rays.width, 8), y = groupsFor(rays.height, 8)](Rhi::IRhiCommandList& list)
         {
             list.setPipeline(m_pipelines.get(m_rayPipelines->keepDepth));
             list.setPushConstants(rayPush);
             list.dispatch(x, y);
         },
         .small = true});
    return rayPush.userData;
}

void GpuScene::endRayShadows(RayShadows& rays, const RenderGraph& graph)
{
    if (!rays.frame)
    {
        rays.lights = 0;
        for (RaySlot& slot : rays.tracedLights)
        {
            slot.history = false; // a gap: what they hold is too old to blend in
        }
        return;
    }
    rays.frame = false;
    ++rays.frameNumber;
    rays.previousDepth.state = graph.finalState(rays.previousDepth.resource);
    for (RaySlot& slot : rays.tracedLights)
    {
        slot.history = slot.active;
        if (!slot.active)
        {
            continue;
        }
        slot.mask.state = graph.finalState(slot.mask.resource);
        slot.tiles.state = graph.finalState(slot.tiles.resource);
        for (TrackedTexture* texture : {&slot.scratch, &slot.past, &slot.moments[0], &slot.moments[1], &slot.result})
        {
            texture->state = graph.finalState(texture->resource);
        }
    }
}
} // namespace Meow2::Renderer
