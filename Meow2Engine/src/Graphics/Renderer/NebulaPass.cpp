/// @file
/// @brief NebulaPass (NebulaPass.h).

#include <Meow2/Core/Assert.h>
#include <Meow2/Graphics/Renderer/NebulaPass.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
using Math::Vec3;
using Math::Vec4;
using Rhi::ResourceState;

// As in Nebula.hlsl.
constexpr std::size_t c_mostNebulas = 8;
constexpr std::size_t c_mostSuns = 4;
constexpr std::size_t c_mostLamps = 16;
constexpr std::uint32_t c_lightSize = 32;
constexpr std::uint32_t c_lightPhases = 8; ///< Frames until all of a nebula's light is new.

/// @brief The coarse picture's most lines, about; and it's at most half as fine as the scene.
constexpr std::uint32_t c_mostLines = 540;

/// @brief The share of a cloud's thickest parts it has on average, for how far lamps reach in it.
constexpr float c_meanDensity = 0.3F;

/// @brief Nebula.hlsl's NebulaData. Plain data.
struct NebulaGpu
{
    Vec4 center;
    Vec4 unitX;
    Vec4 unitY;
    Vec4 unitZ;
    Vec4 noiseX;
    Vec4 noiseY;
    Vec4 noiseZ;
    Vec4 color;
    Vec4 deep;
    Vec4 glow;
    Vec4 more;
};
static_assert(sizeof(NebulaGpu) == 176, "Nebula.hlsl reads 176 bytes per nebula");

/// @brief Nebula.hlsl's NebulaSun. Plain data.
struct SunGpu
{
    Vec4 position;
    Vec4 color;
};

/// @brief Nebula.hlsl's NebulaLamp. Plain data.
struct LampGpu
{
    Vec4 position;
    Vec4 color;
    Vec4 direction;
};

/// @brief Nebula.hlsl's NebulaConstants and what follows it in the buffer. Plain data.
struct ConstantsGpu
{
    Vec4 forward;
    Vec4 right;
    Vec4 up;
    Vec4 depthToView;
    Math::Mat4 previous;
    Vec4 moved;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t count;
    std::uint32_t sunCount;
    std::uint32_t lampCount;
    std::uint32_t frameNumber;
    std::uint32_t sceneDepth;
    std::uint32_t noise;
    std::uint32_t light;
    std::uint32_t lightStorage;
    std::uint32_t raw;
    std::uint32_t rawStorage;
    std::uint32_t depths;
    std::uint32_t depthsStorage;
    std::uint32_t history;
    std::uint32_t averageStorage;
    std::uint32_t average;
    std::uint32_t clampSampler;
    std::array<std::uint32_t, 2> padding;
    std::array<SunGpu, c_mostSuns> suns;
    std::array<LampGpu, c_mostLamps> lamps;
    std::array<NebulaGpu, c_mostNebulas> nebulas;
};
static_assert(offsetof(ConstantsGpu, suns) == 224, "Nebula.hlsl reads 224 bytes and then the suns");
static_assert(sizeof(ConstantsGpu) == 2528, "Nebula.hlsl reads 2528 bytes in all");

