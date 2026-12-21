/// @file
/// @brief GpuScene's bounced light (GpuScene.h): the grids of light probes around each view's camera, and the passes
///        that trace rays from them and store what comes back (shaders/Probes.hlsl).

#include "LightShadowMath.h"

#include <Meow2/Graphics/Renderer/GpuScene.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

/// @brief Where a view's ProbeChange records start in its constants.
constexpr std::uint64_t c_changesOffset =
    sizeof(Shader::ProbeConstants) + std::uint64_t{MEOW2_PROBE_LAMPS} * sizeof(Shader::LightData);

/// @brief Bytes of a view's constants: the shared ones, the lamps, then where the scene changed.
constexpr std::uint64_t c_constantBytes =
    c_changesOffset + std::uint64_t{MEOW2_PROBE_CHANGES} * sizeof(Shader::ProbeChange);

/// @brief Updates after a lamp, the sun, the sky or a material changed in which the probes take in new light quickly.
constexpr float c_lightRestart = MEOW2_PROBE_BOOST;

/// @brief Updates after an instance changed in which the probes around it take in new light quickly.
constexpr float c_instanceRestart = MEOW2_PROBE_BOOST / 2;

/// @brief Most changes noted while no view takes them; then one that covers everything takes their place.
constexpr std::size_t c_maxChangeRecords = 4096;

/// @brief Whether two colours (times their intensities) differ by more than a fraction of the brighter.
bool colorsDiffer(const Math::Color& a, float aScale, const Math::Color& b, float bScale, float fraction)
{
    const std::array<float, 3> first{a.r * aScale, a.g * aScale, a.b * aScale};
    const std::array<float, 3> second{b.r * bScale, b.g * bScale, b.b * bScale};
    float largest = 0.0F;
    float apart = 0.0F;
    for (std::size_t i = 0; i < 3; ++i)
    {
        largest = std::max({largest, std::abs(first.at(i)), std::abs(second.at(i))});
        apart = std::max(apart, std::abs(first.at(i) - second.at(i)));
    }
    return apart > fraction * largest;
}

/// @brief Whether two unit-ish directions are more than an angle apart.
bool directionsDiffer(const Math::Vec3& a, const Math::Vec3& b, float radians)
{
    const float lengths = std::sqrt((a.x * a.x + a.y * a.y + a.z * a.z) * (b.x * b.x + b.y * b.y + b.z * b.z));
    return a.x * b.x + a.y * b.y + a.z * b.z < std::cos(radians) * lengths;
}

/// @brief Whether the sun or the sky changed enough to change the light that bounces around.
bool lightingDiffers(const SceneLighting& a, const SceneLighting& b)
{
    constexpr float c_degree = 0.0174533F;
    return directionsDiffer(a.sunDirection, b.sunDirection, c_degree) ||
           colorsDiffer(a.sunColor, a.sunIntensity, b.sunColor, b.sunIntensity, 0.03F) ||
           colorsDiffer(a.skyColor, 1.0F, b.skyColor, 1.0F, 0.03F) ||
           colorsDiffer(a.groundColor, 1.0F, b.groundColor, 1.0F, 0.03F);
}

/// @brief Whether a lamp changed enough to change the light that bounces around it.
bool lampDiffers(const LightDesc& a, const LightDesc& b)
{
    const float dx = a.position.x - b.position.x;
    const float dy = a.position.y - b.position.y;
    const float dz = a.position.z - b.position.z;
    const float moved = std::max(0.05F, 0.02F * std::min(a.range, b.range));
    return a.spot != b.spot || a.castShadows != b.castShadows || dx * dx + dy * dy + dz * dz > moved * moved ||
           colorsDiffer(a.color, a.intensity, b.color, b.intensity, 0.05F) ||
           std::abs(a.range - b.range) > 0.05F * std::max(a.range, b.range) ||
           (a.spot && (directionsDiffer(a.direction, b.direction, 0.035F) ||
                       std::abs(a.innerAngle - b.innerAngle) > 0.02F || std::abs(a.outerAngle - b.outerAngle) > 0.02F));
}

