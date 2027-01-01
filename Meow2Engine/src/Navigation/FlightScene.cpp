/// @file
/// @brief FlightScene: steering in open space (FlightScene.h).

#include "MoveEntity.h"

#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Math/Quaternion.h>
#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Navigation/FlightScene.h>
#include <Meow2/Physics/PhysicsComponents.h>
#include <Meow2/Physics/PhysicsScene.h>
#include <Meow2/Physics/PhysicsWorld.h>
#include <Meow2/Scene/Environment.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Meow2::Navigation
{
namespace
{
using Math::Vec3;

constexpr std::uint32_t c_sweepEvery = 4;    ///< Each agent looks for colliders every so many steps.
constexpr float c_avoidSeconds = 1.0F;       ///< How far ahead other agents are avoided.
constexpr float c_avoidRoom = 1.25F;         ///< How much more room than their sizes agents leave each other.
constexpr float c_chaseInside = 0.9F;        ///< A chase brakes for this part of its distance.
constexpr float c_sweepRoom = 1.15F;         ///< The same for colliders.
constexpr float c_longestTargetStep = 50.0F; ///< A target that moves further in a step was put there: no velocity.
constexpr float c_far = std::numeric_limits<float>::max();
constexpr std::uint32_t c_grain = 64; ///< Agents per job, at least.

Vec3 add(const Vec3& a, const Vec3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 sub(const Vec3& a, const Vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 mul(const Vec3& a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}

float dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

float length(const Vec3& a)
{
    return std::sqrt(dot(a, a));
}

/// @brief `a` at length 1, or `other` when it's too short to have a direction.
Vec3 unit(const Vec3& a, const Vec3& other)
{
    const float size = length(a);
    return size > 1e-4F ? mul(a, 1.0F / size) : other;
}

/// @brief `a`, no longer than `most`.
Vec3 limited(const Vec3& a, float most)
{
    const float size = length(a);
    return size > most ? mul(a, most / size) : a;
}

/// @brief Any direction at right angles to a unit vector.
Vec3 sideOf(const Vec3& direction)
{
    const Vec3 other = std::abs(direction.y) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F};
    return unit(cross(direction, other), {1.0F, 0.0F, 0.0F});
}

/// @brief Finite, or `other`: components can be given anything.
float sane(float value, float least, float other)
{
    return std::isfinite(value) ? std::max(value, least) : other;
}

/// @brief What an agent was told, to notice when that changes. Plain data.
struct Told
{
    FlightOrder order = FlightOrder::None; ///< FlightAgent::order.
    entt::entity target = entt::null;      ///< FlightAgent::target.
    Vec3 destination{};                    ///< FlightAgent::destination.
};

bool same(const Told& told, const FlightAgent& agent)
{
    return told.order == agent.order && told.target == agent.target && told.destination.x == agent.destination.x &&
           told.destination.y == agent.destination.y && told.destination.z == agent.destination.z;
}

/// @brief What's remembered of an agent between steps. Plain data.
struct Pilot
{
    Vec3 velocity{};                          ///< In the world.
    Told told{};                              ///< What `status` is about.
    FlightStatus status = FlightStatus::Idle; ///< How that stands.
    std::optional<Vec3> detour{};             ///< The way around a collider, while there's one in the way.
    float clearance = 1.0F;                   ///< How much of the way it looked at is free, 0 to 1.
    Vec3 pushed{};                            ///< Away from a collider it touches.
    std::uint32_t turn = 0;                   ///< In which of c_sweepEvery steps it looks for colliders.
    std::uint64_t seen = 0;                   ///< The step it was last there in.
    bool given = false;                       ///< setVelocity() was called: that counts, not the body's.
};

/// @brief Where a target is, and how fast it moves. Plain data.
struct Target
{
    Math::Transform place{};
    Vec3 velocity{};
    std::uint64_t step = 0; ///< When it was last looked at.
};

/// @brief An agent in a step. Plain data.
struct Work
{
    entt::entity entity = entt::null;
    const FlightAgent* agent = nullptr;
    Pilot* memory = nullptr;
    const Target* target = nullptr;
    std::optional<Physics::BodyId> body{}; ///< The dynamic body it moves by.
    Vec3 position{};
    Math::Quat rotation{};
    Vec3 velocity{};
    float speed = 0.0F;
    float acceleration = 1.0F;
    float turn = 0.0F; ///< Radians per second.
    float radius = 1.0F;
    Vec3 wish{};                ///< The velocity it would like.
    float goalDistance = c_far; ///< To where it's going.
    std::optional<Vec3> face{}; ///< Where to look when that isn't where it flies.
    Vec3 nextPosition{};        ///< The result.
    Vec3 nextVelocity{};        ///< The result.
    Math::Quat nextRotation{};  ///< The result.
};

/// @brief The velocity that brings an agent to a place that moves itself: what the place does across the line between
///        them is matched, so the line keeps its direction and they meet (parallel navigation), and the rest of the
///        speed closes the gap, slowing down in time.
Vec3 approach(const Work& work, const Vec3& place, const Vec3& placeVelocity, float gap)
{
    const Vec3 way = unit(sub(place, work.position), Math::rotate(work.rotation, {0.0F, 0.0F, 1.0F}));
    const float closing = std::min({work.speed, std::sqrt(1.4F * work.acceleration * gap), 4.0F * gap});
    const float along = dot(placeVelocity, way);
    const Vec3 across = sub(placeVelocity, mul(way, along));
    const float left = work.speed * work.speed - dot(across, across);
    if (left <= 0.0F)
    {
        return mul(way, work.speed); // too fast to keep up with
    }
    return add(across, mul(way, std::min(along + closing, std::sqrt(left))));
}

/// @brief What an agent's order asks for, and whether it's done.
void order(Work& work)
{
    const FlightAgent& agent = *work.agent;
    Pilot& memory = *work.memory;
    const bool before = same(memory.told, agent) && memory.status == FlightStatus::Arrived;
    const float enough = sane(agent.stoppingDistance, 0.01F, 1.0F);
    const float distance = sane(agent.distance, 0.0F, 20.0F);
    memory.told = {.order = agent.order, .target = agent.target, .destination = agent.destination};
    memory.status = FlightStatus::Flying;
    const auto reached = [&](float gap, float enoughNow)
    {
        // Twice as far to leave as to arrive, so a nudge doesn't start it again.
        if (gap <= (before ? enoughNow * 2.0F : enoughNow))
        {
            memory.status = FlightStatus::Arrived;
            return true;
        }
        return false;
    };
    if (agent.order == FlightOrder::GoTo)
    {
        work.goalDistance = length(sub(agent.destination, work.position));
        if (!std::isfinite(work.goalDistance))
        {
            memory.status = FlightStatus::Idle;
            work.goalDistance = c_far;
            return;
        }
        if (!reached(work.goalDistance, enough))
        {
            work.wish = approach(work, agent.destination, {}, work.goalDistance);
        }
        return;
    }
    if (agent.order == FlightOrder::None || work.target == nullptr)
    {
        memory.status = FlightStatus::Idle;
        return;
    }
    const Target& target = *work.target;
    const Vec3 forward = Math::rotate(work.rotation, {0.0F, 0.0F, 1.0F});
    const Vec3 between = sub(target.place.position, work.position);
    const float apart = length(between);
    switch (agent.order)
    {
        case FlightOrder::Chase:
            work.goalDistance = apart;
            work.face = unit(between, forward);
            if (apart <= std::max(distance, enough))
            {
                memory.status = FlightStatus::Arrived;
                work.wish = limited(target.velocity, work.speed);
            }
            else
            {
                // A little nearer than it must: braking to exactly `distance` would creep up to it and never be there.
                work.wish = approach(work, target.place.position, target.velocity, apart - distance * c_chaseInside);
            }
            break;
        case FlightOrder::Flee:
            if (apart >= distance)
            {
                memory.status = FlightStatus::Arrived;
            }
            else
            {
                work.wish = mul(unit(mul(between, -1.0F), forward), work.speed);
            }
            break;
        case FlightOrder::Orbit:
        {
            // In the plane it already flies in, so each agent of many has an orbit of its own.
            const float radius = std::max(distance, 0.1F);
            const Vec3 out = unit(mul(between, -1.0F), mul(forward, -1.0F));
            const Vec3 relative = sub(work.velocity, target.velocity);
            const Vec3 axis = unit(cross(out, length(relative) > 0.1F ? relative : forward), sideOf(out));
            // No faster than it can turn: v² / r is the acceleration a circle needs, v / r the turning.
            float around = std::min(work.speed, std::sqrt(0.8F * work.acceleration * radius));
            if (agent.alongNose)
            {
                around = std::min(around, 0.8F * work.turn * radius);
            }
            const float correction = std::clamp(radius - apart, -around, around);
            work.wish = add(target.velocity, limited(add(mul(cross(axis, out), around), mul(out, correction)), around));
            work.wish = limited(work.wish, work.speed);
            break;
        }
        case FlightOrder::Follow:
        {
            const Vec3 place = add(target.place.position, Math::rotate(target.place.rotation, agent.offset));
            work.goalDistance = length(sub(place, work.position));
            const bool there = reached(work.goalDistance, enough);
            const bool resting = there && length(target.velocity) < 0.5F;
            work.wish = resting ? Vec3{} : approach(work, place, target.velocity, work.goalDistance);
            if (there)
            {
                work.face = Math::rotate(target.place.rotation, {0.0F, 0.0F, 1.0F});
            }
            break;
        }
        case FlightOrder::None:
        case FlightOrder::GoTo:
            break;
    }
}

/// @brief Agents by where they are in the time looked ahead, to find those one may meet. Made anew every step.
///
/// While it's looked ahead, an agent stays in a sphere around the middle of its way. Two agents can only come too near
/// when their spheres touch, so cells as wide as the largest sphere are enough: an eighth of the neighbours that cells
/// for two agents flying at each other would give.
class Grid
{
public:
    /// @brief Sorts agents into cells.
    /// @param works The agents.
    void build(const std::vector<Work>& works)
    {
        m_cell = 1.0F;
        m_reaches.clear();
        m_reaches.reserve(works.size());
        for (const Work& work : works)
        {
            const Vec3 way = mul(work.velocity, c_avoidSeconds * 0.5F);
            const Reach reach{.middle = add(work.position, way), .radius = length(way) + work.radius * c_avoidRoom};
            m_reaches.push_back(reach);
            m_cell = std::max(m_cell, 2.0F * reach.radius);
        }
        m_entries.clear();
        m_entries.reserve(works.size());
        for (std::uint32_t i = 0; i < works.size(); ++i)
        {
            m_entries.push_back({.key = keyOf(m_reaches[i].middle), .reach = m_reaches[i], .index = i});
        }
        // And by index in a cell, so sums come out the same every time.
        std::ranges::sort(m_entries, {}, [](const Entry& entry) { return std::pair{entry.key, entry.index}; });
    }

    /// @brief Calls a function with the index of everyone an agent may meet, and its own.
    /// @param index    The agent's.
    /// @param function Called with each index.
    template <class Function>
    void around(std::uint32_t index, Function&& function) const
    {
        const Reach& own = m_reaches[index];
        const auto [x, y, z] = keyOf(own.middle);
        for (std::int64_t i = x - 1; i <= x + 1; ++i)
        {
            for (std::int64_t j = y - 1; j <= y + 1; ++j)
            {
                // The three cells in z follow each other.
                const Key last{i, j, z + 1};
                for (auto at = std::ranges::lower_bound(m_entries, Key{i, j, z - 1}, {}, &Entry::key);
                     at != m_entries.end() && at->key <= last; ++at)
                {
                    const Vec3 between = sub(at->reach.middle, own.middle);
                    const float touching = at->reach.radius + own.radius;
                    if (dot(between, between) < touching * touching)
                    {
                        function(at->index);
                    }
                }
            }
        }
    }

private:
    using Key = std::tuple<std::int64_t, std::int64_t, std::int64_t>;

    /// @brief The sphere an agent stays in. Plain data.
    struct Reach
    {
        Vec3 middle{};
        float radius = 0.0F;
    };

    /// @brief An agent in its cell. Plain data.
    struct Entry
    {
        Key key{};
        Reach reach{}; ///< Here too, so those out of reach are skipped without looking elsewhere in memory.
        std::uint32_t index = 0;
    };

    [[nodiscard]] Key keyOf(const Vec3& position) const
    {
        const auto cell = [this](float value)
        {
            return static_cast<std::int64_t>(std::floor(value / m_cell));
        };
        return {cell(position.x), cell(position.y), cell(position.z)};
    }

    float m_cell = 1.0F;
    std::vector<Reach> m_reaches; ///< By the agents' order.
    std::vector<Entry> m_entries; ///< By cell.
};

/// @brief Where the others will be too near, and the way out of it: 0 when nobody is.
Vec3 awayFromOthers(const std::vector<Work>& works, const Grid& grid, std::uint32_t self)
{
    const Work& work = works[self];
    Vec3 away{};
    grid.around(self,
                [&](std::uint32_t index)
                {
                    if (index == self)
                    {
                        return;
                    }
                    const Work& other = works[index];
                    const float room = (work.radius + other.radius) * c_avoidRoom;
                    const Vec3 between = sub(other.position, work.position);
                    const Vec3 closing = sub(work.velocity, other.velocity);
                    const float closingSquared = dot(closing, closing);
                    const float when = closingSquared > 1e-4F
                                           ? std::clamp(dot(between, closing) / closingSquared, 0.0F, c_avoidSeconds)
                                           : 0.0F;
                    const Vec3 then = sub(between, mul(closing, when)); // to the other, when they're nearest
                    const float apart = length(then);
                    if (apart >= room)
                    {
                        return;
                    }
                    // Straight at each other there's no side to prefer; each takes its own right.
                    const Vec3 sideways =
                        sideOf(unit(closing, self < index ? Vec3{0.0F, 0.0F, 1.0F} : Vec3{0.0F, 0.0F, -1.0F}));
                    const Vec3 out = apart > room * 0.05F ? mul(then, -1.0F / apart) : sideways;
                    const float sooner = 1.0F - 0.7F * when / c_avoidSeconds;
                    away = add(away, mul(out, (0.3F + 0.7F * (1.0F - apart / room)) * sooner));
                });
    return away;
}

/// @brief Turns an agent towards a direction, leaning into the turn, as far as it can turn in a step.
Math::Quat turned(const Work& work, const Vec3& towards, float bank, float seconds)
{
    const Vec3 forward = Math::rotate(work.rotation, {0.0F, 0.0F, 1.0F});
    // Upright by the world; flying straight up or down, by itself.
    const Vec3 up = std::abs(towards.y) < 0.95F ? Vec3{0.0F, 1.0F, 0.0F} : Math::rotate(work.rotation, {0, 1, 0});
    Math::Quat goal = Math::lookRotation(towards, up);
    if (bank != 0.0F)
    {
        const Vec3 right = Math::rotate(goal, {1.0F, 0.0F, 0.0F});
        // How much of the turn still to make is sideways: fully leaning from 30 degrees on.
        const float sideways = std::clamp(-dot(forward, right) * 2.0F, -1.0F, 1.0F);
        goal = Math::combine(Math::fromAxisAngle({0.0F, 0.0F, 1.0F}, -sideways * Math::toRadians(bank)), goal);
    }
    const float angle = Math::angleBetween(work.rotation, goal);
    const float most = work.turn * seconds;
    return angle <= most || angle < 1e-5F ? goal : Math::normalize(Math::slerp(work.rotation, goal, most / angle));
}

/// @brief Where an agent is after the step.
void move(const std::vector<Work>& works, const Grid& grid, Work& work, std::uint32_t self, float seconds)
{
    const FlightAgent& agent = *work.agent;
    Vec3 wish = work.wish;
    if (work.memory->detour)
    {
        // Slower the nearer the obstacle, so there's time to turn.
        wish = mul(*work.memory->detour, length(wish) * std::clamp(work.memory->clearance * 1.5F, 0.15F, 1.0F));
    }
    wish = add(wish, mul(work.memory->pushed, work.speed * 0.5F));
    if (agent.avoidAgents)
    {
        wish = add(wish, mul(awayFromOthers(works, grid, self), work.speed * 1.5F));
    }
    wish = limited(wish, work.speed);

    const float fast = length(wish);
    const Vec3 forward = Math::rotate(work.rotation, {0.0F, 0.0F, 1.0F});
    const bool going = fast > std::max(work.speed * 0.02F, 0.01F);
    Vec3 look = going ? mul(wish, 1.0F / fast) : forward;
    if (work.face && (!agent.alongNose || !going))
    {
        look = *work.face;
    }
    const float bank = going ? std::clamp(sane(agent.bank, -90.0F, 0.0F), -90.0F, 90.0F) : 0.0F;
    work.nextRotation = turned(work, look, bank, seconds);
    if (agent.alongNose && going)
    {
        const Vec3 nose = Math::rotate(work.nextRotation, {0.0F, 0.0F, 1.0F});
        const float facing = dot(nose, look);
        float ahead = fast * std::max(facing, 0.0F);
        if (agent.order == FlightOrder::Chase || agent.order == FlightOrder::Flee)
        {
            ahead = std::max(ahead, fast * 0.3F); // never a sitting duck
        }
        if (facing < 0.98F && work.goalDistance < c_far)
        {
            // Any faster, its turning circle would be wider than the way to go, and it would circle there forever.
            ahead = std::min(ahead, 0.5F * work.turn * work.goalDistance);
        }
        wish = mul(nose, ahead);
    }
    work.nextVelocity = add(work.velocity, limited(sub(wish, work.velocity), work.acceleration * seconds));
    work.nextPosition = add(work.position, mul(work.nextVelocity, seconds));
}
} // namespace

/// @brief The agents' memories, and the step's work.
struct FlightScene::Impl
{
    explicit Impl(const FlightSceneDeps& given)
        : deps(given)
    {
    }

    /// @brief A target's place and velocity, worked out once a step.
    const Target* targetOf(entt::entity entity, float seconds)
    {
        const std::optional<Math::Transform> place = Detail::worldOf(deps.scene, entity);
        if (!place)
        {
            return nullptr;
        }
        const auto [found, added] = targets.try_emplace(entity);
        Target& target = found->second;
        if (!added && target.step == step)
        {
            return &target;
        }
        const auto memory = memories.find(entity);
        if (memory != memories.end() && deps.scene.registry().all_of<FlightAgent>(entity))
        {
            target.velocity = memory->second.velocity;
        }
        else if (const std::optional<Physics::BodyId> body = dynamicBodyOf(entity))
        {
            target.velocity = deps.world->linearVelocity(*body);
        }
        else
        {
            const Vec3 moved = added ? Vec3{} : sub(place->position, target.place.position);
            target.velocity = length(moved) < c_longestTargetStep ? mul(moved, 1.0F / seconds) : Vec3{};
        }
        target.place = *place;
        target.step = step;
        return &target;
    }

    [[nodiscard]] std::optional<Physics::BodyId> dynamicBodyOf(entt::entity entity) const
    {
        if (deps.physics == nullptr || deps.world == nullptr)
        {
            return std::nullopt;
        }
        const auto* body = deps.scene.registry().try_get<Physics::RigidBody>(entity);
        return body != nullptr && body->motion == Physics::MotionType::Dynamic ? deps.physics->bodyOf(entity)
                                                                               : std::nullopt;
    }

    void gather(float seconds)
    {
        const auto& registry = std::as_const(deps.scene).registry();
        works.clear();
        for (const auto [entity, agent] : registry.view<const FlightAgent>().each())
        {
            const std::optional<Math::Transform> place = Detail::worldOf(deps.scene, entity);
            if (!place)
            {
                continue;
            }
            const auto [found, added] = memories.try_emplace(entity);
            Pilot& memory = found->second;
            if (added)
            {
                memory.turn = nextTurn++ % c_sweepEvery;
            }
            memory.seen = step;
            Work work{.entity = entity, .agent = &agent, .memory = &memory};
            work.position = place->position;
            work.rotation = place->rotation;
            work.speed = sane(agent.speed, 0.0F, 0.0F);
            work.acceleration = sane(agent.acceleration, 0.01F, 0.01F);
            work.turn = Math::toRadians(sane(agent.turnSpeed, 0.0F, 0.0F));
            work.radius = sane(agent.radius, 0.01F, 1.0F);
            work.body = dynamicBodyOf(entity);
            if (work.body && !memory.given)
            {
                memory.velocity = deps.world->linearVelocity(*work.body); // what hit it counts
            }
            memory.given = false;
            work.velocity = memory.velocity;
            works.push_back(work);
        }
        // Looked up only now: memories of agents that are targets had to be there first.
        for (Work& work : works)
        {
            if (work.agent->target != entt::null && work.agent->target != work.entity)
            {
                work.target = targetOf(work.agent->target, seconds);
            }
        }
    }

    /// @brief Whether a body is one that flies: those are avoided as agents, where they will be.
    [[nodiscard]] bool flies(std::uint64_t userData) const
    {
        const auto& registry = std::as_const(deps.scene).registry();
        auto entity = static_cast<entt::entity>(static_cast<std::uint32_t>(userData));
        while (registry.valid(entity))
        {
            if (registry.all_of<FlightAgent>(entity))
            {
                return true;
            }
            const auto* parent = registry.try_get<Scene::Parent>(entity);
            entity = parent != nullptr ? parent->entity : entt::entity{entt::null};
        }
        return false;
    }

    /// @brief The first collider on a way.
    [[nodiscard]] std::optional<Physics::ShapeHit> sweep(const Work& work, const Vec3& direction, float reach) const
    {
        const std::optional<Physics::BodyId> own = deps.physics->bodyOf(work.entity);
        const Result<std::optional<Physics::ShapeHit>> hit = deps.world->castShape(
            Physics::SphereShape{.radius = work.radius * c_sweepRoom}, Math::WorldPosition{work.position}, {},
            mul(direction, reach), {.ignore = own.value_or(Physics::BodyId{})});
        if (!hit || !*hit || flies((*hit)->userData))
        {
            return std::nullopt;
        }
        // Touching it already, flying away from it or along it is fine.
        if ((*hit)->fraction <= 0.0F && dot((*hit)->normal, direction) > -0.05F)
        {
            return std::nullopt;
        }
        return *hit;
    }

    /// @brief Looks along the way an agent wants to go, and for another when a collider is there: first slightly to the
    ///        side, then further, in each ring as near to where it's flying as it gets.
    void lookAhead(Work& work) const
    {
        Pilot& memory = *work.memory;
        const float wanted = length(work.wish);
        memory.pushed = {};
        if (wanted < 0.01F)
        {
            memory.detour.reset();
            return;
        }
        const Vec3 straight = mul(work.wish, 1.0F / wanted);
        const float reach =
            std::max(std::max(length(work.velocity), wanted) * std::min(sane(work.agent->lookAhead, 0.0F, 2.0F), 10.0F),
                     work.radius * 2.0F);
        const std::optional<Physics::ShapeHit> ahead = sweep(work, straight, std::min(reach, work.goalDistance));
        if (!ahead)
        {
            memory.detour.reset();
            return;
        }
        if (ahead->fraction <= 0.0F)
        {
            memory.pushed = ahead->normal;
        }
        constexpr std::array<float, 6> c_rings{15.0F, 30.0F, 50.0F, 75.0F, 105.0F, 140.0F};
        constexpr int c_perRing = 8;
        const Vec3 side = sideOf(straight);
        const Vec3 other = cross(straight, side);
        const Vec3 flying = memory.detour.value_or(unit(work.velocity, straight));
        Vec3 best = straight;
        float bestFree = ahead->fraction;
        for (const float ring : c_rings)
        {
            const float angle = Math::toRadians(ring);
            float bestAlong = -2.0F;
            for (int i = 0; i < c_perRing; ++i)
            {
                const float around = 2.0F * std::numbers::pi_v<float> * static_cast<float>(i) / c_perRing;
                const Vec3 out = add(mul(side, std::cos(around)), mul(other, std::sin(around)));
                const Vec3 way = add(mul(straight, std::cos(angle)), mul(out, std::sin(angle)));
                const std::optional<Physics::ShapeHit> hit = sweep(work, way, reach);
                const float along = dot(way, flying);
                if (!hit && along > bestAlong)
                {
                    bestAlong = along;
                    best = way;
                    bestFree = 1.0F;
                }
                else if (hit && hit->fraction > bestFree)
                {
                    best = way;
                    bestFree = hit->fraction;
                }
            }
            if (bestAlong > -2.0F)
            {
                break;
            }
        }
        memory.detour = best;
        memory.clearance = std::max(bestFree, ahead->fraction);
        // The way around is free, but the obstacle is still in front until the agent has turned.
        if (dot(unit(work.velocity, best), best) < 0.9F)
        {
            memory.clearance = std::min(memory.clearance, std::max(ahead->fraction, 0.3F));
        }
    }

    template <class Function>
    void parallel(Function&& function)
    {
        const auto count = static_cast<std::uint32_t>(works.size());
        const auto range = [&function](std::uint32_t begin, std::uint32_t end, std::uint32_t /*thread*/)
        {
            for (std::uint32_t i = begin; i < end; ++i)
            {
                function(i);
            }
        };
        if (count <= c_grain)
        {
            range(0, count, 0);
            return;
        }
        Jobs::Job job = deps.jobs.parallelFor(count, c_grain, range);
        deps.jobs.wait(job);
    }

    void apply(const Work& work, float seconds)
    {
        work.memory->velocity = work.nextVelocity;
        if (work.body)
        {
            deps.world->setLinearVelocity(*work.body, work.nextVelocity);
            // The spin that makes the step's turn.
            const Math::AxisAngle turn =
                Math::toAxisAngle(Math::combine(Math::inverse(work.rotation), work.nextRotation));
            const float angle = std::remainder(turn.angle, 2.0F * std::numbers::pi_v<float>);
            deps.world->setAngularVelocity(*work.body, mul(turn.axis, angle / seconds));
            return;
        }
        if (dot(work.nextVelocity, work.nextVelocity) > 0.0F ||
            Math::angleBetween(work.rotation, work.nextRotation) > 1e-4F)
        {
            Detail::moveEntity(deps.scene, deps.transforms, work.entity, work.nextPosition, work.nextRotation);
        }
    }

    FlightSceneDeps deps;
    std::unordered_map<entt::entity, Pilot> memories;
    std::unordered_map<entt::entity, Target> targets;
    std::vector<Work> works;
    Grid grid;
    std::uint64_t step = 0;
    std::uint32_t nextTurn = 0;
};

FlightScene::FlightScene(const FlightSceneDeps& deps)
    : m_impl(std::make_unique<Impl>(deps))
{
}

FlightScene::~FlightScene() = default;

void FlightScene::fixedUpdate(float seconds)
{
    Impl& impl = *m_impl;
    impl.works.clear();
    if (seconds <= 0.0F || std::as_const(impl.deps.scene).registry().view<const FlightAgent>().empty() ||
        Scene::is2D(impl.deps.scene))
    {
        return;
    }
    MEOW2_PROFILE_ZONE_NAMED("Flight");
    const Memory::MemTagScope tag{Memory::MemTag::Navigation};
    impl.deps.transforms.update(); // scripts have moved things since the last step
    ++impl.step;
    impl.gather(seconds);
    impl.parallel([&impl](std::uint32_t i) { order(impl.works[i]); });
    // On jobs: queries only read the world, and nothing changes it or the scene meanwhile.
    impl.parallel(
        [&impl](std::uint32_t i)
        {
            Work& work = impl.works[i];
            if (!work.agent->avoidColliders || impl.deps.world == nullptr || impl.deps.physics == nullptr)
            {
                work.memory->detour.reset();
                work.memory->pushed = {};
            }
            else if ((impl.step + work.memory->turn) % c_sweepEvery == 0)
            {
                impl.lookAhead(work);
            }
        });
    impl.grid.build(impl.works);
    impl.parallel([&impl, seconds](std::uint32_t i) { move(impl.works, impl.grid, impl.works[i], i, seconds); });
    for (const Work& work : impl.works)
    {
        impl.apply(work, seconds);
    }
    std::erase_if(impl.memories, [&impl](const auto& entry) { return entry.second.seen != impl.step; });
    std::erase_if(impl.targets, [&impl](const auto& entry) { return entry.second.step != impl.step; });
    impl.deps.transforms.update();
}

FlightStatus FlightScene::status(entt::entity entity) const
{
    const auto& registry = std::as_const(m_impl->deps.scene).registry();
    const auto* agent = registry.valid(entity) ? registry.try_get<FlightAgent>(entity) : nullptr;
    if (agent == nullptr || agent->order == FlightOrder::None)
    {
        return FlightStatus::Idle;
    }
    if (agent->order != FlightOrder::GoTo && !registry.valid(agent->target))
    {
        return FlightStatus::Idle;
    }
    const auto found = m_impl->memories.find(entity);
    return found != m_impl->memories.end() && same(found->second.told, *agent) ? found->second.status
                                                                               : FlightStatus::Flying;
}

Math::Vec3 FlightScene::velocity(entt::entity entity) const
{
    const auto found = m_impl->memories.find(entity);
    return found != m_impl->memories.end() ? found->second.velocity : Math::Vec3{};
}

Result<void> FlightScene::setVelocity(entt::entity entity, const Math::Vec3& velocity)
{
    const auto& registry = std::as_const(m_impl->deps.scene).registry();
    if (!registry.valid(entity) || !registry.all_of<FlightAgent>(entity))
    {
        return fail(ErrorCode::InvalidArgument, "the entity has no FlightAgent");
    }
    if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z))
    {
        return fail(ErrorCode::InvalidArgument, "the velocity must be finite");
    }
    const auto [found, added] = m_impl->memories.try_emplace(entity);
    if (added)
    {
        found->second.turn = m_impl->nextTurn++ % c_sweepEvery;
    }
    found->second.seen = m_impl->step;
    found->second.velocity = velocity;
    found->second.given = true;
    return {};
}

std::size_t FlightScene::agentCount() const
{
    return m_impl->works.size();
}
} // namespace Meow2::Navigation