float lengthOf(const Vec3& v)
{
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

Vec3 between(const Vec3& from, const Vec3& to)
{
    return {to.x - from.x, to.y - from.y, to.z - from.z};
}

/// @brief A nebula in view, and how near. Plain data.
struct Seen
{
    const Effects::NebulaVolume* volume = nullptr;
    float distance = 0.0F; ///< From the camera to the ball around it; 0 inside.
    float radius = 0.0F;   ///< The ball's.
};

/// @brief The nebulas the camera may see, nearest first.
std::vector<Seen> nebulasInView(std::span<const Effects::NebulaVolume> volumes, const NebulaPassInputs& inputs)
{
    const Math::Mat4& v = inputs.viewMatrix;
    const Math::Mat4& p = inputs.projection;
    std::vector<Seen> seen;
    for (const Effects::NebulaVolume& volume : volumes)
    {
        const float radius =
            volume.box ? lengthOf(volume.half) : std::max({volume.half.x, volume.half.y, volume.half.z});
        const Vec3 to = between(inputs.camera, volume.center);
        const float x = to.x * v._11 + to.y * v._21 + to.z * v._31;
        const float y = to.x * v._12 + to.y * v._22 + to.z * v._32;
        const float z = to.x * v._13 + to.y * v._23 + to.z * v._33;
        // Behind, or outside one of the view's four sides: |x| · p11 = z is the side's plane.
        const float sideX = std::sqrt(p._11 * p._11 + 1.0F);
        const float sideY = std::sqrt(p._22 * p._22 + 1.0F);
        if (z < -radius || (std::abs(x) * p._11 - z) / sideX > radius || (std::abs(y) * p._22 - z) / sideY > radius)
        {
            continue;
        }
        seen.push_back({.volume = &volume, .distance = std::max(lengthOf(to) - radius, 0.0F), .radius = radius});
    }
    std::ranges::stable_sort(seen, std::ranges::less{}, &Seen::distance);
    if (seen.size() > c_mostNebulas)
    {
        seen.resize(c_mostNebulas);
    }
    return seen;
}

/// @brief The lamps that light the nebulas in view the most.
std::uint32_t chooseLamps(std::span<const LightDesc> lights, std::span<const Seen> seen, const Vec3& camera,
                          std::array<LampGpu, c_mostLamps>& out)
{
    struct Candidate
    {
        const LightDesc* light = nullptr;
        float strength = 0.0F;
        float extinction = 0.0F;
    };
    std::vector<Candidate> candidates;
    for (const LightDesc& light : lights)
    {
        if (light.everywhere || !(light.intensity * light.fogStrength > 0.0F))
        {
            continue;
        }
        Candidate best{.light = &light};
        for (const Seen& nebula : seen)
        {
            const float away = lengthOf(between(light.position, nebula.volume->center)) - nebula.radius;
            if (away >= light.range)
            {
                continue;
            }
            const float strength = light.intensity * light.fogStrength *
                                   (light.color.r + light.color.g + light.color.b) * light.range /
                                   (1.0F + std::max(away, 0.0F) + nebula.distance);
            if (strength > best.strength)
            {
                best.strength = strength;
                best.extinction = nebula.volume->extinction;
            }
        }
        if (best.strength > 0.0F)
        {
            candidates.push_back(best);
        }
    }
    std::ranges::stable_sort(candidates, std::ranges::greater{}, &Candidate::strength);
    const std::size_t count = std::min(candidates.size(), out.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        const LightDesc& light = *candidates[i].light;
        const Vec3 at = between(camera, light.position);
        const float bright = light.intensity * light.fogStrength;
        out[i] = {.position = {at.x, at.y, at.z, light.range},
                  .color = {light.color.r * bright, light.color.g * bright, light.color.b * bright,
                            candidates[i].extinction * c_meanDensity},
                  .direction = {light.direction.x, light.direction.y, light.direction.z,
                                light.spot ? std::cos(light.outerAngle) : -2.0F}};
    }
    return static_cast<std::uint32_t>(count);
}

/// @brief The suns: the main one, whose colour the shader takes from the frame, and those that are lamps.
std::uint32_t chooseSuns(const NebulaPassInputs& inputs, std::array<SunGpu, c_mostSuns>& out)
{
    out[0] = {.position = {inputs.sun.direction.x, inputs.sun.direction.y, inputs.sun.direction.z, 0.0F}, .color = {}};
    std::uint32_t count = 1;
    for (const LightDesc& light : inputs.lights)
    {
        if (!light.everywhere || count == c_mostSuns)
        {
            continue;
        }
        const Vec3 at = between(inputs.camera, light.position);
        // As a sun is given: how bright it is here, not one metre from it.
        const float bright = light.intensity / std::max(at.x * at.x + at.y * at.y + at.z * at.z, 1.0F);
        out[count++] = {.position = {at.x, at.y, at.z, 1.0F},
                        .color = {light.color.r * bright, light.color.g * bright, light.color.b * bright, 0.0F}};
    }
    return count;
}

/// @brief A nebula as the shader takes it.
NebulaGpu pack(const Effects::NebulaVolume& nebula, const Vec3& camera, std::size_t part)
{
    const Vec3 at = between(camera, nebula.center);
    const auto scaled = [](const Vec3& axis, float scale, float w)
    {
        return Vec4{axis.x * scale, axis.y * scale, axis.z * scale, w};
    };
    return {.center = {at.x, at.y, at.z, nebula.extinction},
            .unitX = scaled(nebula.axisX, 1.0F / nebula.half.x, nebula.coverage),
            .unitY = scaled(nebula.axisY, 1.0F / nebula.half.y, nebula.softness),
            .unitZ = scaled(nebula.axisZ, 1.0F / nebula.half.z, nebula.detail),
            .noiseX = scaled(nebula.axisX, nebula.noiseScale, nebula.noiseOffset.x),
            .noiseY = scaled(nebula.axisY, nebula.noiseScale, nebula.noiseOffset.y),
            .noiseZ = scaled(nebula.axisZ, nebula.noiseScale, nebula.noiseOffset.z),
            .color = {nebula.color.r, nebula.color.g, nebula.color.b, nebula.sunlight},
            .deep = {nebula.colorDeep.r, nebula.colorDeep.g, nebula.colorDeep.b, nebula.anisotropy},
            .glow = {nebula.glow.r, nebula.glow.g, nebula.glow.b, nebula.box ? 1.0F : 0.0F},
            .more = {static_cast<float>(part), nebula.noiseScale * static_cast<float>(Effects::NebulaNoise::c_size),
                     0.25F / nebula.noiseScale, 0.0F}};
}
} // namespace

