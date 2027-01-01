/// @file
/// @brief WorldUiPass (WorldUiPass.h): cutting the panels' quads for their bend, and the pass that draws them.

#include "Meow2/Graphics/Renderer/WorldUiPass.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/GameUi/UiEffects.h>
#include <Meow2/Math/Camera.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace Meow2::Renderer
{
namespace
{
/// @brief The most a facet of a bent panel turns. At 4 degrees its edge is 0.06 % of the radius off the true curve.
constexpr float c_facet = Math::toRadians(4.0F);

/// @brief One panel as `shaders/WorldUi.hlsl` reads it. Plain data.
struct PanelGpu
{
    Math::Mat4 toClip;          ///< The panel's own metres to clip space.
    Math::Vec4 page;            ///< Width and height in metres, page units per metre, bend in radians.
    Math::Vec4 depthToView;     ///< (y − d·w) / (d·z − x) is the distance ahead for a depth d.
    Math::Vec2 depthScale;      ///< The depth texture's size / the picture's.
    float unitsPerPixel;        ///< Page units in a screen pixel, for each unit of the clip position's w.
    float brightness;           ///< Multiplies its colours.
    std::uint32_t depth;        ///< The depth's heap index; 0: nothing hides it.
    std::uint32_t samplerIndex; ///< The sampler's.
    Math::Vec2 padding;         ///< To a multiple of 16 bytes.
};
static_assert(sizeof(PanelGpu) == 128, "WorldUi.hlsl reads 128 bytes per panel");

/// @brief One rectangle, or a facet's part of one. Plain data.
struct QuadGpu
{
    Math::Vec4 box;          ///< x, y, width, height of the whole rectangle, page units.
    Math::Vec4 uv;           ///< uv0, uv1.
    Math::Vec4 color;        ///< Linear colour and opacity.
    Math::Vec4 outlineColor; ///< Text: the outline's colour; arc: UiQuad::arc.
    Math::Vec4 clip;         ///< left, top, right, bottom.
    std::uint32_t image;     ///< Its texture's heap index.
    std::uint32_t kind;      ///< UiQuadKind.
    float distanceScale;     ///< Text: page units per unit of the sampled distance.
    float outlineWidth;      ///< Text.
    float dilate;            ///< Text: bold.
    float slant;             ///< Text: italic.
    float baseline;          ///< Text.
    float padding;           ///< Unused.
    Math::Vec2 part;         ///< The part's left and right edge in the picture.
    Math::Vec2 rows;         ///< Its top and bottom.
};
static_assert(sizeof(QuadGpu) == 128, "WorldUi.hlsl reads 128 bytes per quad");

/// @brief A quad as the shader reads it, whole.
QuadGpu toGpu(const GameUi::UiQuad& quad)
{
    const bool arc = quad.kind == GameUi::UiQuadKind::Arc;
    return {.box = {quad.box.x, quad.box.y, quad.box.width, quad.box.height},
            .uv = {quad.uv0.x, quad.uv0.y, quad.uv1.x, quad.uv1.y},
            .color = {quad.color.r, quad.color.g, quad.color.b, quad.color.a},
            .outlineColor =
                arc ? quad.arc
                    : Math::Vec4{quad.outlineColor.r, quad.outlineColor.g, quad.outlineColor.b, quad.outlineColor.a},
            .clip = {quad.clip.x, quad.clip.y, quad.clip.x + quad.clip.width, quad.clip.y + quad.clip.height},
            .image = quad.texture,
            .kind = static_cast<std::uint32_t>(quad.kind),
            .distanceScale = quad.distanceScale,
            .outlineWidth = quad.outlineWidth,
            .dilate = quad.dilate,
            .slant = quad.slant,
            .baseline = quad.baseline,
            .padding = 0.0F,
            .part = {quad.box.x, quad.box.x + quad.box.width},
            .rows = {quad.box.y, quad.box.y + quad.box.height}};
}

/// @brief Adds a quad, cut where the panel's facets meet.
void addCut(const GameUi::UiQuad& quad, float pageWidth, std::size_t facets, std::vector<QuadGpu>& out)
{
    QuadGpu whole = toGpu(quad);
    // Only what's on the page: an image may be wider than its panel, and its clip hides the rest anyway.
    float left = std::max(quad.box.x, quad.clip.x - 2.0F);
    float right = std::min(quad.box.x + quad.box.width, quad.clip.x + quad.clip.width + 2.0F);
    if (quad.effect.any())
    {
        const GameUi::UiBox shown = GameUi::shownArea(quad);
        left = shown.x;
        right = shown.x + shown.width;
        whole.part = {left, right};
        whole.rows = {shown.y, shown.y + shown.height};
    }
    if (facets <= 1)
    {
        out.push_back(whole);
        return;
    }
    const float facet = pageWidth / static_cast<float>(facets);
    float from = left;
    while (from < right)
    {
        // The next line to the right, not counting one it starts on.
        const float line = (std::floor(from / facet + 1e-3F) + 1.0F) * facet;
        whole.part = {from, std::min(line, right)};
        out.push_back(whole);
        from = std::max(line, from + facet * 1e-2F);
    }
}
} // namespace

WorldUiPass::WorldUiPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
    , m_shader(shader)
{
    if (device.hasDevice())
    {
        if (Result<void> made = makeSampler(device.device()); !made)
        {
            MEOW2_LOG_ERROR(log, "World UI sampler not made: {}", made.error());
        }
    }
    m_deviceUser = device.addUser(
        "WorldUiPass", [this](Rhi::IRhiDevice& old) { release(old); },
        [this](Rhi::IRhiDevice& next) -> Result<void> { return makeSampler(next); });
}

WorldUiPass::~WorldUiPass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

std::optional<PipelineId> WorldUiPass::pipelineFor(Rhi::RhiFormat format, std::uint32_t channel)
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
    // Seen from both sides, and no depth target: the shader compares with the scene's depth itself.
    Result<PipelineId> pipeline = m_pipelines.add(GraphicsPipelineRequest{.shader = m_shader,
                                                                          .colorFormat = format,
                                                                          .depthFormat = Rhi::RhiFormat::Unknown,
                                                                          .depthTest = false,
                                                                          .depthWrite = false,
                                                                          .cull = Rhi::CullMode::None,
                                                                          .blend = Rhi::BlendMode::Alpha,
                                                                          .colorWrite = c_writes[channel],
                                                                          .name = "World UI"});
    std::optional<PipelineId> made;
    if (pipeline)
    {
        made = *pipeline;
    }
    else
    {
        MEOW2_LOG_ERROR(m_log, "World UI pipeline not built: {}", pipeline.error());
    }
    tried = made;
    return made;
}