/// @brief The box a lamp's light reaches.
Math::Aabb lampBox(const LightDesc& light)
{
    return {.center = light.position, .extents = {light.range, light.range, light.range}};
}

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
    if (probes.rays.buffer.isSet() && probes.rayCapacity != m_bounceSettings.rays)
    {
        device.destroy(probes.rays.buffer); // made again below for the quality now set: 7 MB at Low, 28 MB at High
        probes.rays = {};
    }
    probes.rayCapacity = m_bounceSettings.rays;
    return texture(probes.light, MEOW2_PROBE_LIGHT_SIZE, Rhi::RhiFormat::Rgba16Float, "Probe light") &&
           texture(probes.distance, MEOW2_PROBE_DISTANCE_SIZE, Rhi::RhiFormat::Rg16Float, "Probe distance") &&
           buffer(probes.states.buffer, c_probes * MEOW2_PROBE_CASCADES * sizeof(Shader::ProbeState),
                  Rhi::RhiMemory::GpuOnly, "Probe states") &&
           buffer(probes.rays.buffer, c_probes * c_updatesPerFrame * m_bounceSettings.rays * c_rayBytes,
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

Math::Aabb GpuScene::instanceBox(const InstanceDesc& desc) const
{
    if (desc.mesh >= m_meshes.size())
    {
        return {};
    }
    return Math::transformAabb(m_meshes[desc.mesh].bounds, DirectX::XMLoadFloat4x4(&desc.world));
}

void GpuScene::noteProbeChange(const Math::Aabb& box, float restart)
{
    if (!m_bouncedLightWanted)
    {
        return; // probes made later start fresh anyway
    }
    if (m_probeChanges.size() >= c_maxChangeRecords)
    {
        m_probeChanges.clear();
        m_probeChanges.push_back({.serial = ++m_probeChangeSerial, .restart = c_lightRestart, .everywhere = true});
        return;
    }
    m_probeChanges.push_back({.serial = ++m_probeChangeSerial, .box = box, .restart = restart});
}

void GpuScene::noteInstanceChange(const InstanceDesc& desc)
{
    if (desc.material < m_materials.size())
    {
        const Math::Color& glow = m_materials[desc.material].emissiveFactor;
        if (glow.r + glow.g + glow.b > 0.0F)
        {
            if (m_bouncedLightWanted)
            {
                m_probeChanges.push_back(
                    {.serial = ++m_probeChangeSerial, .restart = c_lightRestart, .everywhere = true});
            }
            return;
        }
    }
    noteProbeChange(instanceBox(desc), c_instanceRestart);
}

void GpuScene::noteLightingChanges()
{
    if (m_sky != m_probeSky || m_materialRevision != m_probeMaterials || m_bounceStrength != m_probeStrength ||
        lightingDiffers(m_lighting, m_probeLighting))
    {
        m_probeLighting = m_lighting;
        m_probeSky = m_sky;
        m_probeMaterials = m_materialRevision;
        m_probeStrength = m_bounceStrength;
        if (m_bouncedLightWanted)
        {
            m_probeChanges.push_back({.serial = ++m_probeChangeSerial, .restart = c_lightRestart, .everywhere = true});
        }
    }
    // The lamps, matched by key (or by place in the list for those without). What's kept for one that changed only a
    // little stays as it was, so slow changes add up until they count.
    std::vector<LightDesc> kept;
    kept.reserve(m_lights.size());
    std::vector<bool> matched(m_probeLamps.size(), false);
    for (std::size_t i = 0; i < m_lights.size(); ++i)
    {
        const LightDesc& lamp = m_lights[i];
        std::size_t found = m_probeLamps.size();
        if (lamp.key != 0)
        {
            const auto same =
                std::ranges::find_if(m_probeLamps, [&](const LightDesc& old) { return old.key == lamp.key; });
            found = static_cast<std::size_t>(same - m_probeLamps.begin());
        }
        else if (i < m_probeLamps.size() && m_probeLamps[i].key == 0)
        {
            found = i;
        }
        if (found < m_probeLamps.size() && !matched[found])
        {
            matched[found] = true;
            const LightDesc& old = m_probeLamps[found];
            if (!lampDiffers(lamp, old))
            {
                kept.push_back(old);
                continue;
            }
            noteProbeChange(lampBox(old), c_lightRestart);
        }
        noteProbeChange(lampBox(lamp), c_lightRestart);
        kept.push_back(lamp);
    }
    for (std::size_t i = 0; i < m_probeLamps.size(); ++i)
    {
        if (!matched[i])
        {
            noteProbeChange(lampBox(m_probeLamps[i]), c_lightRestart); // gone
        }
    }
    m_probeLamps = std::move(kept);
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

    // Where the scene changed since this view last looked, for every grid; each gets them at its next update.
    noteLightingChanges();
    for (const ProbeChangeRecord& record : m_probeChanges)
    {
        if (record.serial <= probes.changesSeen)
        {
            continue;
        }
        const Math::MinMax corners = Math::toMinMax(record.box);
        for (std::uint32_t i = 0; i < MEOW2_PROBE_CASCADES; ++i)
        {
            if (record.everywhere || probes.pending.at(i).size() >= MEOW2_PROBE_CHANGES / 2)
            {
                probes.restartAll.at(i) = true; // too many to list: all start over
                probes.pending.at(i).clear();
            }
            else if (!probes.restartAll.at(i))
            {
                probes.pending.at(i).push_back({.low = {corners.min.x, corners.min.y, corners.min.z, 0.0F},
                                                .high = {corners.max.x, corners.max.y, corners.max.z, record.restart}});
            }
        }
    }
    probes.changesSeen = m_probeChangeSerial;
    std::uint64_t oldest = m_probeChangeSerial; // what every view with probes has taken can go
    for (const std::unique_ptr<View>& other : m_views)
    {
        if (other && other->probes.light.texture.isSet())
        {
            oldest = std::min(oldest, other->probes.changesSeen);
        }
    }
    std::erase_if(m_probeChanges, [oldest](const ProbeChangeRecord& record) { return record.serial <= oldest; });
    std::vector<Shader::ProbeChange> changes;
    std::uint32_t restartAll = 0;
    for (const std::uint32_t grid : probes.updated)
    {
        if (probes.restartAll.at(grid))
        {
            restartAll |= 1U << grid;
        }
        for (Shader::ProbeChange change : probes.pending.at(grid))
        {
            change.low.w = std::bit_cast<float>(1U << grid);
            changes.push_back(change);
        }
        probes.pending.at(grid).clear();
        probes.restartAll.at(grid) = false;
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
    out.rayCount = m_bounceSettings.rays;
    out.newest = m_bounceSettings.newest;
    out.changeCount = static_cast<std::uint32_t>(changes.size());
    out.restartAll = restartAll;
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
    std::memcpy(device.mappedMemory(probes.constants[frameSlot]).data() + c_changesOffset, changes.data(),
                changes.size() * sizeof(Shader::ProbeChange));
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
    addPass("Trace probe rays", m_probePipelines->trace, MEOW2_PROBES_PER_CASCADE,
            m_bounceSettings.rays / MEOW2_PROBE_RAY_GROUP, std::move(traceAccesses));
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