NebulaPass::NebulaPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
                       Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    for (const auto& [pipeline, entry, name] : {std::tuple{&m_light, "csLight", "Light the nebulas"},
                                                std::tuple{&m_march, "csMarch", "Walk through the nebulas"},
                                                std::tuple{&m_average, "csAverage", "Average the nebulas"}})
    {
        if (Result<PipelineId> made =
                pipelines.add(ComputePipelineRequest{.shader = shader, .entry = entry, .name = name}))
        {
            *pipeline = *made;
        }
        else
        {
            MEOW2_LOG_ERROR(log, "Nebula pipeline not built: {}", made.error());
        }
    }
    if (Result<PipelineId> made = pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                                                        .vertexEntry = "vsFullscreen",
                                                                        .pixelEntry = "psNebula",
                                                                        .colorFormat = colorFormat,
                                                                        .depthFormat = Rhi::RhiFormat::Unknown,
                                                                        .depthWrite = false,
                                                                        .blend = Rhi::BlendMode::Alpha,
                                                                        .name = "Nebulas"}))
    {
        m_apply = *made;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "Nebula pipeline not built: {}", made.error());
    }
    if (Result<PipelineId> made = pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                                                        .options = {{"MULTISAMPLED", "1"}},
                                                                        .vertexEntry = "vsFullscreen",
                                                                        .pixelEntry = "psNebula",
                                                                        .colorFormat = colorFormat,
                                                                        .depthFormat = Rhi::RhiFormat::Unknown,
                                                                        .depthWrite = false,
                                                                        .blend = Rhi::BlendMode::Alpha,
                                                                        .multisampled = true,
                                                                        .name = "Nebulas (per sample)"}))
    {
        m_applyPerSample = *made;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "Nebula pipeline not built: {}", made.error());
    }
    // The textures come back on demand; only the average over the last frames is lost.
    m_deviceUser = device.addUser(
        "NebulaPass", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

NebulaPass::~NebulaPass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void NebulaPass::release(Rhi::IRhiDevice& device)
{
    for (auto& [id, view] : m_views)
    {
        destroy(device, view);
    }
    m_views.clear();
    device.destroy(m_noise);
    device.destroy(m_noiseUpload);
    device.destroy(m_sampler);
    m_noise = {};
    m_noiseUpload = {};
    m_sampler = {};
}

void NebulaPass::destroy(Rhi::IRhiDevice& device, View& view)
{
    for (const Tracked* texture : {&view.raw, &view.depths, &view.average[0], &view.average[1], &view.light})
    {
        device.destroy(texture->texture); // deferred until the GPU is done with it
    }
    for (const Rhi::BufferHandle buffer : view.constants)
    {
        device.destroy(buffer);
    }
    view = {};
}

void NebulaPass::setVolumes(std::span<const Effects::NebulaVolume> volumes, const Effects::NebulaNoise* noise)
{
    m_volumes.assign(volumes.begin(), volumes.end());
    if (noise == nullptr)
    {
        m_volumes.clear();
    }
    else if (m_noiseTexels.empty()) // it's always the same
    {
        m_noiseTexels.assign(noise->texels().begin(), noise->texels().end());
    }
}

bool NebulaPass::failed(const Error& error)
{
    if (!std::exchange(m_warned, true)) // once: it would be every frame
    {
        MEOW2_LOG_WARN(m_log, "Nebulas not drawn: {}", error);
    }
    return false;
}

bool NebulaPass::ensureNoise(RenderGraph& graph)
{
    Rhi::IRhiDevice& device = m_device.device();
    if (!m_sampler.isSet())
    {
        Result<Rhi::SamplerHandle> made = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                                .addressU = Rhi::SamplerAddress::Clamp,
                                                                .addressV = Rhi::SamplerAddress::Clamp,
                                                                .name = "Nebulas"});
        if (!made)
        {
            return failed(made.error());
        }
        m_sampler = *made;
    }
    if (m_noise.isSet())
    {
        return true;
    }
    constexpr std::uint32_t c_size = Effects::NebulaNoise::c_size;
    Result<Rhi::TextureHandle> made = device.createTexture({.width = c_size,
                                                            .height = c_size,
                                                            .slices = c_size,
                                                            .format = Rhi::RhiFormat::Rgba8Unorm,
                                                            .mipLevels = Effects::NebulaNoise::c_mipLevels,
                                                            .tag = Memory::MemTag::Renderer,
                                                            .name = "Nebula noise"});
    if (!made)
    {
        return failed(made.error());
    }
    Result<Rhi::BufferHandle> upload = device.createBuffer({.size = m_noiseTexels.size(),
                                                            .memory = Rhi::RhiMemory::Upload,
                                                            .tag = Memory::MemTag::Renderer,
                                                            .name = "Nebula noise upload"});
    if (!upload)
    {
        device.destroy(*made);
        return failed(upload.error());
    }
    m_noise = *made;
    m_noiseUpload = *upload;
    std::memcpy(device.mappedMemory(m_noiseUpload).data(), m_noiseTexels.data(), m_noiseTexels.size());
    graph.addPass({.name = "Upload the nebulas' noise",
                   .accesses = {},
                   .record =
                       [upload = m_noiseUpload, texture = m_noise](Rhi::IRhiCommandList& list)
                   {
                       list.barrier(texture, ResourceState::Undefined, ResourceState::CopyTarget);
                       std::uint64_t offset = 0;
                       for (std::uint32_t level = 0; level < Effects::NebulaNoise::c_mipLevels; ++level)
                       {
                           list.copyBufferToTexture(upload, texture, level, offset);
                           const std::uint64_t size = c_size >> level;
                           offset += size * size * size * 4;
                       }
                       list.barrier(texture, ResourceState::CopyTarget, ResourceState::ShaderRead);
                   },
                   .small = true});
    return true;
}

