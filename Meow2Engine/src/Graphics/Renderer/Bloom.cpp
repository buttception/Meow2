/// @file
/// @brief Bloom (Bloom.h).

#include "Meow2/Graphics/Renderer/Bloom.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_groupSize = 8;    // [numthreads] of every entry
constexpr std::uint32_t c_smallestSide = 4; // no level is smaller: it would be a few blocks, moving with every pixel

/// @brief A setting a file or a script may have made NaN, infinite or too small.
float atLeast(float value, float least)
{
    return std::isfinite(value) ? std::max(value, least) : least;
}

/// @brief A level's pass: one compute dispatch that writes `to`.
struct Step
{
    std::string name;
    PipelineId pipeline;
    std::vector<GraphAccess> accesses;
    std::uint32_t input;
    Rhi::TextureHandle to;
    std::uint32_t width;
    std::uint32_t height;
    float value;
};

void addStep(RenderGraph& graph, Rhi::IRhiDevice& device, PipelineLibrary& pipelines, Step step)
{
    const Shader::PushConstants push{.frameBuffer = step.width | (step.height << 16U),
                                     .instanceBuffer = device.bindlessStorageIndex(step.to),
                                     .instance = step.input,
                                     .userData = std::bit_cast<std::uint32_t>(step.value)};
    graph.addPass({.name = std::move(step.name),
                   .accesses = std::move(step.accesses),
                   .record =
                       [pipeline = pipelines.get(step.pipeline), push, width = step.width,
                        height = step.height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch((width + c_groupSize - 1) / c_groupSize, (height + c_groupSize - 1) / c_groupSize);
                   },
                   .small = true});
}
} // namespace

std::optional<BloomSettings> bloomSettings(const Scene::Environment& environment)
{
    const BloomSettings settings{.intensity = atLeast(environment.bloomIntensity, 0.0F),
                                 .threshold = atLeast(environment.bloomThreshold, 0.0F),
                                 .spread = std::min(atLeast(environment.bloomSpread, 0.0F), 1.0F)};
    return environment.bloom && settings.intensity > 0.0F ? std::optional{settings} : std::nullopt;
}

