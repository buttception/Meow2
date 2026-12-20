/// @file
/// @brief SpritePass (SpritePass.h): the sprite buffers, its samplers and the passes that draw and pick sprites.

#include "Meow2/Graphics/Renderer/SpritePass.h"

#include <Meow2/Core/Assert.h>

#include <DirectXMath.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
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
    Math::Vec4 origin;             ///< w: the texture's heap index, as bits.
    Math::Vec4 axisX;              ///< w: the sampler's heap index, as bits.
    Math::Vec4 axisY;              ///< w: the entity, as bits (the pick's record).
    Math::Vec4 uv;                 ///< uv0, uv1.
    Math::Vec4 color;              ///< Linear tint and opacity.
    std::uint32_t lit = 0;         ///< 1: drawn by the 2D lights.
    std::uint32_t normalMap = 0;   ///< Heap index; 0: flat.
    std::uint32_t emissionMap = 0; ///< Heap index; 0: the texture itself.
    float emission = 0.0F;         ///< How brightly it glows.
    std::int32_t sortingLayer = 0; ///< Decides which lights reach it.
    std::array<std::uint32_t, 3> padding{};
};
static_assert(sizeof(SpriteGpu) == 112, "Sprites.hlsl reads 112 bytes per sprite");

/// @brief The lighting buffer's start, as `shaders/Sprites.hlsl` reads it; the lights, the cells and the shadow maps
///        follow. Plain data.
struct LightingHeader
{
    Math::Vec4 ambient;              ///< rgb: the light everywhere.
    Math::Vec2 origin;               ///< LightGrid2D::origin.
    float cellsPerUnit = 0.0F;       ///< 1 / LightGrid2D::cellSize.
    std::uint32_t wide = 0;          ///< Cells across.
    std::uint32_t high = 0;          ///< Cells up.
    std::uint32_t words = 0;         ///< Words per cell.
    std::uint32_t cellsOffset = 0;   ///< Where the cells start, bytes.
    std::uint32_t shadowsOffset = 0; ///< Where the shadow maps start, bytes.
    Math::Vec2 bounceOrigin{};       ///< BounceMap2D::origin.
    Math::Vec2 bounceScale{};        ///< 1 / BounceMap2D::size.
    std::uint32_t bounceMap = 0;     ///< BounceMap2D::heapIndex; 0: none.
    std::array<std::uint32_t, 3> padding{};
};
static_assert(sizeof(LightingHeader) == 80, "Lights2D.hlsli reads 80 bytes");
} // namespace

SpritePass::SpritePass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
                       Rhi::RhiFormat depthFormat, Log::Logger& log, Rhi::RhiFormat pickFormat)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
    , m_shader(shader)
    , m_colorFormat(colorFormat)
    , m_depthFormat(depthFormat)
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
    if (pickFormat != Rhi::RhiFormat::Unknown)
    {
        // The pick: no depth and no blending; its pixels only append records (Sprites.hlsl psPick).
        Result<PipelineId> pick = pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                                                        .pixelEntry = "psPick",
                                                                        .colorFormat = pickFormat,
                                                                        .depthFormat = Rhi::RhiFormat::Unknown,
                                                                        .depthTest = false,
                                                                        .depthWrite = false,
                                                                        .cull = Rhi::CullMode::None,
                                                                        .name = "Sprites pick"});
        if (pick)
        {
            m_pickPipeline = *pick;
        }
        else
        {
            MEOW2_LOG_ERROR(log, "Sprite pick pipeline not built: {}", pick.error());
        }
        // The selection mask: the same, writing 1 where a selected sprite shows (Sprites.hlsl psMask).
        Result<PipelineId> mask = pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                                                        .pixelEntry = "psMask",
                                                                        .colorFormat = pickFormat,
                                                                        .depthFormat = Rhi::RhiFormat::Unknown,
                                                                        .depthTest = false,
                                                                        .depthWrite = false,
                                                                        .cull = Rhi::CullMode::None,
                                                                        .name = "Sprites selection mask"});
        if (mask)
        {
            m_maskPipeline = *mask;
        }
        else
        {
            MEOW2_LOG_ERROR(log, "Sprite selection mask pipeline not built: {}", mask.error());
        }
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
    device.destroy(m_linear);
    device.destroy(m_nearest);
    m_linear = {};
    m_nearest = {};
}

