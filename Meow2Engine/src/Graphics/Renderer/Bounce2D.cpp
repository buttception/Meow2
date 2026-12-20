/// @file
/// @brief Bounced light for 2D scenes (Bounce2D.h).

#include "Meow2/Graphics/Renderer/Bounce2D.h"

#include <Meow2/Core/Profiling/Profile.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_groupSize = 8; // [numthreads] of every compute entry
/// Texels between the coarsest cascade's probes: the map's size and place are multiples of it.
constexpr std::uint32_t c_step = 2U << (Bounce2D::c_cascades - 1);
constexpr float c_longestView = 960.0F;      // texels the view's longer side gets at most
constexpr float c_margin = 0.125F;           // of the view's longer side, added on each side
constexpr std::uint32_t c_firstJump = 64;    // jump flooding: finds what's within 127 texels
constexpr std::uint32_t c_largestMap = 2048; // its coordinates are stored as 16-bit floats, exact up to here

/// @brief Bounce2D.hlsl's constants; the solids' vertices follow. Plain data.
struct BounceConstants
{
    Math::Vec2 origin;
    float texelSize = 1.0F;
    float intensity = 1.0F;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t reflected = 0;
    std::uint32_t emitted = 0;
    std::uint32_t solid = 0;
    std::uint32_t nearest = 0;
    std::uint32_t light = 0;
    std::uint32_t lighting = 0;
    std::uint32_t cascades = 0;
    std::array<std::uint32_t, 3> padding{};
};
static_assert(sizeof(BounceConstants) == 64, "Bounce2D.hlsl reads 64 bytes");

/// @brief A quad from a to b, one and a half texels thick.
void addLine(Math::Vec2 a, Math::Vec2 b, float texelSize, std::vector<SolidVertex2D>& out)
{
    const float half = 0.75F * texelSize;
    const float length = std::hypot(b.x - a.x, b.y - a.y);
    const Math::Vec2 along =
        length > 0.0F ? Math::Vec2{(b.x - a.x) / length * half, (b.y - a.y) / length * half} : Math::Vec2{half, 0.0F};
    const Math::Vec2 side{-along.y, along.x};
    // Longer at both ends too, so corners have no gaps.
    const std::array<Math::Vec2, 4> corners{{{a.x - along.x - side.x, a.y - along.y - side.y},
                                             {b.x + along.x - side.x, b.y + along.y - side.y},
                                             {b.x + along.x + side.x, b.y + along.y + side.y},
                                             {a.x - along.x + side.x, a.y - along.y + side.y}}};
    for (const std::size_t corner : {0U, 1U, 2U, 0U, 2U, 3U})
    {
        out.push_back({corners[corner], 1.0F});
    }
}

/// @brief The area between an edge and the map's bottom, counted +1 when the edge runs to the left (the top of a
///        counter-clockwise outline) and −1 when it runs to the right.
void addBelow(Math::Vec2 a, Math::Vec2 b, float bottom, std::vector<SolidVertex2D>& out)
{
    const float winding = b.x < a.x ? 1.0F : -1.0F;
    for (const Math::Vec2 corner : {a, b, Math::Vec2{b.x, bottom}, a, Math::Vec2{b.x, bottom}, Math::Vec2{a.x, bottom}})
    {
        out.push_back({corner, winding});
    }
}
} // namespace

std::optional<Bounce2DArea> bounce2DArea(const Math::Mat4& viewProjection, std::uint32_t viewWidth,
                                         std::uint32_t viewHeight)
{
    const std::optional<Math::MinMax> view = orthographicView(viewProjection);
    if (!view || viewWidth == 0 || viewHeight == 0)
    {
        return std::nullopt;
    }
    const float wide = view->max.x - view->min.x;
    const float high = view->max.y - view->min.y;
    const float longest = std::max(wide, high);
    if (!(wide > 0.0F) || !(high > 0.0F) || !std::isfinite(longest) || !std::isfinite(view->min.x) ||
        !std::isfinite(view->min.y))
    {
        return std::nullopt;
    }
    Bounce2DArea area;
    area.texelSize = std::max({2.0F * wide / static_cast<float>(viewWidth),
                               2.0F * high / static_cast<float>(viewHeight), longest / c_longestView});
    const float margin = longest * c_margin;
    const float step = area.texelSize * static_cast<float>(c_step);
    area.origin = {std::floor((view->min.x - margin) / step) * step, std::floor((view->min.y - margin) / step) * step};
    const auto steps = [&](float side)
    {
        // One more, as the origin was moved back by up to one. The small part taken off first keeps rounding from
        // changing the size, and so the textures, as the camera moves.
        const float needed = std::ceil((side + 2.0F * margin) / step - 0.01F) + 1.0F;
        return std::min(static_cast<std::uint32_t>(needed) * c_step, c_largestMap);
    };
    area.width = steps(wide);
    area.height = steps(high);
    return area;
}

