/// @file
/// @brief NavCrowd on DetourCrowd.

#include "Navigation/Recast/NavMeshRecast.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Navigation/NavCrowd.h>

#include <DetourCommon.h>
#include <DetourCrowd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace Meow2::Navigation
{
namespace
{
/// @brief Frees a crowd.
struct CrowdDeleter
{
    void operator()(dtCrowd* crowd) const
    {
        dtFreeCrowd(crowd);
    }
};

/// @brief A member, beside Detour's own state. Plain data.
struct Member
{
    int index = -1;                   ///< In Detour's crowd; −1: this number is free.
    NavCrowdAgentDesc desc;           ///< As last set.
    std::optional<Math::Vec3> target; ///< Where it's going.
    std::int32_t connection = -1;     ///< The connection it's crossing.
    bool backwards = false;           ///< Which way.
    Math::Vec3 from{};                ///< Where the connection begins, the way it goes. Kept here: the mesh may lose
                                      ///< the connection (a NavLink destroyed) before the member is across.
    Math::Vec3 to{};                  ///< Where it ends.
    Math::Vec3 stepOn{};              ///< Where it left the mesh, near the connection's beginning.
    float approach = 0.0F;            ///< Seconds from there to the beginning.
    float crossing = 0.0F;            ///< Seconds from the beginning to the end.
    float time = 0.0F;                ///< Seconds since it left the mesh.
};

Math::Vec3 between(const Math::Vec3& a, const Math::Vec3& b, float t)
{
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

dtCrowdAgentParams paramsOf(const NavCrowdAgentDesc& desc)
{
    dtCrowdAgentParams params{};
    params.radius = desc.radius;
    params.height = desc.height;
    params.maxAcceleration = desc.acceleration;
    params.maxSpeed = desc.speed;
    params.collisionQueryRange = desc.radius * 12.0F;
    params.pathOptimizationRange = desc.radius * 30.0F;
    params.separationWeight = 2.0F;
    params.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
    if (desc.avoid)
    {
        params.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
    }
    params.obstacleAvoidanceType = 3;
    return params;
}
} // namespace

/// @brief Detour's crowd and the members' extra state.
struct NavCrowd::Impl
{
    NavMesh* navMesh = nullptr;
    std::unique_ptr<dtCrowd, CrowdDeleter> crowd;
    std::vector<Member> members;

    [[nodiscard]] Member* member(std::uint32_t agent)
    {
        return agent < members.size() && members[agent].index >= 0 ? &members[agent] : nullptr;
    }

    /// @brief Asks for a way to the member's target.
    bool request(const Member& member)
    {
        Math::Vec3 point{};
        const dtPolyRef polygon = navMesh->impl().nearest(*member.target, 0.0F, point);
        return polygon != 0 && crowd->requestMoveTarget(member.index, polygon, &point.x);
    }

    /// @brief Finds which connection a member has just stepped on: the one between where it was and where it lands.
    void findConnection(Member& member, const dtCrowdAgent& agent) const
    {
        member.stepOn = {agent.npos[0], agent.npos[1], agent.npos[2]};
        member.time = 0.0F;
        const std::span<const NavConnection> connections = navMesh->connections();
        const float* landing = agent.corridor.getPos();
        float best = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < connections.size(); ++i)
        {
            const NavConnection& c = connections[i];
            const float forwards = dtVdistSqr(agent.npos, &c.start.x) + dtVdistSqr(landing, &c.end.x);
            const float backwards = dtVdistSqr(agent.npos, &c.end.x) + dtVdistSqr(landing, &c.start.x);
            if (forwards < best)
            {
                best = forwards;
                member.connection = static_cast<std::int32_t>(i);
                member.backwards = false;
            }
            if (c.bidirectional && backwards < best)
            {
                best = backwards;
                member.connection = static_cast<std::int32_t>(i);
                member.backwards = true;
            }
        }
        const NavConnection& c = connections[static_cast<std::size_t>(member.connection)];
        member.from = member.backwards ? c.end : c.start;
        member.to = member.backwards ? c.start : c.end;
        const float speed = std::max(member.desc.speed, 0.1F);
        member.approach = dtVdist(&member.stepOn.x, &member.from.x) / speed;
        member.crossing = dtVdist(&member.from.x, &member.to.x) / speed;
    }
};

NavCrowd::NavCrowd(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

NavCrowd::~NavCrowd() = default;

Result<std::unique_ptr<NavCrowd>> NavCrowd::create(NavMesh& mesh, std::uint32_t maxAgents, float maxRadius)
{
    MEOW2_ASSERT(maxAgents > 0 && maxRadius > 0.0F, "a crowd needs room for someone");
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    auto impl = std::make_unique<Impl>();
    impl->navMesh = &mesh;
    impl->crowd.reset(dtAllocCrowd());
    if (impl->crowd == nullptr || !impl->crowd->init(static_cast<int>(maxAgents), maxRadius, mesh.impl().mesh.get()))
    {
        return fail(ErrorCode::OutOfMemory, "no memory for the navigation crowd");
    }
    *impl->crowd->getEditableFilter(0) = mesh.impl().filter;
    // Type 3: more directions tried per step, for smooth passing.
    dtObstacleAvoidanceParams avoidance = *impl->crowd->getObstacleAvoidanceParams(3);
    avoidance.velBias = 0.5F;
    avoidance.adaptiveDivs = 7;
    avoidance.adaptiveRings = 3;
    avoidance.adaptiveDepth = 3;
    impl->crowd->setObstacleAvoidanceParams(3, &avoidance);
    return std::make_unique<NavCrowd>(std::move(impl));
}

std::optional<std::uint32_t> NavCrowd::add(const Math::Vec3& position, const NavCrowdAgentDesc& desc)
{
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    Math::Vec3 point{};
    if (m_impl->navMesh->impl().nearest(position, 0.0F, point) == 0)
    {
        return std::nullopt;
    }
    const dtCrowdAgentParams params = paramsOf(desc);
    const int index = m_impl->crowd->addAgent(&point.x, &params);
    if (index < 0)
    {
        return std::nullopt;
    }
    auto free = std::ranges::find(m_impl->members, -1, &Member::index);
    if (free == m_impl->members.end())
    {
        free = m_impl->members.insert(free, Member{});
    }
    *free = Member{};
    free->index = index;
    free->desc = desc;
    return static_cast<std::uint32_t>(free - m_impl->members.begin());
}

void NavCrowd::remove(std::uint32_t agent)
{
    if (Member* member = m_impl->member(agent))
    {
        m_impl->crowd->removeAgent(member->index);
        *member = Member{};
    }
}

void NavCrowd::setDesc(std::uint32_t agent, const NavCrowdAgentDesc& desc)
{
    if (Member* member = m_impl->member(agent); member != nullptr && member->desc != desc)
    {
        member->desc = desc;
        const dtCrowdAgentParams params = paramsOf(desc);
        m_impl->crowd->updateAgentParameters(member->index, &params);
    }
}

void NavCrowd::setPosition(std::uint32_t agent, const Math::Vec3& position)
{
    Member* member = m_impl->member(agent);
    if (member == nullptr)
    {
        return;
    }
    dtCrowdAgent* state = m_impl->crowd->getEditableAgent(member->index);
    const float distance = dtVdist2D(state->npos, &position.x);
    const bool level = std::abs(state->npos[1] - position.y) <= m_impl->navMesh->settings().agentHeight;
    if (member->connection >= 0 || state->state == DT_CROWDAGENT_STATE_OFFMESH || (level && distance < 1e-4F))
    {
        return;
    }
    if (level && distance <= std::max(member->desc.radius * 3.0F, 0.5F) && state->state == DT_CROWDAGENT_STATE_WALKING)
    {
        // Pushed a little: walk its corridor's start over there, as the crowd does after each step.
        const std::array<float, 3> there{position.x, state->npos[1], position.z};
        state->corridor.movePosition(there.data(), m_impl->navMesh->impl().query.get(), m_impl->crowd->getFilter(0));
        dtVcopy(state->npos, state->corridor.getPos());
        return;
    }
    // Moved elsewhere: start again there, when there's ground.
    Math::Vec3 point{};
    if (m_impl->navMesh->impl().nearest(position, 0.0F, point) == 0)
    {
        return;
    }
    m_impl->crowd->removeAgent(member->index);
    const dtCrowdAgentParams params = paramsOf(member->desc);
    member->index = m_impl->crowd->addAgent(&point.x, &params);
    member->connection = -1;
    MEOW2_ASSERT(member->index >= 0, "a place was just freed");
    if (member->target && !m_impl->request(*member))
    {
        member->target.reset();
    }
}

bool NavCrowd::setTarget(std::uint32_t agent, const Math::Vec3& target)
{
    Member* member = m_impl->member(agent);
    if (member == nullptr)
    {
        return false;
    }
    const std::optional<Math::Vec3> before = std::exchange(member->target, target);
    if (!m_impl->request(*member))
    {
        member->target = before;
        return false;
    }
    return true;
}

void NavCrowd::clearTarget(std::uint32_t agent)
{
    if (Member* member = m_impl->member(agent); member != nullptr && member->target)
    {
        member->target.reset();
        m_impl->crowd->resetMoveTarget(member->index);
    }
}

void NavCrowd::step(float seconds)
{
    MEOW2_PROFILE_ZONE_NAMED("NavCrowd step");
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    m_impl->crowd->update(seconds, nullptr);
    for (Member& member : m_impl->members)
    {
        if (member.index < 0)
        {
            continue;
        }
        const dtCrowdAgent& state = *m_impl->crowd->getAgent(member.index);
        if (member.connection < 0)
        {
            if (state.state == DT_CROWDAGENT_STATE_OFFMESH)
            {
                m_impl->findConnection(member, state);
            }
            continue;
        }
        // Detour crosses at more than twice the member's speed, with no setting for it. So we keep our own time, and
        // hold the member where Detour landed until that's over.
        member.time += seconds;
        if (state.state != DT_CROWDAGENT_STATE_OFFMESH)
        {
            if (member.time >= member.approach + member.crossing)
            {
                member.connection = -1;
                continue;
            }
            dtCrowdAgent* held = m_impl->crowd->getEditableAgent(member.index);
            held->corridor.movePosition(&member.to.x, m_impl->navMesh->impl().query.get(), m_impl->crowd->getFilter(0));
            dtVcopy(held->npos, held->corridor.getPos());
            dtVset(held->vel, 0.0F, 0.0F, 0.0F);
        }
    }
}

NavCrowdAgent NavCrowd::agent(std::uint32_t agent) const
{
    NavCrowdAgent result;
    const Member* member = m_impl->member(agent);
    if (member == nullptr)
    {
        return result;
    }
    const dtCrowdAgent& state = *m_impl->crowd->getAgent(member->index);
    result.position = {state.npos[0], state.npos[1], state.npos[2]};
    result.velocity = {state.vel[0], 0.0F, state.vel[2]};
    result.hasTarget = member->target.has_value();
    if (result.hasTarget)
    {
        // Until a full path is found, Detour walks along the part it has.
        result.searching = state.targetState != DT_CROWDAGENT_TARGET_VALID &&
                           state.targetState != DT_CROWDAGENT_TARGET_FAILED &&
                           state.targetState != DT_CROWDAGENT_TARGET_NONE;
        result.unreachable = state.targetState == DT_CROWDAGENT_TARGET_FAILED ||
                             state.targetState == DT_CROWDAGENT_TARGET_NONE || (!result.searching && state.partial);
        // Heights only count between floors: a slope's end is as near as it looks from above.
        const float* end = state.corridor.getTarget();
        const float up = std::abs(end[1] - state.npos[1]);
        const float across = dtVdist2D(state.npos, end);
        result.remaining = up > m_impl->navMesh->settings().agentHeight ? std::hypot(across, up) : across;
    }
    if (member->connection >= 0)
    {
        const Math::Vec3& from = member->from;
        const Math::Vec3& to = member->to;
        const float over = member->time - member->approach;
        result.connection = member->connection;
        result.backwards = member->backwards;
        result.progress = std::clamp(over / std::max(member->crossing, 1e-3F), 0.0F, 1.0F);
        result.position = over < 0.0F ? between(member->stepOn, from, member->time / std::max(member->approach, 1e-3F))
                                      : between(from, to, result.progress);
        const Math::Vec3 towards = over < 0.0F ? from : to;
        const Math::Vec3 off = over < 0.0F ? member->stepOn : from;
        const float seconds = std::max(over < 0.0F ? member->approach : member->crossing, 1e-3F);
        result.velocity = {(towards.x - off.x) / seconds, 0.0F, (towards.z - off.z) / seconds};
    }
    return result;
}
} // namespace Meow2::Navigation