bool NebulaPass::ensure(View& view, std::uint32_t width, std::uint32_t height)
{
    Rhi::IRhiDevice& device = m_device.device();
    if (view.width != width || view.height != height)
    {
        destroy(device, view);
        view.width = width;
        view.height = height;
    }
    for (Rhi::BufferHandle& constants : view.constants)
    {
        if (!constants.isSet())
        {
            Result<Rhi::BufferHandle> made = device.createBuffer({.size = sizeof(ConstantsGpu),
                                                                  .memory = Rhi::RhiMemory::Upload,
                                                                  .tag = Memory::MemTag::Renderer,
                                                                  .name = "Nebula constants"});
            if (!made)
            {
                return failed(made.error());
            }
            constants = *made;
        }
    }
    for (const auto& [texture, name] :
         {std::pair{&view.raw, "Nebulas this frame"}, std::pair{&view.depths, "Nebula depths"},
          std::pair{&view.average[0], "Nebulas A"}, std::pair{&view.average[1], "Nebulas B"}})
    {
        if (!texture->texture.isSet())
        {
            Result<Rhi::TextureHandle> made = device.createTexture({.width = width,
                                                                    .height = height,
                                                                    .format = Rhi::RhiFormat::Rgba16Float,
                                                                    .storage = true,
                                                                    .tag = Memory::MemTag::Renderer,
                                                                    .name = name});
            if (!made)
            {
                return failed(made.error());
            }
            *texture = {.texture = *made};
        }
    }
    if (!view.light.texture.isSet())
    {
        Result<Rhi::TextureHandle> made =
            device.createTexture({.width = c_lightSize,
                                  .height = c_lightSize,
                                  .slices = c_lightSize * static_cast<std::uint32_t>(c_mostNebulas),
                                  .format = Rhi::RhiFormat::Rgba8Unorm,
                                  .storage = true,
                                  .tag = Memory::MemTag::Renderer,
                                  .name = "Light in the nebulas"});
        if (!made)
        {
            return failed(made.error());
        }
        view.light = {.texture = *made};
        view.parts = {};
    }
    return true;
}

