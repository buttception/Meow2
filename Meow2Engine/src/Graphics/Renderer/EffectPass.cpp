/// @file
/// @brief EffectPass (EffectPass.h).

#include <Meow2/Core/Assert.h>
#include <Meow2/Graphics/Renderer/EffectPass.h>
#include <Meow2/Graphics/Shader/BindlessLayout.h>
#include <Meow2/Math/Scalar.h>

#include <DirectXMath.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
using namespace DirectX;

constexpr std::uint32_t c_particleBytes = 32;          ///< Effects.hlsl's Particle.
constexpr std::uint32_t c_chunkParticles = 64U * 1024; ///< A chunk's smallest size: 2 MiB.
constexpr std::uint32_t c_smallestRing = 16;           ///< Particles.
constexpr double c_longestCatchUp = 2.0;               ///< Seconds moved at once after frames left out.

/// @brief Effects.hlsl's EmitterData. Plain data.
struct EmitterGpu
{
    Math::Mat4 now;
    Math::Mat4 before;
    Math::Mat4 draw;
    Math::Vec3 inherited;
    float seconds;
    Math::Vec3 gravity;
    float drag;
    Math::Vec3 boxSize;
    float radius;
    float coneAngle;
    float turbulence;
    float turbulenceSize;
    float time;
    float lifetimeMin;
    float lifetimeMax;
    float speedMin;
    float speedMax;
    float sizeStart;
    float sizeEnd;
    float sizeVariation;
    float stretch;
    Math::Color colorStart;
    Math::Color colorEnd;
    float fadeIn;
    float spin;
    float softness;
    std::uint32_t base;
    std::uint32_t first;
    std::uint32_t spawnFrom;
    std::uint32_t count;
    std::uint32_t burst;
    std::uint32_t mask;
    std::uint32_t seed;
    std::uint32_t shape;
    std::uint32_t flags;
    std::uint32_t particles;
    std::uint32_t writable;
    std::uint32_t texture;
    std::uint32_t sheet;
};
static_assert(sizeof(EmitterGpu) == 384, "Effects.hlsl reads 384 bytes per emitter");

/// @brief Effects.hlsl's RibbonData. Plain data.
struct RibbonGpu
{
    std::uint32_t firstPoint;
    std::uint32_t pointCount;
    std::uint32_t texture;
    std::uint32_t additive;
    float softness;
    std::array<float, 3> padding;
};
static_assert(sizeof(RibbonGpu) == 32, "Effects.hlsl reads 32 bytes per ribbon");
static_assert(sizeof(Effects::RibbonPoint) == 48, "Effects.hlsl reads a ribbon's points as they are");

/// @brief Effects.hlsl's EffectView. Plain data.
struct ViewGpu
{
    Math::Mat4 viewProjection;
    Math::Vec3 cameraPosition;
    float orthographic;
    Math::Vec3 right;
    float width;
    Math::Vec3 up;
    float height;
    Math::Vec3 forward;
    std::uint32_t depth;
    Math::Vec4 depthToView;
    float nearPlane;
    std::uint32_t nebulas;
    std::array<float, 2> padding;
};
static_assert(sizeof(ViewGpu) == 160, "Effects.hlsl reads 160 bytes per view");

Math::Mat4 identity()
{
    Math::Mat4 matrix;
    XMStoreFloat4x4(&matrix, XMMatrixIdentity());
    return matrix;
}
} // namespace

