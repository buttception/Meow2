/// @file
/// @brief GpuScene's bounced light (GpuScene.h): the grids of light probes around each view's camera, and the passes
///        that trace rays from them and store what comes back (shaders/Probes.hlsl).

#include "LightShadowMath.h"

#include <Meow2/Graphics/Renderer/GpuScene.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <tuple>
#include <utility>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief Metres between the probes of the finest grid: a few to a room.
constexpr float c_finestSpacing = 0.75F;

/// @brief Grids updated per frame: the finest always, the others in turn.
constexpr std::uint32_t c_updatesPerFrame = 2;

/// @brief Bytes csTrace writes per ray.
constexpr std::uint64_t c_rayBytes = 8;

/// @brief Bytes of a view's constants: the shared ones, then the lamps.
constexpr std::uint64_t c_constantBytes =
    sizeof(Shader::ProbeConstants) + std::uint64_t{MEOW2_PROBE_LAMPS} * sizeof(Shader::LightData);

/// @brief Probe tiles across and down the light and distance textures.
constexpr std::uint32_t c_tilesWide = MEOW2_PROBES_X * MEOW2_PROBES_Z;
constexpr std::uint32_t c_tilesHigh = MEOW2_PROBES_Y * MEOW2_PROBE_CASCADES;

/// @brief Probes csUpdate handles per group.
constexpr std::uint32_t c_updateGroupSize = 64;

/// @brief Metres between a grid's probes.
constexpr float spacingOf(std::uint32_t cascade)
{
    return c_finestSpacing * static_cast<float>(1U << cascade);
}

/// @brief The lowest cell of a grid centred on a camera, along one axis: the bits of an int.
std::uint32_t lowestCell(float camera, float spacing, int count)
{
    // Cells past what probeSlot() (Probes.hlsli) can wrap are kept in range; nothing is drawn that far out.
    const float cell = std::clamp(std::floor(camera / spacing), -4e8F, 4e8F);
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(cell) - count / 2 + 1);
}

/// @brief How much a lamp's light matters to a view: its brightness, less the farther away it starts.
float lampImportance(const LightDesc& light, const Math::Vec4& camera)
{
    const Math::Sphere reach = lightBounds(light);
    const float distance =
        std::hypot(reach.center.x - camera.x, reach.center.y - camera.y, reach.center.z - camera.z) - reach.radius;
    const float brightness = std::max({light.color.r, light.color.g, light.color.b}) * light.intensity;
    const float away = 1.0F + std::max(distance, 0.0F);
    return brightness * light.range / (away * away);
}
} // namespace

Result<void> GpuScene::createProbePipelines()
{
    const Rhi::RhiAdapterInfo& adapter = m_device.device().adapter();
    if (!m_desc.probeShader.isValid() || !m_rayPipelines || !adapter.rayQueries || !adapter.storageReads)
    {
        return {};
    }
    ProbePipelines made{};
    for (const auto& [id, entry, name] : {std::tuple{&made.trace, "csTrace", "Trace probe rays"},
                                          std::tuple{&made.blendLight, "csBlendLight", "Blend probe light"},
                                          std::tuple{&made.blendDistance, "csBlendDistance", "Blend probe distance"},
                                          std::tuple{&made.update, "csUpdate", "Update probes"}})
    {
        Result<PipelineId> pipeline =
            m_pipelines.add(ComputePipelineRequest{.shader = m_desc.probeShader, .entry = entry, .name = name});
        if (!pipeline)
        {
            return Unexpected<Error>{pipeline.error()};
        }
        *id = *pipeline;
    }
    Result<PipelineId> show = m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.probeShader,
                                                                      .vertexEntry = "vsProbe",
                                                                      .pixelEntry = "psProbe",
                                                                      .colorFormat = m_desc.colorFormat,
                                                                      .depthFormat = Rhi::RhiFormat::D32Float,
                                                                      .cull = Rhi::CullMode::None,
                                                                      .name = "Show probes"});
    if (!show)
    {
        return Unexpected<Error>{show.error()};
    }
    made.show = *show;
    m_probePipelines = made;
    return {};
}

