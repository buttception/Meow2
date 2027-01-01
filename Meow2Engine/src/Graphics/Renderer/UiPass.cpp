/// @file
/// @brief UiPass (UiPass.h): the UI buffers, its sampler and the passes that draw the UI.

#include "Meow2/Graphics/Renderer/UiPass.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/GameUi/UiEffects.h>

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
    Math::Vec4 bounds;       ///< left, top, right, bottom of where it can show, with an effect.
};
static_assert(sizeof(UiQuadGpu) == 128, "Ui.hlsl reads 128 bytes per quad");
static_assert(sizeof(GameUi::UiQuadEffect) == 48, "UiShapes.hlsli reads 48 bytes per effect");

/// @brief Where a quad with effects can show, in pixels: left, top, right, bottom.
Math::Vec4 boundsOf(const GameUi::UiQuad& quad)
{
    const GameUi::UiBox shown = GameUi::shownArea(quad);
    return {shown.x, shown.y, shown.x + shown.width, shown.y + shown.height};
}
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

std::optional<PipelineId> UiPass::pipelineFor(Rhi::RhiFormat format, std::uint32_t channel)
{
    auto entry = std::ranges::find(m_pipelinesByFormat, format, &FormatPipelines::format);
    if (entry == m_pipelinesByFormat.end())
    {
        entry = m_pipelinesByFormat.insert(entry, FormatPipelines{.format = format});
    }
    std::optional<std::optional<PipelineId>>& tried = entry->byChannel[channel];
    if (tried)
    {
        return *tried;
    }
    // A colour on its own changes only its channel; the opacity goes with green, so it's added up once.
    constexpr std::array<std::uint8_t, 4> c_writes{Rhi::c_writeAll, Rhi::c_writeRed,
                                                   Rhi::c_writeGreen | Rhi::c_writeAlpha, Rhi::c_writeBlue};
    // Over the finished image: blended in order, both sides (nothing to cull in 2D), no depth.
    Result<PipelineId> pipeline = m_pipelines.add(GraphicsPipelineRequest{.shader = m_shader,
                                                                          .colorFormat = format,
                                                                          .depthFormat = Rhi::RhiFormat::Unknown,
                                                                          .depthTest = false,
                                                                          .depthWrite = false,
                                                                          .cull = Rhi::CullMode::None,
                                                                          .blend = Rhi::BlendMode::Alpha,
                                                                          .colorWrite = c_writes[channel],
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
    tried = made;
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

std::vector<UiPass::Draw> UiPass::upload(std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                                         std::uint32_t width, std::uint32_t height, Rhi::RhiFormat format)
{
    if (quads.empty() || width == 0 || height == 0)
    {
        return {};
    }
    // Neighbours with the same effects are drawn together; without any, that's everything at once.
    struct Run
    {
        std::size_t first = 0;
        std::size_t count = 0;
    };
    std::vector<Run> runs;
    for (std::size_t i = 0; i < quads.size(); ++i)
    {
        if (i == 0 || quads[i].effect != quads[i - 1].effect)
        {
            runs.push_back({.first = i, .count = 0});
        }
        ++runs.back().count;
    }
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
    const std::size_t effectsAt = c_headerBytes + quads.size() * sizeof(UiQuadGpu);
    const std::uint64_t needed = effectsAt + runs.size() * sizeof(GameUi::UiQuadEffect);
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
            return {};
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
            .style = {quad.dilate, quad.slant, quad.baseline, 0.0F},
            .bounds = quad.effect.any() ? boundsOf(quad) : Math::Vec4{}};
    }
    std::vector<Draw> draws;
    for (std::size_t i = 0; i < runs.size(); ++i)
    {
        const GameUi::UiQuadEffect& effect = quads[runs[i].first].effect;
        const std::size_t offset = effectsAt + i * sizeof(GameUi::UiQuadEffect);
        std::memcpy(memory + offset, &effect, sizeof(effect));
        // Colours that come apart are drawn one after the other, each over its own channel of what's there.
        const bool apart = effect.colorsApart();
        for (std::uint32_t channel = apart ? 1 : 0; channel <= (apart ? 3U : 0U); ++channel)
        {
            const std::optional<PipelineId> pipeline = pipelineFor(format, channel);
            if (!pipeline)
            {
                return {};
            }
            Draw draw{.pipeline = *pipeline, .vertices = static_cast<std::uint32_t>(runs[i].count * 6)};
            draw.push.frameBuffer = static_cast<std::uint32_t>(c_headerBytes + runs[i].first * sizeof(UiQuadGpu));
            draw.push.instance = effect.any() ? GameUi::packEffect(static_cast<std::uint32_t>(offset), channel) : 0U;
            draw.push.userData = device.bindlessIndex(buffer);
            draws.push_back(draw);
        }
    }
    return draws;
}

void UiPass::record(Rhi::IRhiCommandList& list, std::span<const Draw> draws)
{
    for (const Draw& draw : draws)
    {
        list.setPipeline(m_pipelines.get(draw.pipeline));
        list.setPushConstants(draw.push);
        list.draw(draw.vertices);
    }
}

void UiPass::addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                     Rhi::IRhiSwapchain& swapchain)
{
    std::vector<Draw> draws =
        upload(frameSlot, limited(quads), swapchain.width(), swapchain.height(), swapchain.format());
    if (draws.empty())
    {
        return;
    }
    graph.addPass({.name = "UI",
                   .accesses = {},
                   .record =
                       [this, draws = std::move(draws), &swapchain](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(swapchain, std::nullopt); // over the tone-mapped image, kept
                       record(list, draws);
                       list.endRendering();
                   },
                   .small = true});
}

void UiPass::addPass(RenderGraph& graph, std::uint32_t frameSlot, std::span<const GameUi::UiQuad> quads,
                     GraphResource target, Rhi::TextureHandle targetTexture)
{
    if (quads.empty())
    {
        return;
    }
    const Rhi::TextureInfo info = m_device.device().textureInfo(targetTexture);
    std::vector<Draw> draws = upload(frameSlot, limited(quads), info.width, info.height, info.format);
    if (draws.empty())
    {
        return;
    }
    graph.addPass({.name = "UI",
                   .accesses = {{target, Rhi::ResourceState::ColorTarget}},
                   .record =
                       [this, draws = std::move(draws), targetTexture](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = targetTexture});
                       record(list, draws);
                       list.endRendering();
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
