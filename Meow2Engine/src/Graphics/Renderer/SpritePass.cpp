/// @file
/// @brief SpritePass (SpritePass.h): the sprite buffer, its samplers and the pass that draws it.

#include "Meow2/Graphics/Renderer/SpritePass.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

namespace Meow2::Renderer
{
namespace
{
/// @brief Bytes before the sprites in a buffer: the view-projection matrix and a float4 of parameters.
constexpr std::size_t c_headerBytes = 80;

/// @brief One sprite as `shaders/Sprites.hlsl` reads it. Plain data.
struct SpriteGpu
{
    Math::Vec4 origin; ///< w: the texture's heap index, as bits.
    Math::Vec4 axisX;  ///< w: the sampler's heap index, as bits.
    Math::Vec4 axisY;  ///< w unused.
    Math::Vec4 uv;     ///< uv0, uv1.
    Math::Vec4 color;  ///< Linear tint and opacity.
};
static_assert(sizeof(SpriteGpu) == 80, "Sprites.hlsl reads 80 bytes per sprite");
} // namespace

SpritePass::SpritePass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
                       Rhi::RhiFormat depthFormat, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
    , m_depthTested(depthFormat != Rhi::RhiFormat::Unknown)
{
    // Transparent: blended over what's there, both sides drawn (a flip is a mirrored quad), depth read but not
    // written, so sprites don't hide each other by depth: their order does.
    Result<PipelineId> pipeline = pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                                                        .colorFormat = colorFormat,
                                                                        .depthFormat = depthFormat,
                                                                        .depthTest = m_depthTested,
                                                                        .depthWrite = false,
                                                                        .cull = Rhi::CullMode::None,
                                                                        .blend = Rhi::BlendMode::Alpha,
                                                                        .name = "Sprites"});
    if (pipeline)
    {
        m_pipeline = *pipeline;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "Sprite pipeline not built: {}", pipeline.error());
    }
    if (device.hasDevice())
    {
        if (Result<void> made = makeSamplers(device.device()); !made)
        {
            MEOW2_LOG_ERROR(log, "Sprite samplers not made: {}", made.error());
        }
    }
    // Buffers are made on demand; the samplers are made again on a new device.
    m_deviceUser = device.addUser(
        "SpritePass", [this](Rhi::IRhiDevice& old) { release(old); },
        [this](Rhi::IRhiDevice& next) -> Result<void> { return makeSamplers(next); });
}

SpritePass::~SpritePass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

Result<void> SpritePass::makeSamplers(Rhi::IRhiDevice& device)
{
    Result<Rhi::SamplerHandle> linear = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                              .addressU = Rhi::SamplerAddress::Clamp,
                                                              .addressV = Rhi::SamplerAddress::Clamp,
                                                              .name = "Sprites linear"});
    if (!linear)
    {
        return Unexpected<Error>{linear.error()};
    }
    Result<Rhi::SamplerHandle> nearest = device.createSampler({.filter = Rhi::SamplerFilter::Nearest,
                                                               .addressU = Rhi::SamplerAddress::Clamp,
                                                               .addressV = Rhi::SamplerAddress::Clamp,
                                                               .name = "Sprites nearest"});
    if (!nearest)
    {
        device.destroy(*linear);
        return Unexpected<Error>{nearest.error()};
    }
    m_linear = *linear;
    m_nearest = *nearest;
    return {};
}

void SpritePass::release(Rhi::IRhiDevice& device)
{
    for (std::size_t i = 0; i < m_buffers.size(); ++i)
    {
        device.destroy(m_buffers[i]); // deferred until the GPU is done with it
        m_buffers[i] = {};
        m_bufferBytes[i] = 0;
    }
    device.destroy(m_linear);
    device.destroy(m_nearest);
    m_linear = {};
    m_nearest = {};
}

void SpritePass::addPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                         std::span<const SpriteQuad> sprites, float brightness, GraphResource color,
                         Rhi::TextureHandle colorTexture, std::optional<GraphResource> depth,
                         Rhi::TextureHandle depthTexture)
{
    if (sprites.empty() || !m_pipeline || (m_depthTested && !depth))
    {
        return;
    }
    if (sprites.size() > c_maxSprites)
    {
        if (!m_warnedFull)
        {
            MEOW2_LOG_WARN(m_log, "{} sprites in one view; only the first {} are drawn", sprites.size(), c_maxSprites);
            m_warnedFull = true;
        }
        sprites = sprites.first(c_maxSprites);
    }
    Rhi::IRhiDevice& device = m_device.device();
    const std::uint64_t needed = c_headerBytes + sprites.size() * sizeof(SpriteGpu);
    Rhi::BufferHandle& buffer = m_buffers[frameSlot];
    if (!buffer.isSet() || m_bufferBytes[frameSlot] < needed)
    {
        // Grown to the next power of two, so a slowly growing scene doesn't remake it every frame.
        const std::uint64_t bytes = std::bit_ceil(std::max<std::uint64_t>(needed, 64U * 1024U));
        device.destroy(buffer); // deferred: this slot's last frame may still read it
        buffer = {};
        m_bufferBytes[frameSlot] = 0;
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "Sprites"});
        if (!made)
        {
            MEOW2_LOG_WARN(m_log, "Sprite buffer of {} bytes not made: {}", bytes, made.error());
            return;
        }
        buffer = *made;
        m_bufferBytes[frameSlot] = bytes;
    }
    // This slot's last frame is done (beginFrame() waited for it), so its buffer can be rewritten.
    std::byte* memory = device.mappedMemory(buffer).data();
    std::memcpy(memory, &viewProjection, sizeof(Math::Mat4));
    const Math::Vec4 parameters{brightness, 0.0F, 0.0F, 0.0F};
    std::memcpy(memory + sizeof(Math::Mat4), &parameters, sizeof(parameters));
    const float linear = std::bit_cast<float>(device.bindlessIndex(m_linear));
    const float nearest = std::bit_cast<float>(device.bindlessIndex(m_nearest));
    auto* out = reinterpret_cast<SpriteGpu*>(memory + c_headerBytes);
    for (const SpriteQuad& sprite : sprites)
    {
        *out++ = SpriteGpu{
            .origin = {sprite.origin.x, sprite.origin.y, sprite.origin.z, std::bit_cast<float>(sprite.texture)},
            .axisX = {sprite.axisX.x, sprite.axisX.y, sprite.axisX.z,
                      sprite.filter == SpriteFilter::Nearest ? nearest : linear},
            .axisY = {sprite.axisY.x, sprite.axisY.y, sprite.axisY.z, 0.0F},
            .uv = {sprite.uv0.x, sprite.uv0.y, sprite.uv1.x, sprite.uv1.y},
            .color = {sprite.color.r, sprite.color.g, sprite.color.b, sprite.color.a}};
    }
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(buffer);
    const auto vertices = static_cast<std::uint32_t>(sprites.size() * 6);
    std::vector<GraphAccess> accesses{{color, Rhi::ResourceState::ColorTarget}};
    if (m_depthTested)
    {
        accesses.push_back({*depth, Rhi::ResourceState::DepthTarget});
    }
    const bool depthTested = m_depthTested;
    graph.addPass({.name = "Sprites",
                   .accesses = std::move(accesses),
                   .record =
                       [this, push, vertices, colorTexture, depthTexture, depthTested](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{
                           .color = colorTexture, .depth = depthTested ? depthTexture : Rhi::TextureHandle{}});
                       list.setPipeline(m_pipelines.get(*m_pipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