EffectPass::EffectPass(RenderDevice& device, PipelineLibrary& pipelines, AssetId shader, Rhi::RhiFormat colorFormat,
                       Log::Logger& log)
    : m_device(device)
    , m_pipelines(pipelines)
    , m_log(log)
{
    if (Result<PipelineId> made =
            pipelines.add(ComputePipelineRequest{.shader = shader, .entry = "csParticles", .name = "Particles move"}))
    {
        m_simulate = *made;
    }
    else
    {
        MEOW2_LOG_ERROR(log, "Particle simulation pipeline not built: {}", made.error());
    }
    for (std::size_t ribbon = 0; ribbon < 2; ++ribbon)
    {
        for (const Effects::EffectBlend blend : {Effects::EffectBlend::Additive, Effects::EffectBlend::Alpha})
        {
            // No depth target: the pixel shader reads the scene's depth instead, for edges that fade into it.
            Result<PipelineId> made = pipelines.add(GraphicsPipelineRequest{
                .shader = shader,
                .vertexEntry = ribbon != 0 ? "vsRibbon" : "vsParticles",
                .colorFormat = colorFormat,
                .depthFormat = Rhi::RhiFormat::Unknown,
                .depthTest = false,
                .depthWrite = false,
                .cull = Rhi::CullMode::None,
                .blend = blend == Effects::EffectBlend::Additive ? Rhi::BlendMode::Additive : Rhi::BlendMode::Alpha,
                .name = ribbon != 0 ? "Effect ribbons" : "Particles"});
            if (made)
            {
                m_draw[ribbon][static_cast<std::size_t>(blend)] = *made;
            }
            else
            {
                MEOW2_LOG_ERROR(log, "Effect pipeline not built: {}", made.error());
            }
        }
    }
    // The buffers come back on demand, and live particles are made again: their looks don't outlast a backend switch.
    m_deviceUser = device.addUser(
        "EffectPass", [this](Rhi::IRhiDevice& old) { release(old); },
        [](Rhi::IRhiDevice&) -> Result<void> { return {}; });
}

EffectPass::~EffectPass()
{
    if (m_device.hasDevice())
    {
        release(m_device.device());
    }
}

void EffectPass::release(Rhi::IRhiDevice& device)
{
    for (const Chunk& chunk : m_chunks)
    {
        device.destroy(chunk.buffer); // deferred until the GPU is done with it
    }
    m_chunks.clear();
    m_rings.clear();
    m_draws.clear();
    for (std::size_t slot = 0; slot < m_buffers.size(); ++slot)
    {
        for (const Rhi::BufferHandle buffer : m_buffers[slot])
        {
            device.destroy(buffer);
        }
        m_buffers[slot].clear();
        m_bufferBytes[slot].clear();
        m_used[slot] = 0;
    }
}

void EffectPass::beginFrame(std::uint32_t frameSlot)
{
    m_used[frameSlot] = 0;
    m_draws.clear();
}

std::optional<Rhi::BufferHandle> EffectPass::uploadBuffer(std::uint32_t frameSlot, std::uint64_t needed)
{
    Rhi::IRhiDevice& device = m_device.device();
    const std::size_t call = m_used[frameSlot]++;
    MEOW2_ASSERT(call < 64, "EffectPass::beginFrame() must be called once a frame");
    std::vector<Rhi::BufferHandle>& buffers = m_buffers[frameSlot];
    std::vector<std::uint64_t>& sizes = m_bufferBytes[frameSlot];
    if (call >= buffers.size())
    {
        buffers.resize(call + 1);
        sizes.resize(call + 1, 0);
    }
    if (!buffers[call].isSet() || sizes[call] < needed)
    {
        // Grown to the next power of two, so a slowly growing battle doesn't remake it every frame.
        const std::uint64_t bytes = std::bit_ceil(std::max<std::uint64_t>(needed, 4096));
        device.destroy(buffers[call]);
        buffers[call] = {};
        sizes[call] = 0;
        Result<Rhi::BufferHandle> made = device.createBuffer(
            {.size = bytes, .memory = Rhi::RhiMemory::Upload, .tag = Memory::MemTag::Renderer, .name = "Effects"});
        if (!made)
        {
            if (!std::exchange(m_warned, true)) // once: it would be every frame
            {
                MEOW2_LOG_WARN(m_log, "Effects not drawn: a buffer of {} bytes wasn't made: {}", bytes, made.error());
            }
            return std::nullopt;
        }
        buffers[call] = *made;
        sizes[call] = bytes;
    }
    return buffers[call];
}

std::optional<std::uint32_t> EffectPass::upload(std::uint32_t frameSlot, std::span<const std::byte> data)
{
    const std::optional<Rhi::BufferHandle> buffer = uploadBuffer(frameSlot, data.size());
    if (!buffer)
    {
        return std::nullopt;
    }
    std::memcpy(m_device.device().mappedMemory(*buffer).data(), data.data(), data.size());
    return m_device.device().bindlessIndex(*buffer);
}