Result<void> WorldUiPass::makeSampler(Rhi::IRhiDevice& device)
{
    Result<Rhi::SamplerHandle> sampler = device.createSampler({.filter = Rhi::SamplerFilter::Linear,
                                                               .addressU = Rhi::SamplerAddress::Clamp,
                                                               .addressV = Rhi::SamplerAddress::Clamp,
                                                               .name = "World UI linear"});
    if (!sampler)
    {
        return Unexpected<Error>{sampler.error()};
    }
    m_sampler = *sampler;
    return {};
}

void WorldUiPass::release(Rhi::IRhiDevice& device)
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

void WorldUiPass::beginFrame(std::uint32_t frameSlot)
{
    m_used[frameSlot] = 0;
}

std::optional<std::uint32_t> WorldUiPass::upload(std::uint32_t frameSlot, std::span<const std::byte> data)
{
    Rhi::IRhiDevice& device = m_device.device();
    // This call's own buffer: an earlier pass of the frame (another view) still reads its own when the GPU runs.
    const std::size_t call = m_used[frameSlot]++;
    MEOW2_ASSERT(call < 64, "WorldUiPass::beginFrame() must be called once a frame");
    std::vector<Rhi::BufferHandle>& buffers = m_buffers[frameSlot];
    std::vector<std::uint64_t>& sizes = m_bufferBytes[frameSlot];
    if (call >= buffers.size())
    {
        buffers.resize(call + 1);
        sizes.resize(call + 1, 0);
    }
    if (!buffers[call].isSet() || sizes[call] < data.size())
    {
        // Grown to the next power of two, so a slowly growing panel doesn't remake it every frame.
        const std::uint64_t bytes = std::bit_ceil(std::max<std::uint64_t>(data.size(), 16U * 1024U));
        device.destroy(buffers[call]); // deferred: this slot's last frame may still read it
        buffers[call] = {};
        sizes[call] = 0;
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "World UI"});
        if (!made)
        {
            if (!std::exchange(m_warned, true)) // once: it would be every frame
            {
                MEOW2_LOG_WARN(m_log, "World UI buffer of {} bytes not made: {}", bytes, made.error());
            }
            return std::nullopt;
        }
        buffers[call] = *made;
        sizes[call] = bytes;
    }
    std::memcpy(device.mappedMemory(buffers[call]).data(), data.data(), data.size());
    return device.bindlessIndex(buffers[call]);
}