void SpritePass::beginFrame(std::uint32_t frameSlot)
{
    m_used[frameSlot] = 0;
}

std::optional<Rhi::BufferHandle> SpritePass::uploadBuffer(std::uint32_t frameSlot, std::uint64_t needed)
{
    Rhi::IRhiDevice& device = m_device.device();
    // This call's own buffer: an earlier pass of the frame (another view) still reads its own when the GPU runs.
    const std::size_t call = m_used[frameSlot]++;
    // A handful of views a frame at most, with two buffers each; more means beginFrame() isn't being called, and the
    // list would grow forever.
    MEOW2_ASSERT(call < 64, "SpritePass::beginFrame() must be called once a frame");
    std::vector<Rhi::BufferHandle>& buffers = m_buffers[frameSlot];
    std::vector<std::uint64_t>& sizes = m_bufferBytes[frameSlot];
    if (call >= buffers.size())
    {
        buffers.resize(call + 1);
        sizes.resize(call + 1, 0);
    }
    Rhi::BufferHandle& buffer = buffers[call];
    if (!buffer.isSet() || sizes[call] < needed)
    {
        // Grown to the next power of two, so a slowly growing scene doesn't remake it every frame.
        const std::uint64_t bytes = std::bit_ceil(std::max<std::uint64_t>(needed, 64U * 1024U));
        device.destroy(buffer); // deferred: this slot's last frame may still read it
        buffer = {};
        sizes[call] = 0;
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "Sprites"});
        if (!made)
        {
            MEOW2_LOG_WARN(m_log, "Sprite buffer of {} bytes not made: {}", bytes, made.error());
            return std::nullopt;
        }
        buffer = *made;
        sizes[call] = bytes;
    }
    return buffer;
}

std::optional<std::uint32_t> SpritePass::upload(std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                                                std::span<const SpriteQuad> sprites, const Math::Vec4& parameters)
{
    Rhi::IRhiDevice& device = m_device.device();
    const std::optional<Rhi::BufferHandle> buffer =
        uploadBuffer(frameSlot, c_headerBytes + sprites.size() * sizeof(SpriteGpu));
    if (!buffer)
    {
        return std::nullopt;
    }
    // This slot's last frame is done (the device's beginFrame() waited for it), so its buffers can be rewritten.
    std::byte* memory = device.mappedMemory(*buffer).data();
    std::memcpy(memory, &viewProjection, sizeof(Math::Mat4));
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
            .axisY = {sprite.axisY.x, sprite.axisY.y, sprite.axisY.z, std::bit_cast<float>(sprite.entity)},
            .uv = {sprite.uv0.x, sprite.uv0.y, sprite.uv1.x, sprite.uv1.y},
            .color = {sprite.color.r, sprite.color.g, sprite.color.b, sprite.color.a},
            .lit = sprite.surface.lit ? 1U : 0U,
            .normalMap = sprite.surface.normalMap,
            .emissionMap = sprite.surface.emissionMap,
            .emission = sprite.surface.emission,
            .sortingLayer = sprite.sortingLayer};
    }
    return device.bindlessIndex(*buffer);
}

std::optional<std::uint32_t> SpritePass::uploadViewLighting(std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                                                            std::span<const SpriteQuad> sprites,
                                                            const SpriteLighting& lighting)
{
    // The grid covers what's lit and on screen, so its cells are as small as they can be.
    constexpr float c_far = std::numeric_limits<float>::max();
    Math::Vec2 low{c_far, c_far};
    Math::Vec2 high{-c_far, -c_far};
    for (const SpriteQuad& sprite : sprites)
    {
        if (sprite.surface.lit)
        {
            const Math::MinMax box = spriteQuadBounds(sprite);
            low = {std::min(low.x, box.min.x), std::min(low.y, box.min.y)};
            high = {std::max(high.x, box.max.x), std::max(high.y, box.max.y)};
        }
    }
    if (const std::optional<Math::MinMax> view = orthographicView(viewProjection))
    {
        low = {std::max(low.x, view->min.x), std::max(low.y, view->min.y)};
        high = {std::min(high.x, view->max.x), std::min(high.y, view->max.y)};
    }
    if (!(low.x <= high.x) || !(low.y <= high.y) || !std::isfinite(high.x - low.x) || !std::isfinite(high.y - low.y))
    {
        return std::nullopt; // nothing lit in view
    }
    return uploadLighting(frameSlot, low, high, lighting);
}