std::optional<EffectPass::Ring> EffectPass::takeRing(std::uint32_t capacity)
{
    // The first gap in a chunk. Rings start at multiples of their size, so gaps stay usable. With the few hundred
    // emitters of a big battle, looking through them all costs less than keeping lists of what's free.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> used;
    for (std::size_t index = 0; index < m_chunks.size(); ++index)
    {
        used.clear();
        for (const auto& [key, ring] : m_rings)
        {
            if (ring.chunk == index)
            {
                used.emplace_back(ring.base, ring.capacity);
            }
        }
        std::ranges::sort(used);
        std::uint32_t base = 0;
        for (const auto& [start, size] : used)
        {
            if (base + capacity <= start)
            {
                break;
            }
            base = (start + size + capacity - 1) & ~(capacity - 1);
        }
        if (base + capacity <= m_chunks[index].capacity)
        {
            return Ring{.chunk = index, .base = base, .capacity = capacity};
        }
    }
    const std::uint32_t particles = std::max(capacity, c_chunkParticles);
    Result<Rhi::BufferHandle> made = m_device.device().createBuffer(
        {.size = std::uint64_t{particles} * c_particleBytes, .tag = Memory::MemTag::Renderer, .name = "Particles"});
    if (!made)
    {
        if (!std::exchange(m_warned, true))
        {
            MEOW2_LOG_WARN(m_log, "Particles left out: a buffer for {} wasn't made: {}", particles, made.error());
        }
        return std::nullopt;
    }
    m_chunks.push_back({.buffer = *made, .capacity = particles});
    return Ring{.chunk = m_chunks.size() - 1, .base = 0, .capacity = capacity};
}