Math::Mat4 bounce2DViewProjection(const Bounce2DArea& area)
{
    const float scaleX = 2.0F / (area.texelSize * static_cast<float>(area.width));
    const float scaleY = -2.0F / (area.texelSize * static_cast<float>(area.height));
    // Z is left out: the map is the whole depth of the scene seen from the front.
    return {scaleX,
            0.0F,
            0.0F,
            0.0F, //
            0.0F,
            scaleY,
            0.0F,
            0.0F, //
            0.0F,
            0.0F,
            0.0F,
            0.0F, //
            -1.0F - area.origin.x * scaleX,
            1.0F - area.origin.y * scaleY,
            0.5F,
            1.0F};
}

void solidTriangles2D(std::span<const std::shared_ptr<const Occluder2D>> occluders, const Bounce2DArea& area,
                      std::vector<SolidVertex2D>& out)
{
    MEOW2_PROFILE_ZONE();
    out.clear();
    const Math::Vec2 min = area.origin;
    const Math::Vec2 max{min.x + area.texelSize * static_cast<float>(area.width),
                         min.y + area.texelSize * static_cast<float>(area.height)};
    const float thin = 3.0F * area.texelSize;
    for (const std::shared_ptr<const Occluder2D>& occluder : occluders)
    {
        if (occluder->max.x < min.x || occluder->min.x > max.x || occluder->max.y < min.y || occluder->min.y > max.y)
        {
            continue;
        }
        const bool lines =
            !occluder->closed || std::min(occluder->max.x - occluder->min.x, occluder->max.y - occluder->min.y) < thin;
        const auto add = [&](Math::Vec2 a, Math::Vec2 b)
        {
            if (std::max(a.x, b.x) < min.x - thin || std::min(a.x, b.x) > max.x + thin ||
                std::max(a.y, b.y) < min.y - thin)
            {
                return; // nothing below it is in the map
            }
            if (occluder->closed && a.x != b.x)
            {
                addBelow(a, b, min.y - thin, out);
            }
            if (lines)
            {
                addLine(a, b, area.texelSize, out);
            }
        };
        for (const std::vector<Math::Vec2>& outline : occluder->outlines)
        {
            if (occluder->closed)
            {
                add(outline.back(), outline.front());
            }
            for (std::size_t i = 1; i < outline.size(); ++i)
            {
                add(outline[i - 1], outline[i]);
            }
        }
    }
}