std::optional<std::uint32_t> SpritePass::uploadLighting(std::uint32_t frameSlot, Math::Vec2 min, Math::Vec2 max,
                                                        const SpriteLighting& lighting, const BounceMap2D& bounced)
{
    buildLightGrid2D(lighting, min, max, m_lightGrid);
    if (m_lightGrid.dropped > 0 && !m_warnedLights)
    {
        m_warnedLights = true; // once: it would be every frame
        MEOW2_LOG_WARN(m_log, "{} 2D lights in view are left out: at most {} are drawn", m_lightGrid.dropped,
                       c_maxLights2D);
    }
    const std::uint64_t lights = m_lightGrid.lights.size() * sizeof(Light2DGpu);
    const std::uint64_t cells = m_lightGrid.cells.size() * sizeof(std::uint32_t);
    const std::uint64_t shadows = m_lightGrid.shadowMaps.size() * sizeof(float);
    const std::optional<Rhi::BufferHandle> buffer =
        uploadBuffer(frameSlot, sizeof(LightingHeader) + lights + cells + shadows);
    if (!buffer)
    {
        return std::nullopt;
    }
    const LightingHeader header{.ambient = {lighting.ambient.r, lighting.ambient.g, lighting.ambient.b, 0.0F},
                                .origin = m_lightGrid.origin,
                                .cellsPerUnit = 1.0F / m_lightGrid.cellSize,
                                .wide = m_lightGrid.wide,
                                .high = m_lightGrid.high,
                                .words = m_lightGrid.words,
                                .cellsOffset = static_cast<std::uint32_t>(sizeof(LightingHeader) + lights),
                                .shadowsOffset = static_cast<std::uint32_t>(sizeof(LightingHeader) + lights + cells),
                                .bounceOrigin = bounced.origin,
                                .bounceScale = {1.0F / bounced.size.x, 1.0F / bounced.size.y},
                                .bounceMap = bounced.heapIndex};
    std::byte* memory = m_device.device().mappedMemory(*buffer).data();
    std::memcpy(memory, &header, sizeof(header));
    const auto copy = [memory](std::uint64_t offset, const void* data, std::uint64_t bytes)
    {
        if (bytes > 0) // an empty vector's data() may be null, which memcpy doesn't allow
        {
            std::memcpy(memory + offset, data, bytes);
        }
    };
    copy(sizeof(LightingHeader), m_lightGrid.lights.data(), lights);
    copy(header.cellsOffset, m_lightGrid.cells.data(), cells);
    copy(header.shadowsOffset, m_lightGrid.shadowMaps.data(), shadows);
    return m_device.device().bindlessIndex(*buffer);
}

void SpritePass::addPass(RenderGraph& graph, const SpritePassInputs& inputs, float brightness)
{
    if (m_pipeline)
    {
        addDraw(graph, inputs, *m_pipeline, Math::Vec4{brightness, 0.0F, 0.0F, 0.0F}, "Sprites", false);
    }
}