void EffectPass::simulate(RenderGraph& graph, std::uint32_t frameSlot, const Effects::EffectFrame& frame)
{
    m_draws.clear();
    for (Chunk& chunk : m_chunks)
    {
        chunk.resource.reset();
    }
    for (auto& [key, ring] : m_rings)
    {
        ring.seen = false;
    }
    for (const Effects::ParticleBatch& batch : frame.emitters)
    {
        if (const auto ring = m_rings.find(batch.key); ring != m_rings.end())
        {
            ring->second.seen = true;
        }
    }
    // First, so new emitters can have the places of those that are gone.
    std::erase_if(m_rings, [](const auto& entry) { return !entry.second.seen; });

    Rhi::IRhiDevice& device = m_device.device();
    std::vector<EmitterGpu> emitters;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> dispatches; // emitter, thread groups
    for (const Effects::ParticleBatch& batch : frame.emitters)
    {
        const Effects::ParticleEmitter& settings = batch.settings;
        const std::uint32_t capacity =
            std::bit_ceil(std::max(static_cast<std::uint32_t>(std::max(settings.maxParticles, 1)), c_smallestRing));
        auto found = m_rings.find(batch.key);
        if (found != m_rings.end() && found->second.capacity != capacity)
        {
            m_rings.erase(found); // edited: its particles are made again in one that fits
            found = m_rings.end();
        }
        if (found == m_rings.end())
        {
            std::optional<Ring> taken = takeRing(capacity);
            if (!taken)
            {
                continue;
            }
            // One that has been running unseen gets the particles it would have by now.
            taken->made = batch.firstAlive;
            taken->time = batch.added == batch.spawned - batch.firstAlive
                              ? batch.time
                              : std::max(0.0, batch.time - static_cast<double>(settings.lifetimeMax));
            found = m_rings.emplace(batch.key, *taken).first;
        }
        Ring& ring = found->second;
        const std::uint64_t spawnFrom = std::max(ring.made, batch.firstAlive);
        const auto fresh = static_cast<std::uint32_t>(batch.spawned - spawnFrom);
        const auto count = static_cast<std::uint32_t>(batch.spawned - batch.firstAlive);
        const double seconds = std::clamp(batch.time - ring.time, 0.0, c_longestCatchUp);
        ring.made = batch.spawned;
        ring.time = batch.time;
        const Rhi::BufferHandle buffer = m_chunks[ring.chunk].buffer;
        const auto index = static_cast<std::uint32_t>(emitters.size());
        const Math::Mat4 still = identity();
        emitters.push_back(
            {.now = settings.worldSpace ? batch.now : still,
             .before = settings.worldSpace ? batch.before : still,
             .draw = settings.worldSpace ? still : batch.now,
             .inherited = batch.inherited,
             .seconds = static_cast<float>(seconds),
             .gravity = batch.gravity,
             .drag = settings.drag,
             .boxSize = settings.boxSize,
             .radius = settings.radius,
             .coneAngle = Math::toRadians(settings.coneAngle),
             .turbulence = settings.turbulence,
             .turbulenceSize = settings.turbulenceSize,
             // Wrapped, so it stays precise. The swirls jump there, once an hour.
             .time = static_cast<float>(std::fmod(batch.time, 3600.0)),
             .lifetimeMin = settings.lifetimeMin,
             .lifetimeMax = settings.lifetimeMax,
             .speedMin = settings.speedMin,
             .speedMax = settings.speedMax,
             .sizeStart = settings.sizeStart * batch.sizeScale,
             .sizeEnd = settings.sizeEnd * batch.sizeScale,
             .sizeVariation = settings.sizeVariation,
             .stretch = settings.stretch,
             .colorStart = settings.colorStart,
             .colorEnd = settings.colorEnd,
             .fadeIn = settings.fadeIn,
             .spin = Math::toRadians(settings.spin),
             .softness = settings.softness,
             .base = ring.base,
             .first = static_cast<std::uint32_t>(batch.firstAlive), // cut to 32 bits: only differences and places count
             .spawnFrom = static_cast<std::uint32_t>(spawnFrom),
             .count = count,
             .burst = std::min(batch.burst, fresh),
             .mask = ring.capacity - 1,
             .seed = static_cast<std::uint32_t>(batch.key),
             .shape = static_cast<std::uint32_t>(settings.shape),
             .flags = (settings.blend == Effects::EffectBlend::Additive ? 1U : 0U) | (batch.twoD ? 2U : 0U) |
                      (static_cast<std::uint32_t>(settings.cloudiness * 255.0F + 0.5F) << 8U),
             .particles = device.bindlessIndex(buffer),
             .writable = device.bindlessStorageIndex(buffer),
             .texture = batch.texture,
             .sheet =
                 static_cast<std::uint32_t>(settings.columns) | (static_cast<std::uint32_t>(settings.rows) << 16U)});
        if (count == 0)
        {
            continue;
        }
        if (seconds > 0.0 || fresh > 0) // paused: they stay where they are
        {
            dispatches.emplace_back(index, (count + 63) / 64);
        }
        m_draws.push_back({.position = {batch.now._41, batch.now._42, batch.now._43},
                           .index = index,
                           .vertices = count * 6,
                           .ribbon = false,
                           .blend = settings.blend});
    }

    std::vector<RibbonGpu> ribbons;
    ribbons.reserve(frame.ribbons.size());
    for (const Effects::Ribbon& ribbon : frame.ribbons)
    {
        m_draws.push_back({.position = frame.points[ribbon.firstPoint + ribbon.pointCount / 2].position,
                           .index = static_cast<std::uint32_t>(ribbons.size()),
                           .vertices = (ribbon.pointCount - 1) * 6,
                           .ribbon = true,
                           .blend = ribbon.blend});
        ribbons.push_back({.firstPoint = ribbon.firstPoint,
                           .pointCount = ribbon.pointCount,
                           .texture = ribbon.texture,
                           .additive = ribbon.blend == Effects::EffectBlend::Additive ? 1U : 0U,
                           .softness = ribbon.softness,
                           .padding = {}});
    }
    if (m_draws.empty())
    {
        return;
    }
    const auto put = [&](std::uint32_t& index, std::span<const std::byte> data)
    {
        if (data.empty())
        {
            return true;
        }
        const std::optional<std::uint32_t> made = upload(frameSlot, data);
        index = made.value_or(0);
        return made.has_value();
    };
    if (!put(m_emitters, std::as_bytes(std::span{emitters})) || !put(m_ribbons, std::as_bytes(std::span{ribbons})) ||
        !put(m_points, std::as_bytes(std::span{frame.points})) || !m_simulate)
    {
        m_draws.clear();
        return;
    }
    std::vector<GraphAccess> accesses;
    for (Chunk& chunk : m_chunks)
    {
        chunk.resource = graph.import(chunk.buffer, chunk.state, "Particles");
        accesses.push_back({*chunk.resource, Rhi::ResourceState::ShaderWrite});
    }
    if (dispatches.empty())
    {
        return;
    }
    for (Chunk& chunk : m_chunks)
    {
        chunk.state = Rhi::ResourceState::ShaderWrite;
    }
    graph.addPass(
        {.name = "Particles move",
         .accesses = std::move(accesses),
         .record =
             [this, dispatches = std::move(dispatches), emitterBuffer = m_emitters](Rhi::IRhiCommandList& list)
         {
             // No barriers in between: every emitter writes its own ring.
             list.setPipeline(m_pipelines.get(*m_simulate));
             for (const auto& [emitter, groups] : dispatches)
             {
                 Shader::PushConstants push{};
                 push.instanceBuffer = emitterBuffer;
                 push.instance = emitter;
                 list.setPushConstants(push);
                 list.dispatch(groups, 1, 1);
             }
         },
         .small = true});
}