Bloom::Bloom(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    const auto add = [&](const char* entry, const char* name) -> std::optional<PipelineId>
    {
        Result<PipelineId> pipeline =
            pipelines.add(ComputePipelineRequest{.shader = shader, .entry = entry, .name = name});
        if (!pipeline)
        {
            MEOW2_LOG_ERROR(log, "No bloom, its pipeline '{}' wasn't built: {}", name, pipeline.error());
            return std::nullopt;
        }
        return *pipeline;
    };
    m_bright = add("csBright", "Bloom bright");
    m_down = add("csDown", "Bloom down");
    m_up = add("csUp", "Bloom up");
    // The textures are made on demand, so a new device has nothing to restore.
    m_deviceUser = device.addUser(
        "Bloom", [this](Rhi::IRhiDevice& old) { release(old); }, [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

Bloom::~Bloom()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void Bloom::release(Rhi::IRhiDevice& device)
{
    for (const Level& level : m_levels)
    {
        device.destroy(level.down); // deferred until the GPU is done with it
        device.destroy(level.up);
    }
    m_levels.clear();
    m_levelsUsed = false;
    m_width = 0;
    m_height = 0;
}

Result<void> Bloom::ensureLevels(Rhi::IRhiDevice& device, std::uint32_t width, std::uint32_t height)
{
    if (m_width == width && m_height == height)
    {
        return {};
    }
    release(device);
    m_width = width;
    m_height = height;
    const auto make = [&device](const Level& level, std::string name)
    {
        return device.createTexture({.width = level.width,
                                     .height = level.height,
                                     .format = Rhi::RhiFormat::Rgba16Float,
                                     .storage = true,
                                     .tag = Memory::MemTag::Renderer,
                                     .name = std::move(name)});
    };
    while (m_levels.size() < c_maxLevels)
    {
        width = (width + 1) / 2;
        height = (height + 1) / 2;
        if (std::min(width, height) < c_smallestSide)
        {
            break;
        }
        Level level{.width = width, .height = height};
        Result<Rhi::TextureHandle> down = make(level, std::format("Bloom down {}", m_levels.size() + 1));
        if (!down)
        {
            return Unexpected<Error>{down.error()};
        }
        level.down = *down;
        m_levels.push_back(level);
    }
    for (std::size_t i = 0; i + 1 < m_levels.size(); ++i)
    {
        Result<Rhi::TextureHandle> up = make(m_levels[i], std::format("Bloom up {}", i + 1));
        if (!up)
        {
            return Unexpected<Error>{up.error()};
        }
        m_levels[i].up = *up;
    }
    return {};
}

std::optional<BloomInput> Bloom::addPasses(RenderGraph& graph, GraphResource hdr, Rhi::TextureHandle texture,
                                           std::uint32_t width, std::uint32_t height, const BloomSettings& settings)
{
    if (!m_bright || !m_down || !m_up || m_failed)
    {
        return std::nullopt;
    }
    Rhi::IRhiDevice& device = m_device.device();
    if (Result<void> made = ensureLevels(device, width, height); !made)
    {
        MEOW2_LOG_ERROR(m_log, "No bloom: {}", made.error());
        release(device);
        m_failed = true;
        return std::nullopt;
    }
    if (m_levels.empty())
    {
        return std::nullopt;
    }
    using Rhi::ResourceState;
    // Written every frame before they're read, so what the last frame left in them doesn't matter; but it may still be
    // reading them when this one starts, which importing them as shader-read makes the first barrier wait for.
    const bool used = std::exchange(m_levelsUsed, true);
    const auto import = [&](Rhi::TextureHandle handle, const std::string& name)
    {
        return graph.import(handle, used ? ResourceState::ShaderRead : ResourceState::Undefined, name);
    };
    std::vector<GraphResource> down;
    for (std::size_t i = 0; i < m_levels.size(); ++i)
    {
        const Level& level = m_levels[i];
        down.push_back(import(level.down, std::format("Bloom down {}", i + 1)));
        const GraphResource from = i == 0 ? hdr : down[i - 1];
        const Rhi::TextureHandle input = i == 0 ? texture : m_levels[i - 1].down;
        addStep(graph, device, m_pipelines,
                {.name = i == 0 ? std::string{"Bloom bright"} : std::format("Bloom down {}", i + 1),
                 .pipeline = i == 0 ? *m_bright : *m_down,
                 .accesses = {{from, ResourceState::ShaderRead}, {down[i], ResourceState::ShaderWrite}},
                 .input = device.bindlessIndex(input),
                 .to = level.down,
                 .width = level.width,
                 .height = level.height,
                 .value = i == 0 ? settings.threshold : 0.0F});
    }
    GraphResource smaller = down.back();
    Rhi::TextureHandle smallerTexture = m_levels.back().down;
    for (std::size_t i = m_levels.size() - 1; i-- > 0;)
    {
        const Level& level = m_levels[i];
        const GraphResource up = import(level.up, std::format("Bloom up {}", i + 1));
        addStep(graph, device, m_pipelines,
                {.name = std::format("Bloom up {}", i + 1),
                 .pipeline = *m_up,
                 .accesses = {{smaller, ResourceState::ShaderRead},
                              {down[i], ResourceState::ShaderRead},
                              {up, ResourceState::ShaderWrite}},
                 .input = device.bindlessIndex(smallerTexture) | (device.bindlessIndex(level.down) << 16U),
                 .to = level.up,
                 .width = level.width,
                 .height = level.height,
                 .value = settings.spread});
        smaller = up;
        smallerTexture = level.up;
    }
    return BloomInput{.glow = smaller, .texture = smallerTexture, .intensity = settings.intensity};
}
} // namespace Meow2::Renderer
