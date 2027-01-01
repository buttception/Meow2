/// @file
/// @brief UiPass (UiPass.h): the UI buffers, its sampler and the passes that draw the UI.

#include "Meow2/Graphics/Renderer/UiPass.h"

#include <Meow2/Core/Assert.h>

#include <algorithm>
#include <bit>
#include <cstring>

namespace Meow2::Renderer
{
namespace
{
/// @brief Bytes before the quads in a buffer: one float4 (target width and height, the sampler's heap index).
constexpr std::size_t c_headerBytes = 16;

/// @brief One quad as `shaders/Ui.hlsl` reads it. Plain data.
struct UiQuadGpu
{
    Math::Vec4 box;          ///< x, y, width, height in pixels.
    Math::Vec4 uv;           ///< uv0, uv1.
    Math::Vec4 color;        ///< Linear colour and opacity.
    Math::Vec4 outlineColor; ///< Text: the outline's colour; arc: UiQuad::arc.
    Math::Vec4 clip;         ///< left, top, right, bottom in pixels.
    Math::Vec4 parameters;   ///< x: texture (bits), y: kind (bits), z: distance scale, w: outline width.
    Math::Vec4 style;        ///< Text: x: dilation in pixels (bold), y: slant (italic), z: baseline y in pixels.
};
static_assert(sizeof(UiQuadGpu) == 112, "Ui.hlsl reads 112 bytes per quad");
} // namespace

UiPass::UiPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
    , m_shader(shader)
{
    if (device.hasDevice())
    {
        if (Result<void> made = makeSampler(device.device()); !made)
        {
            MEOW2_LOG_ERROR(log, "UI sampler not made: {}", made.error());
        }
    }
    m_deviceUser = device.addUser(
        "UiPass", [this](Rhi::IRhiDevice& old) { release(old); },
        [this](Rhi::IRhiDevice& next) -> Result<void> { return makeSampler(next); });
}

UiPass::~UiPass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

std::optional<PipelineId> UiPass::pipelineFor(Rhi::RhiFormat format)
{
    const auto found =
        std::ranges::find_if(m_pipelinesByFormat, [format](const auto& entry) { return entry.first == format; });
    if (found != m_pipelinesByFormat.end())
    {
        return found->second;
    }
    // Over the finished image: blended in order, both sides (nothing to cull in 2D), no depth.
    Result<PipelineId> pipeline = m_pipelines.add(GraphicsPipelineRequest{.shader = m_shader,
                                                                          .colorFormat = format,
                                                                          .depthFormat = Rhi::RhiFormat::Unknown,
                                                                          .depthTest = false,
                                                                          .depthWrite = false,
                                                                          .cull = Rhi::CullMode::None,
                                                                          .blend = Rhi::BlendMode::Alpha,
                                                                          .name = "UI"});
    std::optional<PipelineId> made;
    if (pipeline)
    {
        made = *pipeline;
    }
    else
    {
        MEOW2_LOG_ERROR(m_log, "UI pipeline not built: {}", pipeline.error());
    }
    m_pipelinesByFormat.emplace_back(format, made);
    return made;
}

Result<void> UiPass::makeSampler(Rhi::IRhiDevice& device)
{
    Result<Rhi::SamplerHandle> sampler = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                               .addressU = Rhi::SamplerAddress::Clamp,
                                                               .addressV = Rhi::SamplerAddress::Clamp,
                                                               .name = "UI linear"});
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_sampler = *sampler;
    return {};
}

void UiPass::release(Rhi::IRhiDevice& device)
{
    for (std::size_t slot = 0; slot < m_buffers.size(); ++slot)
    {
        for (const Rhi::BufferHandle buffer : m_buffers[slot])
        {
            device.destroy(buffer); // deferred until the GPU is done with it
        }
        m_buffers[slot].clear();
        m_bufferBytes[slot].clear();
        m_used[slot] = 0;
    }
    device.destroy(m_sampler);
    m_sampler = {};
}

void UiPass::beginFrame(std::uint32_t frameSlot)
{
    m_used[frameSlot] = 0;
}

std::span<const GameUi::UiQuad> UiPass::limited(std::span<const GameUi::UiQuad> quads)
{
    if (quads.size() > c_maxQuads)
    {
        if (!m_warnedFull)
        {
            MEOW2_LOG_WARN(m_log, "{} UI quads in one view; only the first {} are drawn", quads.size(), c_maxQuads);
            m_warnedFull = true;
        }
        return quads.first(c_maxQuads);
    }
    return quads;
}