void EffectPass::addPass(RenderGraph& graph, const EffectPassInputs& inputs)
{
    if (m_draws.empty())
    {
        return;
    }
    // The camera's axes are the view matrix's columns, and its position is what the matrix moves to the origin.
    const Math::Mat4& v = inputs.view;
    const Math::Mat4& p = inputs.projection;
    XMFLOAT4X4 camera;
    XMStoreFloat4x4(&camera, XMMatrixInverse(nullptr, XMLoadFloat4x4(&v)));
    // From z' = (z·_33 + _43) / (z·_34 + _44): the near plane is where the reversed depth is 1.
    const float nearPlane = (p._44 - p._43) / (p._33 - p._34);
    const ViewGpu view{.viewProjection = inputs.viewProjection,
                       .cameraPosition = {camera._41, camera._42, camera._43},
                       .orthographic = p._34 == 0.0F ? 1.0F : 0.0F,
                       .right = {v._11, v._21, v._31},
                       .width = static_cast<float>(inputs.width),
                       .up = {v._12, v._22, v._32},
                       .height = static_cast<float>(inputs.height),
                       .forward = {v._13, v._23, v._33},
                       .depth = m_device.device().bindlessIndex(inputs.depthTexture),
                       .depthToView = {p._33, p._43, p._34, p._44},
                       .nearPlane = std::isfinite(nearPlane) ? nearPlane : 0.0F,
                       .nebulas = inputs.nebulas,
                       .padding = {}};
    const std::optional<std::uint32_t> viewBuffer = upload(inputs.frameSlot, std::as_bytes(std::span{&view, 1}));
    if (!viewBuffer)
    {
        return;
    }
    // Furthest first, so smoke in front covers fire behind it. Whole effects are sorted, not their particles.
    std::vector<std::pair<float, Draw>> draws;
    draws.reserve(m_draws.size());
    for (const Draw& draw : m_draws)
    {
        draws.emplace_back(draw.position.x * v._13 + draw.position.y * v._23 + draw.position.z * v._33, draw);
    }
    std::ranges::stable_sort(draws, std::ranges::greater{}, &std::pair<float, Draw>::first);

    std::vector<GraphAccess> accesses{{inputs.color, Rhi::ResourceState::ColorTarget},
                                      {inputs.depth, Rhi::ResourceState::ShaderRead}};
    if (inputs.nebulaDepths)
    {
        accesses.push_back({*inputs.nebulaDepths, Rhi::ResourceState::ShaderRead});
    }
    for (Chunk& chunk : m_chunks)
    {
        if (chunk.resource)
        {
            accesses.push_back({*chunk.resource, Rhi::ResourceState::ShaderRead});
            chunk.state = Rhi::ResourceState::ShaderRead;
        }
    }
    graph.addPass(
        {.name = "Effects",
         .accesses = std::move(accesses),
         .record =
             [this, draws = std::move(draws), viewIndex = *viewBuffer, emitters = m_emitters, ribbons = m_ribbons,
              points = m_points, targets = Rhi::RenderTargets{.color = inputs.colorTexture}](Rhi::IRhiCommandList& list)
         {
             list.beginRendering(targets);
             std::optional<std::size_t> bound;
             for (const auto& [distance, draw] : draws)
             {
                 const auto blend = static_cast<std::size_t>(draw.blend);
                 const std::optional<PipelineId>& pipeline = m_draw[draw.ribbon ? 1 : 0][blend];
                 if (!pipeline)
                 {
                     continue; // logged when it wasn't built
                 }
                 if (const std::size_t which = (draw.ribbon ? 2U : 0U) + blend; bound != which)
                 {
                     list.setPipeline(m_pipelines.get(*pipeline));
                     bound = which;
                 }
                 Shader::PushConstants push{};
                 push.frameBuffer = viewIndex;
                 push.instanceBuffer = draw.ribbon ? ribbons : emitters;
                 push.instance = draw.index;
                 push.userData = points;
                 list.setPushConstants(push);
                 list.draw(draw.vertices);
             }
             list.endRendering();
         },
         .small = true});
}
} // namespace Meow2::Renderer