std::uint32_t NebulaPass::addPasses(RenderGraph& graph, const NebulaPassInputs& inputs)
{
    Rhi::IRhiDevice& device = m_device.device();
    const auto known = m_views.find(inputs.view);
    if (m_volumes.empty())
    {
        if (known != m_views.end())
        {
            destroy(device, known->second); // a dozen MB
            m_views.erase(known);
        }
        return 0;
    }
    const bool perspective = inputs.projection._34 != 0.0F;
    const std::vector<Seen> seen = perspective ? nebulasInView(m_volumes, inputs) : std::vector<Seen>{};
    if (seen.empty() || !m_light || !m_march || !m_average || !m_apply || !m_applyPerSample || !ensureNoise(graph))
    {
        if (known != m_views.end())
        {
            known->second.history = false;
        }
        return 0;
    }
    const Rhi::TextureInfo scene = device.textureInfo(inputs.colorTexture);
    const std::uint32_t divisor = std::max(2U, (scene.height + c_mostLines - 1) / c_mostLines);
    View& view = m_views[inputs.view];
    if (!ensure(view, (scene.width + divisor - 1) / divisor, (scene.height + divisor - 1) / divisor))
    {
        return 0;
    }

    // Each nebula keeps its part of the light texture while it's in view; a new one's is worked out at once.
    std::array<std::size_t, c_mostNebulas> parts{};
    std::array<bool, c_mostNebulas> fresh{};
    for (std::uint64_t& owner : view.parts)
    {
        if (std::ranges::none_of(seen, [owner](const Seen& nebula) { return nebula.volume->key == owner; }))
        {
            owner = 0;
        }
    }
    for (std::size_t i = 0; i < seen.size(); ++i)
    {
        auto part = std::ranges::find(view.parts, seen[i].volume->key);
        if (part == view.parts.end())
        {
            part = std::ranges::find(view.parts, std::uint64_t{0});
            MEOW2_ASSERT(part != view.parts.end(), "There are as many parts as nebulas");
            *part = seen[i].volume->key;
            fresh.at(i) = true;
        }
        parts.at(i) = static_cast<std::size_t>(part - view.parts.begin());
    }

    const Math::Mat4& v = inputs.viewMatrix;
    const Math::Mat4& p = inputs.projection;
    const Vec3 right{v._11, v._21, v._31};
    const Vec3 up{v._12, v._22, v._32};
    const Vec3 forward{v._13, v._23, v._33};
    const float shiftX = -p._31 / p._11; // a camera that looks past its middle
    const float shiftY = -p._32 / p._22;
    Tracked& now = view.average.at(view.current);
    Tracked& before = view.average.at(1 - view.current);
    const bool history = view.history && inputs.previous.has_value();
    const Vec3 moved = between(inputs.previousCamera, inputs.camera);
    ConstantsGpu constants{.forward = {forward.x + right.x * shiftX + up.x * shiftY,
                                       forward.y + right.y * shiftX + up.y * shiftY,
                                       forward.z + right.z * shiftX + up.z * shiftY, 0.0F},
                           .right = {right.x / p._11, right.y / p._11, right.z / p._11, 0.0F},
                           .up = {up.x / p._22, up.y / p._22, up.z / p._22, 0.0F},
                           .depthToView = {p._33, p._43, p._34, p._44},
                           .previous = inputs.previous.value_or(Math::Mat4{}),
                           .moved = {moved.x, moved.y, moved.z, 0.0F},
                           .width = view.width,
                           .height = view.height,
                           .count = static_cast<std::uint32_t>(seen.size()),
                           .sunCount = 0,
                           .lampCount = 0,
                           .frameNumber = view.frameNumber++,
                           .sceneDepth = device.bindlessIndex(inputs.depthTexture),
                           .noise = device.bindlessIndex(m_noise),
                           .light = device.bindlessIndex(view.light.texture),
                           .lightStorage = device.bindlessStorageIndex(view.light.texture),
                           .raw = device.bindlessIndex(view.raw.texture),
                           .rawStorage = device.bindlessStorageIndex(view.raw.texture),
                           .depths = device.bindlessIndex(view.depths.texture),
                           .depthsStorage = device.bindlessStorageIndex(view.depths.texture),
                           .history = history ? device.bindlessIndex(before.texture) : 0,
                           .averageStorage = device.bindlessStorageIndex(now.texture),
                           .average = device.bindlessIndex(now.texture),
                           .clampSampler = device.bindlessIndex(m_sampler),
                           .padding = {},
                           .suns = {},
                           .lamps = {},
                           .nebulas = {}};
    constants.sunCount = chooseSuns(inputs, constants.suns);
    constants.lampCount = chooseLamps(inputs.lights, seen, inputs.camera, constants.lamps);
    for (std::size_t i = 0; i < seen.size(); ++i)
    {
        constants.nebulas.at(i) = pack(*seen[i].volume, inputs.camera, parts.at(i));
    }
    const Rhi::BufferHandle buffer = view.constants.at(inputs.frameSlot);
    std::memcpy(device.mappedMemory(buffer).data(), &constants, sizeof(constants));

    const auto import = [&graph](Tracked& texture, const char* name)
    {
        texture.resource = graph.import(texture.texture, texture.state, name);
        return *texture.resource;
    };
    const GraphResource light = import(view.light, "Light in the nebulas");
    const GraphResource raw = import(view.raw, "Nebulas this frame");
    const GraphResource depths = import(view.depths, "Nebula depths");
    const GraphResource average = import(now, "Nebulas");
    before.resource.reset();
    if (history)
    {
        import(before, "Last frame's nebulas");
    }
    view.drawn = true;

    Shader::PushConstants push{};
    push.frameBuffer = inputs.frameConstants;
    push.instanceBuffer = device.bindlessIndex(buffer);
    graph.addPass({.name = "Light the nebulas",
                   .accesses = {{light, ResourceState::ShaderWrite}},
                   .record =
                       [this, push, fresh, count = constants.count,
                        phase = constants.frameNumber % c_lightPhases](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(m_pipelines.get(*m_light));
                       for (std::uint32_t nebula = 0; nebula < count; ++nebula)
                       {
                           for (std::uint32_t i = 0; i < (fresh.at(nebula) ? c_lightPhases : 1U); ++i)
                           {
                               Shader::PushConstants own = push;
                               own.instance = nebula;
                               own.userData = (phase + i) % c_lightPhases;
                               list.setPushConstants(own);
                               list.dispatch(c_lightSize / 8, c_lightSize / 8, 1);
                           }
                       }
                   },
                   .small = true});
    const auto addCompute = [&](const char* name, PipelineId pipeline, std::vector<GraphAccess> accesses)
    {
        graph.addPass({.name = name,
                       .accesses = std::move(accesses),
                       .record =
                           [this, push, pipeline, width = view.width, height = view.height](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(m_pipelines.get(pipeline));
                           list.setPushConstants(push);
                           list.dispatch((width + 7) / 8, (height + 7) / 8, 1);
                       },
                       .small = true});
    };
    addCompute("Walk through the nebulas", *m_march,
               {{light, ResourceState::ShaderRead},
                {inputs.depth, ResourceState::ShaderRead},
                {raw, ResourceState::ShaderWrite},
                {depths, ResourceState::ShaderWrite}});
    std::vector<GraphAccess> averaging{
        {raw, ResourceState::ShaderRead}, {depths, ResourceState::ShaderRead}, {average, ResourceState::ShaderWrite}};
    if (history)
    {
        averaging.push_back({*before.resource, ResourceState::ShaderRead});
    }
    addCompute("Average the nebulas", *m_average, std::move(averaging));
    // With several samples each is dimmed by what's in front of its own surface, or edges would have a seam.
    const bool perSample = inputs.samples > 1;
    const PipelineId apply = perSample ? m_pipelines.variant(*m_applyPerSample, inputs.samples) : *m_apply;
    push.userData = perSample ? device.bindlessIndex(inputs.sampleDepthTexture) : 0;
    graph.addPass({.name = "Nebulas",
                   .accesses = {{inputs.color, ResourceState::ColorTarget},
                                {perSample ? inputs.sampleDepth : inputs.depth, ResourceState::ShaderRead},
                                {average, ResourceState::ShaderRead},
                                {depths, ResourceState::ShaderRead}},
                   .record =
                       [this, push, apply, color = inputs.colorTexture](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = color});
                       list.setPipeline(m_pipelines.get(apply));
                       list.setPushConstants(push);
                       list.draw(3);
                       list.endRendering();
                   },
                   .small = true});
    return constants.depths;
}