bool GpuScene::bouncedLightSupported() const
{
    // Asked each time: a backend switch can bring a device that can't.
    const Rhi::RhiAdapterInfo& adapter = m_device.device().adapter();
    return m_probePipelines.has_value() && m_rayPipelines.has_value() && adapter.rayQueries && adapter.storageReads;
}

bool GpuScene::probesWanted() const
{
    return m_bouncedLightWanted && m_liveInstances > 0 && bouncedLightSupported();
}

bool GpuScene::ensureProbes(Rhi::IRhiDevice& device, Probes& probes)
{
    const auto texture = [&](TrackedTexture& out, std::uint32_t tile, Rhi::RhiFormat format, const char* name)
    {
        if (!out.texture.isSet())
        {
            Result<Rhi::TextureHandle> made = device.createTexture({.width = c_tilesWide * (tile + 2),
                                                                    .height = c_tilesHigh * (tile + 2),
                                                                    .format = format,
                                                                    .storage = true,
                                                                    .tag = Memory::MemTag::Renderer,
                                                                    .name = name});
            out = {.texture = made ? *made : Rhi::TextureHandle{}};
        }
        return out.texture.isSet();
    };
    const auto buffer = [&](Rhi::BufferHandle& out, std::uint64_t size, Rhi::RhiMemory memory, const char* name)
    {
        if (!out.isSet())
        {
            Result<Rhi::BufferHandle> made =
                device.createBuffer({.size = size, .memory = memory, .tag = Memory::MemTag::Renderer, .name = name});
            out = made ? *made : Rhi::BufferHandle{};
        }
        return out.isSet();
    };
    for (Rhi::BufferHandle& constants : probes.constants)
    {
        if (!buffer(constants, c_constantBytes, Rhi::RhiMemory::Upload, "Probe constants"))
        {
            return false;
        }
    }
    if (!m_probeSampler.isSet())
    {
        Result<Rhi::SamplerHandle> made = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                                .addressU = Rhi::SamplerAddress::Clamp,
                                                                .addressV = Rhi::SamplerAddress::Clamp,
                                                                .name = "Probes"});
        if (!made)
        {
            return false;
        }
        m_probeSampler = *made;
    }
    constexpr std::uint64_t c_probes = std::uint64_t{MEOW2_PROBES_PER_CASCADE};
    return texture(probes.light, MEOW2_PROBE_LIGHT_SIZE, Rhi::RhiFormat::Rgba16Float, "Probe light") &&
           texture(probes.distance, MEOW2_PROBE_DISTANCE_SIZE, Rhi::RhiFormat::Rg16Float, "Probe distance") &&
           buffer(probes.states.buffer, c_probes * MEOW2_PROBE_CASCADES * sizeof(Shader::ProbeState),
                  Rhi::RhiMemory::GpuOnly, "Probe states") &&
           buffer(probes.rays.buffer, c_probes * c_updatesPerFrame * MEOW2_PROBE_RAYS * c_rayBytes,
                  Rhi::RhiMemory::GpuOnly, "Probe rays");
}

void GpuScene::destroyProbes(Rhi::IRhiDevice& device, Probes& probes)
{
    device.destroy(probes.light.texture);
    device.destroy(probes.distance.texture);
    device.destroy(probes.states.buffer);
    device.destroy(probes.rays.buffer);
    for (const Rhi::BufferHandle constants : probes.constants)
    {
        device.destroy(constants);
    }
    probes = {};
}