std::optional<std::uint32_t> UiPass::upload(std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                                            std::uint32_t width, std::uint32_t height)
{
    Rhi::IRhiDevice& device = m_device.device();
    // This call's own buffer: an earlier pass of the frame (another view) still reads its own when the GPU runs.
    const std::size_t call = m_used[frameSlot]++;
    MEOW2_ASSERT(call < 64, "UiPass::beginFrame() must be called once a frame");
    std::vector<Rhi::BufferHandle>& buffers = m_buffers[frameSlot];
    std::vector<std::uint64_t>& sizes = m_bufferBytes[frameSlot];
    if (call >= buffers.size())
    {
        buffers.resize(call + 1);
        sizes.resize(call + 1, 0);
    }
    const std::uint64_t needed = c_headerBytes + quads.size() * sizeof(UiQuadGpu);
    Rhi::BufferHandle& buffer = buffers[call];
    if (!buffer.isSet() || sizes[call] < needed)
    {
        // Grown to the next power of two, so a slowly growing UI doesn't remake it every frame.
        const std::uint64_t bytes = std::bit_ceil(std::max<std::uint64_t>(needed, 16U * 1024U));
        device.destroy(buffer); // deferred: this slot's last frame may still read it
        buffer = {};
        sizes[call] = 0;
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "UI"});
        if (!made)
        {
            MEOW2_LOG_WARN(m_log, "UI buffer of {} bytes not made: {}", bytes, made.error());
            return std::nullopt;
        }
        buffer = *made;
        sizes[call] = bytes;
    }
    std::byte* memory = device.mappedMemory(buffer).data();
    const Math::Vec4 header{static_cast<float>(width), static_cast<float>(height),
                            std::bit_cast<float>(device.bindlessIndex(m_sampler)), 0.0F};
    std::memcpy(memory, &header, sizeof(header));
    auto* out = reinterpret_cast<UiQuadGpu*>(memory + c_headerBytes);
    for (const GameUi::UiQuad& quad : quads)
    {
        *out++ = UiQuadGpu{
            .box = {quad.box.x, quad.box.y, quad.box.width, quad.box.height},
            .uv = {quad.uv0.x, quad.uv0.y, quad.uv1.x, quad.uv1.y},
            .color = {quad.color.r, quad.color.g, quad.color.b, quad.color.a},
            .outlineColor = quad.kind == GameUi::UiQuadKind::Arc ? quad.arc
                                                                 : Math::Vec4{quad.outlineColor.r, quad.outlineColor.g,
                                                                              quad.outlineColor.b, quad.outlineColor.a},
            .clip = {quad.clip.x, quad.clip.y, quad.clip.x + quad.clip.width, quad.clip.y + quad.clip.height},
            .parameters = {std::bit_cast<float>(quad.texture),
                           std::bit_cast<float>(static_cast<std::uint32_t>(quad.kind)), quad.distanceScale,
                           quad.outlineWidth},
            .style = {quad.dilate, quad.slant, quad.baseline, 0.0F}};
    }
    return device.bindlessIndex(buffer);
}

void UiPass::addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                     Rhi::IRhiSwapchain& swapchain)
{
    quads = limited(quads);
    const std::optional<PipelineId> pipeline = quads.empty() ? std::nullopt : pipelineFor(swapchain.format());
    if (!pipeline)
    {
        return;
    }
    const std::optional<std::uint32_t> buffer = upload(frameSlot, quads, swapchain.width(), swapchain.height());
    if (!buffer)
    {
        return;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(quads.size() * 6);
    graph.addPass({.name = "UI",
                   .accesses = {},
                   .record =
                       [this, push, vertices, pipeline, &swapchain](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(swapchain, std::nullopt); // over the tone-mapped image, kept
                       list.setPipeline(m_pipelines.get(*pipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true});
}

void UiPass::addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                     GraphResource target, Rhi::TextureHandle targetTexture)
{
    quads = limited(quads);
    if (quads.empty())
    {
        return;
    }
    const Rhi::TextureInfo info = m_device.device().textureInfo(targetTexture);
    const std::optional<PipelineId> pipeline = pipelineFor(info.format);
    if (!pipeline)
    {
        return;
    }
    const std::optional<std::uint32_t> buffer = upload(frameSlot, quads, info.width, info.height);
    if (!buffer)
    {
        return;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(quads.size() * 6);
    graph.addPass({.name = "UI",
                   .accesses = {{target, Rhi::ResourceState::ColorTarget}},
                   .record =
                       [this, push, vertices, pipeline, targetTexture](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = targetTexture});
                       list.setPipeline(m_pipelines.get(*pipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