Bounce2D::Bounce2D(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    const auto keep = [&](std::optional<PipelineId>& out, Result<PipelineId> made, const char* name)
    {
        if (made)
        {
            out = *made;
        }
        else
        {
            m_failed = true;
            MEOW2_LOG_ERROR(log, "No bounced light, its pipeline '{}' wasn't built: {}", name, made.error());
        }
    };
    const auto compute = [&](std::optional<PipelineId>& out, const char* entry, const char* name)
    {
        keep(out, pipelines.add(ComputePipelineRequest{.shader = shader, .entry = entry, .name = name}), name);
    };
    keep(m_solidPipeline,
         pipelines.add(GraphicsPipelineRequest{.shader = shader,
                                               .vertexEntry = "vsSolid",
                                               .pixelEntry = "psSolid",
                                               .colorFormat = Rhi::RhiFormat::Rg16Float,
                                               .depthFormat = Rhi::RhiFormat::Unknown,
                                               .depthTest = false,
                                               .depthWrite = false,
                                               .cull = Rhi::CullMode::None,
                                               .blend = Rhi::BlendMode::Additive,
                                               .name = "Bounced light solids"}),
         "solids");
    compute(m_seed, "csSeed", "Bounced light seed");
    compute(m_spread, "csSpread", "Bounced light spread");
    compute(m_light, "csLight", "Bounced light lamps");
    compute(m_cascade, "csCascade", "Bounced light cascade");
    compute(m_resolve, "csResolve", "Bounced light resolve");
    // Everything else is made on demand, so a new device has nothing to restore.
    m_deviceUser = device.addUser(
        "Bounce2D", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

Bounce2D::~Bounce2D()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void Bounce2D::release(Rhi::IRhiDevice& device)
{
    releaseMaps(device);
    for (Upload& upload : m_uploads)
    {
        device.destroy(upload.buffer);
        upload = {};
    }
}

void Bounce2D::releaseMaps(Rhi::IRhiDevice& device)
{
    for (Rhi::TextureHandle& map : m_maps)
    {
        device.destroy(map); // deferred until the GPU is done with it
        map = {};
    }
    m_used = false;
    m_width = 0;
    m_height = 0;
}

Result<void> Bounce2D::ensureMaps(Rhi::IRhiDevice& device, std::uint32_t width, std::uint32_t height)
{
    if (m_width == width && m_height == height)
    {
        return {};
    }
    releaseMaps(device);
    constexpr std::array<const char*, MapCount> c_names{"Bounce reflected", "Bounce emitted",   "Bounce solid",
                                                        "Bounce nearest A", "Bounce nearest B", "Bounce lamps",
                                                        "Bounce cascade A", "Bounce cascade B", "Bounced light"};
    for (std::size_t i = 0; i < m_maps.size(); ++i)
    {
        const bool drawn = i <= Solid;
        const std::uint32_t part = i >= CascadeA ? 2 : 1;
        Result<Rhi::TextureHandle> made =
            device.createTexture({.width = width / part,
                                  .height = height / part,
                                  .format = i == Solid ? Rhi::RhiFormat::Rg16Float : SpritePass::c_surfaceFormat,
                                  .renderTarget = drawn,
                                  .storage = !drawn,
                                  .tag = Memory::MemTag::Renderer,
                                  .name = c_names[i]});
        if (!made)
        {
            return Unexpected<Error>{made.error()};
        }
        m_maps[i] = *made;
    }
    m_width = width;
    m_height = height;
    return {};
}

Result<void> Bounce2D::ensureUpload(Rhi::IRhiDevice& device, Upload& upload, std::uint64_t bytes)
{
    if (upload.bytes >= bytes)
    {
        return {};
    }
    device.destroy(upload.buffer); // deferred: this slot's last frame may still read it
    upload = {};
    // Grown to the next power of two, so a slowly growing level doesn't remake it every frame.
    const std::uint64_t size = std::bit_ceil(std::max<std::uint64_t>(bytes, 16U * 1024U));
    Result<Rhi::BufferHandle> made = device.createBuffer(
        {.size = size, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "Bounced light"});
    if (!made)
    {
        return Unexpected<Error>{made.error()};
    }
    upload = {.buffer = *made, .bytes = size};
    return {};
}

std::optional<BouncedLight2D> Bounce2D::addPasses(RenderGraph& graph, SpritePass& pass, std::uint32_t frameSlot,
                                                  const Bounce2DArea& area, std::span<const SpriteQuad> sprites,
                                                  const SpriteLighting& lighting)
{
    if (m_failed || !(lighting.bounce > 0.0F) ||
        std::ranges::none_of(sprites, [](const SpriteQuad& sprite) { return sprite.surface.lit; }))
    {
        return std::nullopt;
    }
    Rhi::IRhiDevice& device = m_device.device();
    solidTriangles2D(lighting.occluders, area, m_solids);
    Upload& upload = m_uploads[frameSlot];
    const std::uint64_t solidBytes = m_solids.size() * sizeof(SolidVertex2D);
    Result<void> made = ensureMaps(device, area.width, area.height);
    if (made)
    {
        made = ensureUpload(device, upload, sizeof(BounceConstants) + solidBytes);
    }
    if (!made)
    {
        MEOW2_LOG_ERROR(m_log, "No bounced light: {}", made.error());
        release(device);
        m_failed = true;
        return std::nullopt;
    }
    const Math::Vec2 size{area.texelSize * static_cast<float>(area.width),
                          area.texelSize * static_cast<float>(area.height)};
    const std::optional<std::uint32_t> lights =
        pass.uploadLighting(frameSlot, area.origin, {area.origin.x + size.x, area.origin.y + size.y}, lighting,
                            {.origin = area.origin, .size = size, .heapIndex = device.bindlessIndex(m_maps[Gathered])});
    if (!lights)
    {
        return std::nullopt;
    }

    using Rhi::ResourceState;
    // Written every frame before they're read, so what the last frame left in them doesn't matter; but it may still be
    // reading them when this one starts, which importing them as shader-read makes the first barrier wait for.
    std::array<GraphResource, MapCount> maps{};
    constexpr std::array<const char*, MapCount> c_names{
        "Reflected", "Emitted", "Solid", "Nearest A", "Nearest B", "Lamps", "Cascade A", "Cascade B", "Bounced light"};
    for (std::size_t i = 0; i < maps.size(); ++i)
    {
        maps[i] = graph.import(m_maps[i], m_used ? ResourceState::ShaderRead : ResourceState::Undefined, c_names[i]);
    }
    if (!pass.addSurfacePass(graph, frameSlot, bounce2DViewProjection(area), sprites,
                             {.reflected = maps[Reflected],
                              .reflectedTexture = m_maps[Reflected],
                              .emitted = maps[Emitted],
                              .emittedTexture = m_maps[Emitted]}))
    {
        return std::nullopt;
    }
    m_used = true;

    const BounceConstants constants{.origin = area.origin,
                                    .texelSize = area.texelSize,
                                    .intensity = lighting.bounce,
                                    .width = area.width,
                                    .height = area.height,
                                    .reflected = device.bindlessIndex(m_maps[Reflected]),
                                    .emitted = device.bindlessIndex(m_maps[Emitted]),
                                    .solid = device.bindlessIndex(m_maps[Solid]),
                                    .nearest = device.bindlessIndex(m_maps[NearestB]),
                                    .light = device.bindlessIndex(m_maps[Light]),
                                    .lighting = *lights,
                                    .cascades = c_cascades};
    std::byte* memory = device.mappedMemory(upload.buffer).data();
    std::memcpy(memory, &constants, sizeof(constants));
    if (solidBytes > 0)
    {
        std::memcpy(memory + sizeof(constants), m_solids.data(), solidBytes);
    }
    Shader::PushConstants shared{};
    shared.frameBuffer = device.bindlessIndex(upload.buffer);

    const auto vertices = static_cast<std::uint32_t>(m_solids.size());
    graph.addPass({.name = "Bounced light solids",
                   .accesses = {{maps[Solid], ResourceState::ColorTarget}},
                   .record =
                       [pipeline = m_pipelines.get(*m_solidPipeline), shared, vertices,
                        target = m_maps[Solid]](Rhi::IRhiCommandList& list)
                   {
                       list.beginRendering(
                           Rhi::RenderTargets{.color = target, .clearColor = Math::Color{0.0F, 0.0F, 0.0F, 0.0F}});
                       if (vertices > 0)
                       {
                           list.setPipeline(pipeline);
                           list.setPushConstants(shared);
                           list.draw(vertices);
                       }
                       list.endRendering();
                   },
                   .small = true});

    // A compute pass over a whole map: `to` from `reads`; `input` is the one its push constants name.
    const auto add =
        [&](std::string name, PipelineId pipeline, std::vector<Map> reads, Map input, Map to, std::uint32_t parameter)
    {
        Shader::PushConstants push = shared;
        push.instanceBuffer = device.bindlessStorageIndex(m_maps[to]);
        push.instance = device.bindlessIndex(m_maps[input]);
        push.userData = parameter;
        std::vector<GraphAccess> accesses{{maps[to], ResourceState::ShaderWrite}};
        for (const Map read : reads)
        {
            accesses.push_back({maps[read], ResourceState::ShaderRead});
        }
        const std::uint32_t part = to >= CascadeA ? 2 : 1;
        graph.addPass({.name = std::move(name),
                       .accesses = std::move(accesses),
                       .record =
                           [pipeline = m_pipelines.get(pipeline), push, width = area.width / part,
                            height = area.height / part](Rhi::IRhiCommandList& list)
                       {
                           list.setPipeline(pipeline);
                           list.setPushConstants(push);
                           list.dispatch((width + c_groupSize - 1) / c_groupSize,
                                         (height + c_groupSize - 1) / c_groupSize);
                       },
                       .small = true});
    };
    add("Bounced light seed", *m_seed, {Solid, Emitted}, Solid, NearestA, 0);
    static_assert(std::countr_zero(c_firstJump) % 2 == 0, "an odd number of jumps ends in NearestB");
    Map from = NearestA;
    Map to = NearestB;
    for (std::uint32_t jump = c_firstJump; jump > 0; jump /= 2)
    {
        add(std::format("Bounced light spread {}", jump), *m_spread, {from}, from, to, jump);
        std::swap(from, to);
    }
    add("Bounced light lamps", *m_light, {Solid, NearestB}, NearestB, Light, 0);
    const std::vector<Map> scene{Reflected, Emitted, Solid, NearestB, Light};
    for (std::uint32_t cascade = c_cascades; cascade-- > 0;)
    {
        const Map output = cascade % 2 == 0 ? CascadeA : CascadeB;
        const Map next = cascade % 2 == 0 ? CascadeB : CascadeA;
        std::vector<Map> reads = scene;
        const bool last = cascade + 1 == c_cascades;
        if (!last)
        {
            reads.push_back(next);
        }
        // The last has no next one to read; it's given any texture, which it doesn't look at.
        add(std::format("Bounced light cascade {}", cascade), *m_cascade, std::move(reads), last ? Solid : next, output,
            cascade);
    }
    add("Bounced light resolve", *m_resolve, {NearestB, CascadeA}, CascadeA, Gathered, 0);
    return BouncedLight2D{.map = maps[Gathered], .lighting = *lights};
}
} // namespace Meow2::Renderer
