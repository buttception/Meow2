/// @file
/// @brief GpuScene: meshes drawn once per element of a compute program's buffer. Their instances are made on the GPU
///        (csPlaceSwarm), in slots after the CPU's, so the CPU never knows where they are.

#include <Meow2/Graphics/Renderer/GpuScene.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace Meow2::Renderer
{
namespace
{
constexpr std::uint32_t c_placeGroupSize = 64; ///< csPlaceSwarm's [numthreads].
constexpr std::uint32_t c_slotStep = 256;      ///< The first swarm starts at a multiple of this.
} // namespace

void GpuScene::setSwarms(std::span<const SwarmDesc> swarms)
{
    const std::uint32_t oldBase = m_swarmBase;
    const std::uint32_t oldEnd = m_swarmEnd;
    std::vector<Swarm> old = std::exchange(m_swarms, {});
    m_swarmEnd = 0;
    if (!swarms.empty())
    {
        // The slots stay where they are while instances come and go below them: a swarm that changed places would lose
        // what it knows of the last frame. So there's room to grow, and they only move when it's used up or far too
        // much.
        const auto used = static_cast<std::uint32_t>(m_instances.size());
        const std::uint32_t wanted = (used / c_slotStep + 2) * c_slotStep;
        if (old.empty() || m_swarmBase < used || m_swarmBase > wanted + 4 * c_slotStep)
        {
            m_swarmBase = wanted;
        }
        // A scene near its capacity does without the room.
        std::uint64_t needed = 0;
        for (const SwarmDesc& swarm : swarms)
        {
            needed += swarm.count;
        }
        if (m_swarmBase + needed > m_desc.instanceCapacity)
        {
            m_swarmBase = used;
        }
    }
    std::uint32_t next = m_swarmBase;
    for (std::size_t i = 0; i < swarms.size(); ++i)
    {
        const SwarmDesc& swarm = swarms[i];
        if (swarm.count == 0 || swarm.mesh >= m_meshes.size())
        {
            continue;
        }
        if (m_swarms.size() >= c_maxSwarms || std::uint64_t{next} + swarm.count > m_desc.instanceCapacity)
        {
            if (!std::exchange(m_swarmWarned, true))
            {
                MEOW2_LOG_WARN(m_device.log(),
                               "Too much is drawn by compute shaders: {} more instances don't fit beside {} (at most "
                               "{} instances and {} meshes)",
                               swarm.count, next, m_desc.instanceCapacity, c_maxSwarms);
            }
            continue;
        }
        m_swarms.push_back({.desc = swarm, .first = next, .index = i});
        next += swarm.count;
        m_swarmEnd = next;
    }
    const bool sameSlots = m_swarmBase == oldBase &&
                           std::ranges::equal(m_swarms, old,
                                              [](const Swarm& a, const Swarm& b)
                                              {
                                                  return a.desc.key == b.desc.key && a.first == b.first &&
                                                         a.desc.count == b.desc.count && a.desc.mesh == b.desc.mesh;
                                              });
    m_swarmsMoved = m_swarmsMoved || !sameSlots;
    if (!m_swarms.empty() || oldEnd != 0)
    {
        ++m_swarmFrame;
        m_derivedStale = true;
        m_raySceneStale = true;
    }
}

std::optional<std::size_t> GpuScene::swarmAt(std::uint32_t slot) const
{
    for (const Swarm& swarm : m_swarms)
    {
        if (slot >= swarm.first && slot - swarm.first < swarm.desc.count)
        {
            return swarm.index;
        }
    }
    return std::nullopt;
}

void GpuScene::addSwarmPass(RenderGraph& graph, std::uint32_t frameSlot)
{
    using Rhi::ResourceState;
    if (m_swarms.empty())
    {
        return;
    }
    Rhi::IRhiDevice& device = m_device.device();
    if (!m_swarmBuffers[frameSlot].isSet())
    {
        const Result<Rhi::BufferHandle> made =
            device.createBuffer({.size = (std::uint64_t{c_maxSwarms} + 1) * sizeof(Shader::SwarmPlacement),
                                 .memory = Rhi::RhiMemory::Upload,
                                 .tag = Memory::MemTag::Renderer,
                                 .name = "Swarm placements"});
        if (!made)
        {
            // Nothing may read slots that were never written.
            MEOW2_LOG_ERROR(m_device.log(), "What compute shaders draw can't be placed: {}", made.error());
            m_swarms.clear();
            m_swarmEnd = 0;
            return;
        }
        m_swarmBuffers[frameSlot] = *made;
    }
    std::vector<Shader::SwarmPlacement> placements;
    std::vector<GraphAccess> accesses{{m_transformResource, ResourceState::ShaderWrite},
                                      {m_infoResource, ResourceState::ShaderWrite}};
    // The slots between the instances and the swarms may hold instances that have gone.
    const auto used = static_cast<std::uint32_t>(m_instances.size());
    if (m_swarmBase > used)
    {
        Shader::SwarmPlacement gap{};
        gap.first = used;
        gap.count = m_swarmBase - used;
        placements.push_back(gap);
    }
    for (const Swarm& swarm : m_swarms)
    {
        const Math::Mat4& local = swarm.desc.local;
        const bool mirrored =
            DirectX::XMVectorGetX(DirectX::XMMatrixDeterminant(DirectX::XMLoadFloat4x4(&local))) < 0.0F;
        Shader::SwarmPlacement placement{};
        placement.local0 = {local._11, local._12, local._13, 0.0F};
        placement.local1 = {local._21, local._22, local._23, 0.0F};
        placement.local2 = {local._31, local._32, local._33, 0.0F};
        placement.count = swarm.desc.count;
        placement.first = swarm.first;
        placement.material = swarm.desc.material;
        placement.mesh = swarm.desc.mesh;
        placement.flags = MEOW2_INSTANCE_MOVABLE | (mirrored ? MEOW2_INSTANCE_MIRRORED : 0U) |
                          (swarm.desc.selected ? MEOW2_INSTANCE_SELECTED : 0U);
        placement.reset = m_swarmsMoved ? 1U : 0U;
        // Without its buffer (the program can't run) its slots are freed.
        if (const std::optional<SwarmSource> source =
                m_swarmSource != nullptr ? m_swarmSource->drawn(swarm.desc.key) : std::nullopt;
            source && source->count >= swarm.desc.count)
        {
            placement.source = source->heapIndex;
            placement.stride = source->stride;
            // A model of several parts reads one buffer several times; the graph wants each resource once.
            if (std::ranges::none_of(accesses, [&](const GraphAccess& access)
                                     { return access.resource.index == source->resource.index; }))
            {
                accesses.push_back({source->resource, ResourceState::ShaderRead});
            }
        }
        placements.push_back(placement);
    }
    m_swarmsMoved = false;
    std::memcpy(device.mappedMemory(m_swarmBuffers[frameSlot]).data(), placements.data(),
                placements.size() * sizeof(Shader::SwarmPlacement));
    std::vector<std::uint32_t> counts;
    counts.reserve(placements.size());
    for (const Shader::SwarmPlacement& placement : placements)
    {
        counts.push_back(placement.count);
    }
    Shader::PushConstants push{};
    push.userData = device.bindlessIndex(m_swarmBuffers[frameSlot]);
    push.instanceBuffer = device.bindlessStorageIndex(m_transformBuffer);
    push.frameBuffer = device.bindlessStorageIndex(m_infoBuffer);
    graph.addPass({.name = "Place swarms",
                   .accesses = std::move(accesses),
                   .record =
                       [this, push, counts = std::move(counts)](Rhi::IRhiCommandList& list)
                   {
                       // No two write the same slots, so nothing has to wait in between.
                       list.setPipeline(m_pipelines.get(*m_swarmPipeline));
                       for (std::size_t i = 0; i < counts.size(); ++i)
                       {
                           Shader::PushConstants each = push;
                           each.instance = static_cast<std::uint32_t>(i);
                           list.setPushConstants(each);
                           list.dispatch((counts[i] + c_placeGroupSize - 1) / c_placeGroupSize);
                       }
                   },
                   .small = true});
}
} // namespace Meow2::Renderer