void GpuScene::writeProbes(View& view, std::uint32_t frameSlot, Shader::FrameConstants& constants)
{
    Probes& probes = view.probes;
    Rhi::IRhiDevice& device = m_device.device();
    constants.probes = 0;
    probes.wanted = probesWanted();
    if (!probes.wanted)
    {
        if (probes.light.texture.isSet() && !m_bouncedLightWanted)
        {
            destroyProbes(device, probes); // tens of megabytes: not kept for a setting that's off
        }
        return;
    }
    if (!ensureProbes(device, probes))
    {
        destroyProbes(device, probes);
        return; // out of GPU memory: the sky lights everything
    }

    // The finest grid every frame, the coarser ones in turn. A grid follows the camera only when it's updated: until
    // then its probes stay right where they are.
    probes.updated = {0U, 1U + probes.updates % (MEOW2_PROBE_CASCADES - 1U)};
    for (std::uint32_t i = 0; i < MEOW2_PROBE_CASCADES; ++i)
    {
        if (probes.cleared && i != probes.updated[0] && i != probes.updated[1])
        {
            continue;
        }
        const float spacing = spacingOf(i);
        probes.cascades[i] = {.cellX = lowestCell(constants.cameraPosition.x, spacing, MEOW2_PROBES_X),
                              .cellY = lowestCell(constants.cameraPosition.y, spacing, MEOW2_PROBES_Y),
                              .cellZ = lowestCell(constants.cameraPosition.z, spacing, MEOW2_PROBES_Z),
                              .spacing = spacing};
    }

    // The lamps whose light bounces: not only those in view, since light comes round corners.
    std::vector<std::pair<float, const LightDesc*>> lamps;
    for (const LightDesc& light : m_lights)
    {
        if (light.intensity > 0.0F && light.range > 0.0F)
        {
            lamps.emplace_back(lampImportance(light, constants.cameraPosition), &light);
        }
    }
    std::ranges::stable_sort(lamps, [](const auto& a, const auto& b) { return a.first > b.first; });
    lamps.resize(std::min(lamps.size(), std::size_t{MEOW2_PROBE_LAMPS}));

    Shader::ProbeConstants out{};
    std::ranges::copy(probes.cascades, std::begin(out.cascades));
    out.light = device.bindlessIndex(probes.light.texture);
    out.distance = device.bindlessIndex(probes.distance.texture);
    out.states = device.bindlessIndex(probes.states.buffer);
    out.rays = device.bindlessIndex(probes.rays.buffer);
    out.lightStorage = device.bindlessStorageIndex(probes.light.texture, 0);
    out.distanceStorage = device.bindlessStorageIndex(probes.distance.texture, 0);
    out.statesStorage = device.bindlessStorageIndex(probes.states.buffer);
    out.raysStorage = device.bindlessStorageIndex(probes.rays.buffer);
    out.meshBuffer = device.bindlessIndex(m_meshBuffer);
    out.transformBuffer = device.bindlessIndex(m_transformBuffer);
    out.linearSampler = device.bindlessIndex(m_probeSampler);
    out.lampCount = static_cast<std::uint32_t>(lamps.size());
    out.update = probes.updates;
    out.strength = m_bounceStrength;
    std::byte* mapped = device.mappedMemory(probes.constants[frameSlot]).data();
    std::memcpy(mapped, &out, sizeof(out)); // the scene's structure follows in addProbePasses()
    mapped += sizeof(out);
    for (const auto& [importance, light] : lamps)
    {
        Shader::LightData lamp = lightData(*light);
        lamp.shadow = {light->castShadows ? 0.0F : -1.0F, 0.0F, 0.0F, nearPlaneOf(*light)};
        std::memcpy(mapped, &lamp, sizeof(lamp));
        mapped += sizeof(lamp);
    }
    constants.probes = device.bindlessIndex(probes.constants[frameSlot]);
}

