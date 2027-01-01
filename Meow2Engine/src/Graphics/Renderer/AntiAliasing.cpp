/// @file
/// @brief The anti-aliasing setting and FXAA (AntiAliasing.h).

#include "Meow2/Graphics/Renderer/AntiAliasing.h"

#include <array>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_groupSize = 8; // [numthreads] of csFxaa

constexpr std::array<std::pair<AntiAliasing, std::string_view>, 5> c_names{{{AntiAliasing::Off, "off"},
                                                                            {AntiAliasing::Fxaa, "fxaa"},
                                                                            {AntiAliasing::Msaa2, "msaa2"},
                                                                            {AntiAliasing::Msaa4, "msaa4"},
                                                                            {AntiAliasing::Msaa8, "msaa8"}}};
} // namespace

std::string_view antiAliasingName(AntiAliasing antiAliasing)
{
    for (const auto& [value, name] : c_names)
    {
        if (value == antiAliasing)
        {
            return name;
        }
    }
    return c_names.front().second;
}

std::optional<AntiAliasing> parseAntiAliasing(std::string_view name)
{
    for (const auto& [value, known] : c_names)
    {
        if (known == name)
        {
            return value;
        }
    }
    return std::nullopt;
}

std::uint32_t antiAliasingSamples(AntiAliasing antiAliasing)
{
    switch (antiAliasing)
    {
        case AntiAliasing::Msaa2:
            return 2;
        case AntiAliasing::Msaa4:
            return 4;
        case AntiAliasing::Msaa8:
            return 8;
        case AntiAliasing::Off:
        case AntiAliasing::Fxaa:
            break;
    }
    return 1;
}

Fxaa::Fxaa(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    if (Result<PipelineId> made =
            pipelines.add(ComputePipelineRequest{.shader = shader, .entry = "csFxaa", .name = "FXAA"}))
    {
        m_pipeline = *made;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "No FXAA, its pipeline wasn't built: {}", made.error());
    }
    // The texture is made on demand, so a new device has nothing to restore.
    m_deviceUser = device.addUser(
        "Fxaa",
        [this](Rhi::IRhiDevice& old)
        {
            release(old);
            m_failed = false;
        },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

Fxaa::~Fxaa()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void Fxaa::release(Rhi::IRhiDevice& device)
{
    device.destroy(m_output); // deferred until the GPU is done with it
    m_output = {};
}

std::optional<Fxaa::Picture> Fxaa::addPass(RenderGraph& graph, GraphResource picture, Rhi::TextureHandle texture,
                                           std::uint32_t width, std::uint32_t height)
{
    using Rhi::ResourceState;
    if (!m_pipeline)
    {
        return std::nullopt;
    }
    Rhi::IRhiDevice& device = m_device.device();
    if (m_width != width || m_height != height)
    {
        release(device);
        m_width = width;
        m_height = height;
        m_failed = false;
    }
    if (!m_output.isSet() && !m_failed)
    {
        Result<Rhi::TextureHandle> made = device.createTexture({.width = width,
                                                                .height = height,
                                                                .format = Rhi::RhiFormat::Rgba16Float,
                                                                .renderTarget = true,
                                                                .storage = true,
                                                                .tag = Memory::MemTag::Renderer,
                                                                .name = "Smoothed picture"});
        if (made)
        {
            m_output = *made;
        }
        else
        {
            MEOW2_LOG_ERROR(m_log, "No FXAA: {}", made.error());
            m_failed = true;
        }
    }
    if (!m_output.isSet())
    {
        return std::nullopt;
    }
    const GraphResource output = graph.import(m_output, ResourceState::Undefined, "Smoothed picture");
    const Shader::PushConstants push{.frameBuffer = 0,
                                     .instanceBuffer = device.bindlessStorageIndex(m_output),
                                     .instance = 0,
                                     .userData = device.bindlessIndex(texture)};
    graph.addPass({.name = "FXAA",
                   .accesses = {{picture, ResourceState::ShaderRead}, {output, ResourceState::ShaderWrite}},
                   .record =
                       [pipeline = m_pipelines.get(*m_pipeline), push, width, height](Rhi::IRhiCommandList& list)
                   {
                       list.setPipeline(pipeline);
                       list.setPushConstants(push);
                       list.dispatch((width + c_groupSize - 1) / c_groupSize, (height + c_groupSize - 1) / c_groupSize);
                   },
                   .small = true});
    return Picture{.resource = output, .texture = m_output};
}
} // namespace Meow2::Renderer