bool SpritePass::addSurfacePass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                                std::span<const SpriteQuad> sprites, const SpriteSurfaceTargets& targets)
{
    if (!m_surfacePipeline && !m_surfaceFailed)
    {
        Result<PipelineId> made = m_pipelines.add(GraphicsPipelineRequest{.shader = m_shader,
                                                                          .pixelEntry = "psSurface",
                                                                          .colorFormat = c_surfaceFormat,
                                                                          .extraColorFormats = {c_surfaceFormat},
                                                                          .depthFormat = Rhi::RhiFormat::Unknown,
                                                                          .depthTest = false,
                                                                          .depthWrite = false,
                                                                          .cull = Rhi::CullMode::None,
                                                                          .blend = Rhi::BlendMode::Alpha,
                                                                          .name = "Sprites surface"});
        if (made)
        {
            m_surfacePipeline = *made;
        }
        else
        {
            m_surfaceFailed = true;
            MEOW2_LOG_ERROR(m_log, "Sprite surface pipeline not built: {}", made.error());
        }
    }
    if (!m_surfacePipeline)
    {
        return false;
    }
    sprites = sprites.first(std::min<std::size_t>(sprites.size(), c_maxSprites));
    const std::optional<std::uint32_t> buffer =
        upload(frameSlot, viewProjection, sprites, Math::Vec4{1.0F, 0.0F, 0.0F, 0.0F});
    if (!buffer)
    {
        return false;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(sprites.size() * 6);
    graph.addPass({.name = "Bounced light surfaces",
                   .accesses = {{targets.reflected, Rhi::ResourceState::ColorTarget},
                                {targets.emitted, Rhi::ResourceState::ColorTarget}},
                   .record =
                       [this, push, vertices, targets](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = targets.reflectedTexture,
                                                              .extraColors = {targets.emittedTexture},
                                                              .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 0.0F}});
                       if (vertices > 0)
                       {
                           list.setPipeline(m_pipelines.get(*m_surfacePipeline));
                           list.setPushConstants(push);
                           list.draw(vertices);
                       }
                       list.endRendering();
                   },
                   .small = true});
    return true;
}

std::optional<PipelineId> SpritePass::debugPipeline(std::optional<PipelineId>& id, const char* entry,
                                                    Rhi::BlendMode blend, Rhi::FillMode fill, bool tested,
                                                    const char* name)
{
    if (!id && !m_debugFailed)
    {
        Result<PipelineId> made = m_pipelines.add(GraphicsPipelineRequest{.shader = m_shader,
                                                                          .pixelEntry = entry,
                                                                          .colorFormat = m_colorFormat,
                                                                          .depthFormat = m_depthFormat,
                                                                          .depthTest = tested && m_depthTested,
                                                                          .depthWrite = false,
                                                                          .cull = Rhi::CullMode::None,
                                                                          .blend = blend,
                                                                          .fill = fill,
                                                                          .name = name});
        if (made)
        {
            id = *made;
        }
        else
        {
            m_debugFailed = true;
            MEOW2_LOG_ERROR(m_log, "{} pipeline not built: {}", name, made.error());
        }
    }
    return id;
}

void SpritePass::addDebugPass(RenderGraph& graph, const SpritePassInputs& inputs, std::uint32_t view)
{
    // Overdraw adds up and ignores depth, as the meshes' does: it counts what's covered too.
    const std::optional<PipelineId> pipeline =
        view == MEOW2_DEBUG_VIEW_OVERDRAW ? debugPipeline(m_overdrawPipeline, "psDebug", Rhi::BlendMode::Additive,
                                                          Rhi::FillMode::Solid, false, "Sprites overdraw")
                                          : debugPipeline(m_viewPipeline, "psDebug", Rhi::BlendMode::Alpha,
                                                          Rhi::FillMode::Solid, true, "Sprites debug view");
    if (pipeline)
    {
        addDraw(graph, inputs, *pipeline, Math::Vec4{1.0F, std::bit_cast<float>(view), 0.0F, 0.0F},
                "Sprites debug view", true);
    }
}

void SpritePass::addWirePass(RenderGraph& graph, const SpritePassInputs& inputs)
{
    const std::optional<PipelineId> pipeline = debugPipeline(m_wirePipeline, "psWire", Rhi::BlendMode::None,
                                                             Rhi::FillMode::Wireframe, true, "Sprites wireframe");
    if (pipeline)
    {
        SpritePassInputs unlit = inputs;
        unlit.lighting = nullptr; // edges only: no light to work out
        unlit.bounced.reset();
        addDraw(graph, unlit, *pipeline, Math::Vec4{1.0F, 0.0F, 0.0F, 0.0F}, "Sprites wireframe", true);
    }
}