std::optional<GraphResource> NebulaPass::depths(std::uint32_t view) const
{
    const auto found = m_views.find(view);
    return found != m_views.end() && found->second.drawn ? found->second.depths.resource : std::nullopt;
}

std::uint32_t NebulaPass::depthsIndex(std::uint32_t view) const
{
    return depths(view) ? m_device.device().bindlessIndex(m_views.at(view).depths.texture) : 0;
}

void NebulaPass::endFrame(const RenderGraph& graph)
{
    // Its copy is recorded; the device keeps it until the GPU has run it. Not in ensureNoise(): a frame's second view
    // gets there before the first view's pass is recorded.
    if (m_noiseUpload.isSet())
    {
        m_device.device().destroy(std::exchange(m_noiseUpload, {}));
    }
    for (auto& [id, view] : m_views)
    {
        if (view.drawn)
        {
            for (Tracked* texture : {&view.raw, &view.depths, &view.average[0], &view.average[1], &view.light})
            {
                if (texture->resource)
                {
                    texture->state = graph.finalState(*texture->resource);
                    texture->resource.reset();
                }
            }
            view.current = 1 - view.current;
        }
        view.history = view.drawn; // a frame without them leaves a gap in the average
        view.drawn = false;
    }
}
} // namespace Meow2::Renderer