void WorldUiPass::addPass(RenderGraph& graph, const WorldUiInputs& inputs,
                          std::span<const GameUi::UiPanelPicture> panels)
{
    using namespace DirectX;
    if (panels.empty() || inputs.width == 0 || inputs.height == 0)
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    const Math::Mat4& p = inputs.projection;
    const Math::Vec3 ahead = Math::rotate(inputs.camera.rotation, {0.0F, 0.0F, 1.0F});
    // Relative to the camera, so a cockpit far from the world's origin doesn't tremble (techstack.md §10).
    const XMMATRIX viewProjection =
        XMMatrixMultiply(Math::cameraRelativeViewMatrix(inputs.camera.rotation), Math::load(p));
    const Rhi::TextureInfo depthInfo = device.textureInfo(inputs.depthTexture);

    /// One panel's draw. Plain data.
    struct Draw
    {
        bool onTop = false;            ///< After all the others.
        float distance = 0.0F;         ///< Ahead of the camera.
        std::uint32_t panel = 0;       ///< Byte offset.
        std::uint32_t quads = 0;       ///< First quad: its index, then its byte offset.
        std::uint32_t count = 0;       ///< How many quads.
        std::uint32_t effectAt = 0;    ///< Its effect's byte offset.
        GameUi::UiQuadEffect effect{}; ///< Theirs.
    };
    std::vector<Draw> draws;
    std::vector<PanelGpu> panelData;
    std::vector<QuadGpu> quadData;
    for (const GameUi::UiPanelPicture& picture : panels)
    {
        const GameUi::UiPanel& panel = picture.panel;
        if (picture.quads.empty())
        {
            continue;
        }
        Math::Mat4 world = GameUi::panelMatrix(panel, inputs.camera);
        world._41 -= inputs.camera.position.x;
        world._42 -= inputs.camera.position.y;
        world._43 -= inputs.camera.position.z;
        const std::size_t first = quadData.size();
        const std::size_t firstDraw = draws.size();
        const auto facets = static_cast<std::size_t>(std::ceil(std::abs(panel.bend) / c_facet));
        // Neighbours with the same effects are one draw; on most panels that's everything.
        for (const GameUi::UiQuad& quad : picture.quads)
        {
            if (draws.size() == firstDraw || draws.back().effect != quad.effect)
            {
                draws.push_back({.onTop = panel.onTop,
                                 .distance = world._41 * ahead.x + world._42 * ahead.y + world._43 * ahead.z,
                                 .panel = static_cast<std::uint32_t>(panelData.size() * sizeof(PanelGpu)),
                                 .quads = static_cast<std::uint32_t>(quadData.size()),
                                 .count = 0,
                                 .effectAt = 0,
                                 .effect = quad.effect});
            }
            addCut(quad, GameUi::panelPage(panel).x, facets, quadData);
            draws.back().count = static_cast<std::uint32_t>(quadData.size()) - draws.back().quads;
        }
        if (quadData.size() > c_maxQuads)
        {
            if (!std::exchange(m_warned, true))
            {
                MEOW2_LOG_WARN(m_log, "More than {} UI quads on panels in the world; some panels aren't drawn",
                               c_maxQuads);
            }
            quadData.resize(first);
            draws.resize(firstDraw);
            continue;
        }
        // How long a metre of the panel is in the world: its entity's scale.
        const float scale = std::max(std::hypot(world._21, world._22, world._23), 1e-6F);
        panelData.push_back(
            {.toClip = Math::storeMat4(XMMatrixMultiply(Math::load(world), viewProjection)),
             .page = {panel.width, panel.height, panel.unitsPerMeter, panel.bend},
             .depthToView = {p._33, p._43, p._34, p._44},
             .depthScale = {static_cast<float>(depthInfo.width) / static_cast<float>(inputs.width),
                            static_cast<float>(depthInfo.height) / static_cast<float>(inputs.height)},
             .unitsPerPixel = 2.0F / (p._22 * static_cast<float>(inputs.height)) * panel.unitsPerMeter / scale,
             .brightness = panel.brightness,
             .depth = panel.onTop ? 0U : device.bindlessIndex(inputs.depthTexture),
             .samplerIndex = device.bindlessIndex(m_sampler),
             .padding = {}});
    }
    if (draws.empty())
    {
        return;
    }
    const Rhi::RhiFormat format = device.textureInfo(inputs.colorTexture).format;
    // All panels, then each draw's effect, then all quads, in one buffer.
    const std::size_t panelBytes = panelData.size() * sizeof(PanelGpu);
    const std::size_t quadsAt = panelBytes + draws.size() * sizeof(GameUi::UiQuadEffect);
    std::vector<std::byte> data(quadsAt + quadData.size() * sizeof(QuadGpu));
    std::memcpy(data.data(), panelData.data(), panelBytes);
    std::memcpy(data.data() + quadsAt, quadData.data(), quadData.size() * sizeof(QuadGpu));
    for (std::size_t i = 0; i < draws.size(); ++i)
    {
        std::memcpy(data.data() + panelBytes + i * sizeof(GameUi::UiQuadEffect), &draws[i].effect,
                    sizeof(GameUi::UiQuadEffect));
        draws[i].effectAt = static_cast<std::uint32_t>(panelBytes + i * sizeof(GameUi::UiQuadEffect));
        draws[i].quads = static_cast<std::uint32_t>(quadsAt + draws[i].quads * sizeof(QuadGpu));
    }
    const std::optional<std::uint32_t> buffer = upload(inputs.frameSlot, data);
    if (!buffer)
    {
        return;
    }
    // Furthest first, so a see-through panel shows the one behind it; a panel's own draws keep their order.
    std::ranges::stable_sort(draws, [](const Draw& a, const Draw& b)
                             { return a.onTop != b.onTop ? b.onTop : a.distance > b.distance; });

    /// One draw as it's recorded: all colours, or one of a draw whose colours come apart. Plain data.
    struct Recorded
    {
        PipelineId pipeline{};        ///< Which channels it changes.
        Shader::PushConstants push{}; ///< Its panel, quads and effect.
        std::uint32_t vertices = 0;   ///< Six for each quad.
    };
    std::vector<Recorded> recorded;
    for (const Draw& draw : draws)
    {
        const bool apart = draw.effect.colorsApart();
        for (std::uint32_t channel = apart ? 1 : 0; channel <= (apart ? 3U : 0U); ++channel)
        {
            const std::optional<PipelineId> pipeline = pipelineFor(format, channel);
            if (!pipeline)
            {
                return;
            }
            Recorded one{.pipeline = *pipeline, .vertices = draw.count * 6};
            one.push.frameBuffer = *buffer;
            one.push.instanceBuffer = draw.effect.any() ? GameUi::packEffect(draw.effectAt, channel) : 0U;
            one.push.instance = draw.panel;
            one.push.userData = draw.quads;
            recorded.push_back(one);
        }
    }
    graph.addPass(
        {.name = "World UI",
         .accesses = {{inputs.color, Rhi::ResourceState::ColorTarget}, {inputs.depth, Rhi::ResourceState::ShaderRead}},
         .record =
             [this, recorded = std::move(recorded),
              targets = Rhi::RenderTargets{.color = inputs.colorTexture}](Rhi::IRhiCommandList& list)
         {
             list.beginRendering(targets);
             for (const Recorded& one : recorded)
             {
                 list.setPipeline(m_pipelines.get(one.pipeline));
                 list.setPushConstants(one.push);
                 list.draw(one.vertices);
             }
             list.endRendering();
         },
         .small = true});
}
} // namespace Meow2::Renderer