void SpritePass::addDraw(RenderGraph& graph, SpritePassInputs inputs, PipelineId pipeline, Math::Vec4 parameters,
                         const char* name, bool debug)
{
    if (inputs.sprites.empty() || (m_depthTested && !inputs.depth))
    {
        return;
    }
    if (inputs.sprites.size() > c_maxSprites)
    {
        if (!m_warnedFull)
        {
            MEOW2_LOG_WARN(m_log, "{} sprites in one view; only the first {} are drawn", inputs.sprites.size(),
                           c_maxSprites);
            m_warnedFull = true;
        }
        inputs.sprites = inputs.sprites.first(c_maxSprites);
    }
    std::uint32_t lights = 0; // 0: every sprite as it is
    if (inputs.bounced)
    {
        lights = inputs.bounced->lighting; // made for an area around the view
    }
    else if (inputs.lighting != nullptr &&
             std::ranges::any_of(inputs.sprites, [](const SpriteQuad& sprite) { return sprite.surface.lit; }))
    {
        lights =
            uploadViewLighting(inputs.frameSlot, inputs.viewProjection, inputs.sprites, *inputs.lighting).value_or(0);
    }
    parameters.w = std::bit_cast<float>(lights);
    const std::optional<std::uint32_t> buffer =
        upload(inputs.frameSlot, inputs.viewProjection, inputs.sprites, parameters);
    if (!buffer)
    {
        return;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(inputs.sprites.size() * 6);
    std::vector<GraphAccess> accesses{{inputs.color, Rhi::ResourceState::ColorTarget}};
    if (m_depthTested)
    {
        accesses.push_back({*inputs.depth, Rhi::ResourceState::DepthTarget});
    }
    if (inputs.bounced)
    {
        accesses.push_back({inputs.bounced->map, Rhi::ResourceState::ShaderRead});
    }
    const Rhi::RenderTargets targets{.color = inputs.colorTexture,
                                     .depth = m_depthTested ? inputs.depthTexture : Rhi::TextureHandle{}};
    graph.addPass({.name = name,
                   .accesses = std::move(accesses),
                   .record =
                       [this, pipeline, push, vertices, targets](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(targets);
                       list.setPipeline(m_pipelines.get(pipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true,
                   .debug = debug});
}

void SpritePass::addPickPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                             std::span<const SpriteQuad> sprites, GraphResource target,
                             Rhi::TextureHandle targetTexture, std::uint32_t pickBuffer, std::uint32_t pickPixel,
                             std::span<const GraphAccess> writes)
{
    if (sprites.empty() || !m_pickPipeline)
    {
        return;
    }
    sprites = sprites.first(std::min<std::size_t>(sprites.size(), c_maxSprites));
    const std::optional<std::uint32_t> buffer =
        upload(frameSlot, viewProjection, sprites,
               Math::Vec4{1.0F, std::bit_cast<float>(pickBuffer), std::bit_cast<float>(pickPixel), 0.0F});
    if (!buffer)
    {
        return;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(sprites.size() * 6);
    std::vector<GraphAccess> accesses{{target, Rhi::ResourceState::ColorTarget}};
    accesses.insert(accesses.end(), writes.begin(), writes.end());
    graph.addPass({.name = "Sprites pick",
                   .accesses = std::move(accesses),
                   .record =
                       [this, push, vertices, targetTexture](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = targetTexture});
                       list.setPipeline(m_pipelines.get(*m_pickPipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true,
                   .debug = true});
}

void SpritePass::addMaskPass(RenderGraph& graph, std::uint32_t frameSlot, const Math::Mat4& viewProjection,
                             std::span<const SpriteQuad> sprites, GraphResource target,
                             Rhi::TextureHandle targetTexture)
{
    if (sprites.empty() || !m_maskPipeline)
    {
        return;
    }
    sprites = sprites.first(std::min<std::size_t>(sprites.size(), c_maxSprites));
    const std::optional<std::uint32_t> buffer =
        upload(frameSlot, viewProjection, sprites, Math::Vec4{1.0F, 0.0F, 0.0F, 0.0F});
    if (!buffer)
    {
        return;
    }
    Shader::PushConstants push{};
    push.userData = *buffer;
    const auto vertices = static_cast<std::uint32_t>(sprites.size() * 6);
    graph.addPass({.name = "Sprites selection mask",
                   .accesses = {{target, Rhi::ResourceState::ColorTarget}},
                   .record =
                       [this, push, vertices, targetTexture](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(Rhi::RenderTargets{.color = targetTexture});
                       list.setPipeline(m_pipelines.get(*m_maskPipeline));
                       list.setPushConstants(push);
                       list.draw(vertices);
                       list.endRendering();
                   },
                   .small = true,
                   .debug = true});
}
} // namespace Meow2::Renderer