void GpuScene::addProbePasses(View& view, RenderGraph& graph, std::uint32_t frameSlot)
{
    using Rhi::ResourceState;
    Probes& probes = view.probes;
    Rhi::IRhiDevice& device = m_device.device();
    probes.frame = false;
    if (!probes.wanted || !probes.light.texture.isSet())
    {
        return;
    }
    if (!m_raySceneReady)
    {
        // Nothing to trace against after all (out of GPU memory): shading must not read the probes either.
        const std::uint32_t none = 0;
        std::memcpy(device.mappedMemory(view.frameBuffers[frameSlot]).data() + offsetof(Shader::FrameConstants, probes),
                    &none, sizeof(none));
        return;
    }
    probes.frame = true;
    const std::uint32_t scene = device.bindlessIndex(m_rayScene);
    std::memcpy(device.mappedMemory(probes.constants[frameSlot]).data() + offsetof(Shader::ProbeConstants, scene),
                &scene, sizeof(scene));

    probes.light.resource = graph.import(probes.light.texture, probes.light.state, "Probe light");
    probes.distance.resource = graph.import(probes.distance.texture, probes.distance.state, "Probe distance");
    probes.states.resource = graph.import(probes.states.buffer, probes.states.state, "Probe states");
    probes.rays.resource = graph.import(probes.rays.buffer, probes.rays.state, "Probe rays");
    graph.addPass(
        {.name = "Clear probes",
         .accesses = {{probes.states.resource, ResourceState::CopyTarget}},
         .record = [states = probes.states.buffer](Rhi::IRhiCommandList& list) { list.fillBuffer(states, 0); },
         .small = true,
         .skipped = probes.cleared});
    probes.cleared = true;

    Shader::PushConstants push{};
    push.frameBuffer = device.bindlessIndex(view.frameBuffers[frameSlot]);
    push.userData = device.bindlessIndex(probes.constants[frameSlot]);
    // The grids of a frame share each pass: their probes are in different places, so they need no barriers between
    // them.
    const auto addPass =
        [&](const char* name, PipelineId pipeline, std::uint32_t x, std::uint32_t y, std::vector<GraphAccess> accesses)
    {
        graph.addPass({.name = name,
                       .accesses = std::move(accesses),
                       .record =
                           [this, push, pipeline, x, y, updated = probes.updated](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(m_pipelines.get(pipeline));
                           for (std::uint32_t part = 0; part < updated.size(); ++part)
                           {
                               Shader::PushConstants own = push;
                               own.instance = updated[part];
                               own.instanceBuffer = part;
                               list.setPushConstants(own);
                               list.dispatch(x, y);
                           }
                       },
                       .small = true});
    };
    const GraphAccess readStates{probes.states.resource, ResourceState::ShaderRead};
    const GraphAccess readRays{probes.rays.resource, ResourceState::ShaderRead};
    std::vector<GraphAccess> traceAccesses = instanceReads();
    traceAccesses.insert(traceAccesses.end(), {{m_raySceneBuffer.resource, ResourceState::AccelerationRead},
                                               {probes.light.resource, ResourceState::ShaderRead},
                                               {probes.distance.resource, ResourceState::ShaderRead},
                                               readStates,
                                               {probes.rays.resource, ResourceState::ShaderWrite}});
    addPass("Trace probe rays", m_probePipelines->trace, MEOW2_PROBES_PER_CASCADE, 1, std::move(traceAccesses));
    addPass("Blend probe light", m_probePipelines->blendLight, c_tilesWide, MEOW2_PROBES_Y,
            {readStates, readRays, {probes.light.resource, ResourceState::ShaderWrite}});
    addPass("Blend probe distance", m_probePipelines->blendDistance, c_tilesWide, MEOW2_PROBES_Y,
            {readStates, readRays, {probes.distance.resource, ResourceState::ShaderWrite}});
    addPass("Update probes", m_probePipelines->update, MEOW2_PROBES_PER_CASCADE / c_updateGroupSize, 1,
            {readRays, {probes.states.resource, ResourceState::ShaderWrite}});
}

void GpuScene::addProbeReads(const View& view, std::vector<GraphAccess>& accesses)
{
    if (view.probes.frame)
    {
        for (const GraphResource resource :
             {view.probes.light.resource, view.probes.distance.resource, view.probes.states.resource})
        {
            accesses.push_back({resource, Rhi::ResourceState::ShaderRead});
        }
    }
}

void GpuScene::endProbes(Probes& probes, const RenderGraph& graph)
{
    if (!probes.frame)
    {
        return;
    }
    probes.frame = false;
    ++probes.updates;
    probes.light.state = graph.finalState(probes.light.resource);
    probes.distance.state = graph.finalState(probes.distance.resource);
    probes.states.state = graph.finalState(probes.states.resource);
    probes.rays.state = graph.finalState(probes.rays.resource);
}
} // namespace Meow2::Renderer
