/// @file
/// @brief GpuScene's multi-sampling: the targets with several samples per pixel and the passes that average them
///        (shaders/Resolve.hlsl).

#include "Meow2/Graphics/Renderer/GpuScene.h"

#include <algorithm>
#include <bit>

namespace Meow2::Renderer
{
Result<void> GpuScene::createResolvePipelines()
{
    if (!m_desc.resolveShader.isValid())
    {
        return {};
    }
    Result<PipelineId> color = m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.resolveShader,
                                                                       .vertexEntry = "vsFullscreen",
                                                                       .pixelEntry = "psResolveColor",
                                                                       .colorFormat = m_desc.colorFormat,
                                                                       .depthFormat = Rhi::RhiFormat::Unknown,
                                                                       .depthWrite = false,
                                                                       .name = "Resolve colour"});
    if (!color)
    {
        return Unexpected<Error>{color.error()};
    }
    Result<PipelineId> depth = m_pipelines.add(GraphicsPipelineRequest{.shader = m_desc.resolveShader,
                                                                       .vertexEntry = "vsFullscreen",
                                                                       .pixelEntry = "psResolveDepth",
                                                                       .colorFormat = Rhi::RhiFormat::Unknown,
                                                                       .depthFormat = Rhi::RhiFormat::D32Float,
                                                                       .name = "Resolve depth"});
    if (!depth)
    {
        return Unexpected<Error>{depth.error()};
    }
    m_resolvePipelines = ResolvePipelines{.color = *color, .depth = *depth};
    return {};
}

void GpuScene::setSamples(std::uint32_t samples, ViewId viewId)
{
    std::uint32_t& wanted = view(viewId).multisampled.wanted;
    const std::uint32_t count = std::bit_floor(std::clamp(samples, 1U, 8U));
    if (wanted != count)
    {
        wanted = count;
        m_samplesError.clear(); // another count may fit
    }
}

std::uint32_t GpuScene::drawnSamples(ViewId viewId) const
{
    return view(viewId).multisampled.frame;
}

void GpuScene::destroySamples(Rhi::IRhiDevice& device, Multisampled& samples)
{
    device.destroy(samples.color); // deferred until the GPU is done with them
    device.destroy(samples.depth);
    const std::uint32_t wanted = samples.wanted;
    samples = {};
    samples.wanted = wanted;
}

void GpuScene::beginSamples(Rhi::IRhiDevice& device, View& view, Rhi::TextureHandle color, bool possible)
{
    Multisampled& samples = view.multisampled;
    samples.frame = 1;
    const std::uint32_t count = std::min(samples.wanted, device.adapter().maxSamples);
    if (count <= 1 || !m_samplesError.empty() || !m_resolvePipelines)
    {
        if (samples.color.isSet())
        {
            destroySamples(device, samples); // hundreds of megabytes at 4K
        }
        return;
    }
    if (!possible || m_override)
    {
        return; // the targets are kept: a debug view is often only looked at for a moment
    }
    const Rhi::TextureInfo target = device.textureInfo(color);
    if (!samples.color.isSet() || samples.samples != count || samples.width != target.width ||
        samples.height != target.height)
    {
        destroySamples(device, samples);
        if (Result<void> built = m_pipelines.enableSamples(count); !built)
        {
            m_samplesError = built.error().message;
            return;
        }
        const auto make = [&](Rhi::RhiFormat format, const char* name)
        {
            return device.createTexture({.width = target.width,
                                         .height = target.height,
                                         .format = format,
                                         .samples = count,
                                         .renderTarget = true,
                                         .tag = Memory::MemTag::Renderer,
                                         .name = name});
        };
        Result<Rhi::TextureHandle> madeColor = make(m_desc.colorFormat, "Scene colour (samples)");
        Result<Rhi::TextureHandle> madeDepth = make(Rhi::RhiFormat::D32Float, "Depth (samples)");
        samples.color = madeColor ? *madeColor : Rhi::TextureHandle{};
        samples.depth = madeDepth ? *madeDepth : Rhi::TextureHandle{};
        if (!madeColor || !madeDepth)
        {
            m_samplesError = (madeColor ? madeDepth.error() : madeColor.error()).message;
            destroySamples(device, samples);
            return;
        }
        samples.samples = count;
        samples.width = target.width;
        samples.height = target.height;
    }
    samples.frame = count;
}

void GpuScene::addColorResolvePass(View& view, RenderGraph& graph, Rhi::TextureHandle color,
                                   GraphResource colorResource)
{
    using Rhi::ResourceState;
    const Shader::PushConstants push{.frameBuffer = 0,
                                     .instanceBuffer = 0,
                                     .instance = 0,
                                     .userData = m_device.device().bindlessIndex(view.multisampled.color)};
    graph.addPass({.name = "Resolve colour",
                   .accesses = {{view.multisampled.colorResource, ResourceState::ShaderRead},
                                {colorResource, ResourceState::ColorTarget}},
                   .record =
                       [this, push, color](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = color});
                       list.setPipeline(m_pipelines.get(m_resolvePipelines->color));
                       list.setPushConstants(push);
                       list.draw(3);
                       list.endRendering();
                   },
                   .small = true});
}

void GpuScene::addDepthResolvePass(View& view, RenderGraph& graph, Rhi::TextureHandle depth)
{
    using Rhi::ResourceState;
    const Shader::PushConstants push{.frameBuffer = 0,
                                     .instanceBuffer = 0,
                                     .instance = 0,
                                     .userData = m_device.device().bindlessIndex(view.multisampled.depth)};
    graph.addPass({.name = "Resolve depth",
                   .accesses = {{view.multisampled.depthResource, ResourceState::ShaderRead},
                                {view.depthResource, ResourceState::DepthTarget}},
                   .record =
                       [this, push, depth](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.depth = depth, .clearDepth = 0.0F});
                       list.setPipeline(m_pipelines.get(m_resolvePipelines->depth));
                       list.setPushConstants(push);
                       list.draw(3);
                       list.endRendering();
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
